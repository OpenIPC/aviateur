#include "web_ui_bridge.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstring>

#ifndef _WIN32
    #include <fcntl.h>
#endif

#include "../gui_interface.h"

extern "C" {
#include "lwip/init.h"
#include "lwip/ip.h"
#include "lwip/ip4.h"
#include "lwip/ip4_addr.h"
#include "lwip/netif.h"
#include "lwip/pbuf.h"
#include "lwip/tcp.h"
#include "lwip/timeouts.h"

uint32_t sys_now(void) {
    const auto now = std::chrono::steady_clock::now();
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
    return static_cast<uint32_t>(ms);
}
}

namespace {
constexpr size_t kMaxPacketBuf = 2048;
constexpr int kSelectTimeoutUs = 20000;
constexpr int kLwipTimerIntervalMs = 250;

void set_nonblocking(wfb_socket_t fd) {
#ifdef _WIN32
    u_long mode = 1;
    ioctlsocket(fd, FIONBIO, &mode);
#else
    const int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0) {
        fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    }
#endif
}
} // namespace

WebUiBridge::WebUiBridge() = default;

WebUiBridge::~WebUiBridge() {
    stop();
}

bool WebUiBridge::start(uint16_t local_proxy_port,
                        const std::string &local_ip,
                        const std::string &sky_ip,
                        uint16_t sky_port,
                        uint16_t udp_tx_port,
                        uint16_t udp_rx_port) {
    if (running_) {
        return true;
    }

    local_proxy_port_ = local_proxy_port;
    local_ip_ = local_ip;
    sky_ip_ = sky_ip;
    sky_port_ = sky_port;
    udp_tx_port_ = udp_tx_port;
    udp_rx_port_ = udp_rx_port;

    udp_send_fd_ = socket(AF_INET, SOCK_DGRAM, 0);
    if (udp_send_fd_ < 0) {
        GuiInterface::Instance().PutLog(LogLevel::Error, "WebUiBridge: failed to create UDP send socket");
        return false;
    }

    running_ = true;
    lwip_thread_ = std::make_unique<std::thread>(&WebUiBridge::lwip_thread_func, this);

    GuiInterface::Instance().PutLog(LogLevel::Info,
                                    "WebUiBridge started: http://127.0.0.1:{} -> {}:{}",
                                    local_proxy_port_,
                                    sky_ip_,
                                    sky_port_);
    return true;
}

void WebUiBridge::stop() {
    if (!running_.exchange(false)) {
        return;
    }

    if (lwip_thread_ && lwip_thread_->joinable()) {
        lwip_thread_->join();
    }
    lwip_thread_.reset();

    if (udp_send_fd_ >= 0) {
        wfb_close(udp_send_fd_);
        udp_send_fd_ = -1;
    }

    GuiInterface::Instance().PutLog(LogLevel::Info, "WebUiBridge stopped");
}

void WebUiBridge::send_outbound_ip_packet(const uint8_t *data, uint16_t len) const {
    if (udp_send_fd_ < 0 || len == 0 || len + 2 > kMaxPacketBuf) {
        return;
    }

    // Frame format expected by wfb-ng tunnel (and raw TxFrame): [2-byte BE length][IPv4 packet].
    uint8_t send_buf[kMaxPacketBuf];
    const uint16_t net_len = htons(len);
    std::memcpy(send_buf, &net_len, 2);
    std::memcpy(send_buf + 2, data, len);

    struct sockaddr_in dest_addr = {};
    dest_addr.sin_family = AF_INET;
    dest_addr.sin_port = htons(udp_tx_port_);
    dest_addr.sin_addr.s_addr = inet_addr("127.0.0.1");

    wfb_sendto(udp_send_fd_,
               send_buf,
               static_cast<int>(len + 2),
               0,
               reinterpret_cast<struct sockaddr *>(&dest_addr),
               sizeof(dest_addr));
}

signed char WebUiBridge::lwip_netif_output(struct netif *netif, struct pbuf *p, const struct ip4_addr *) {
    auto *bridge = static_cast<WebUiBridge *>(netif->state);
    if (!bridge || bridge->udp_send_fd_ < 0) {
        return ERR_VAL;
    }

    uint8_t ip_buf[kMaxPacketBuf];
    uint16_t tot_len = 0;
    for (struct pbuf *q = p; q != nullptr; q = q->next) {
        if (tot_len + q->len > kMaxPacketBuf - 2) {
            return ERR_BUF;
        }
        std::memcpy(ip_buf + tot_len, q->payload, q->len);
        tot_len = static_cast<uint16_t>(tot_len + q->len);
    }

    bridge->send_outbound_ip_packet(ip_buf, tot_len);
    return ERR_OK;
}

signed char WebUiBridge::lwip_netif_init(struct netif *netif) {
    netif->name[0] = 's';
    netif->name[1] = 'k';
    netif->output = lwip_netif_output;
    netif->mtu = 1400; // Leave headroom for wfb-ng encapsulation.
    netif->flags = NETIF_FLAG_LINK_UP;
    return ERR_OK;
}

void WebUiBridge::flush_to_sky(ClientSession *session) {
    if (!session || session->closed || !session->connected || !session->tpcb || session->to_sky_buf.empty()) {
        return;
    }

    const size_t snd_buf = tcp_sndbuf(session->tpcb);
    const size_t to_send = std::min(snd_buf, session->to_sky_buf.size());
    if (to_send == 0) {
        return;
    }

    if (tcp_write(session->tpcb,
                  session->to_sky_buf.data(),
                  static_cast<u16_t>(to_send),
                  TCP_WRITE_FLAG_COPY) == ERR_OK) {
        tcp_output(session->tpcb);
        session->to_sky_buf.erase(session->to_sky_buf.begin(),
                                  session->to_sky_buf.begin() + static_cast<ptrdiff_t>(to_send));
    }
}

void WebUiBridge::flush_to_browser(ClientSession *session) {
    if (!session || session->client_socket == WFB_INVALID_SOCKET || session->to_browser_buf.empty()) {
        return;
    }

    // Drain as much as the non-blocking browser socket accepts; keep the remainder buffered.
    while (!session->to_browser_buf.empty()) {
        const ssize_t sent = send(session->client_socket,
                                  reinterpret_cast<const char *>(session->to_browser_buf.data()),
                                  static_cast<int>(session->to_browser_buf.size()),
                                  0);
        if (sent > 0) {
            session->to_browser_buf.erase(session->to_browser_buf.begin(),
                                          session->to_browser_buf.begin() + sent);
        } else if (sent < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
            break;
        } else {
            session->closed = true;
            break;
        }
    }
}

void WebUiBridge::close_session(ClientSession *session) {
    if (!session) {
        return;
    }
    if (session->client_socket != WFB_INVALID_SOCKET) {
        wfb_close(session->client_socket);
        session->client_socket = WFB_INVALID_SOCKET;
    }
    if (session->tpcb) {
        tcp_arg(session->tpcb, nullptr);
        tcp_close(session->tpcb);
        session->tpcb = nullptr;
    }
    delete session;
}

signed char WebUiBridge::lwip_tcp_recv(void *arg, struct tcp_pcb *tpcb, struct pbuf *p, signed char) {
    auto *session = static_cast<ClientSession *>(arg);
    if (!session || session->closed) {
        if (p) {
            pbuf_free(p);
        }
        return ERR_OK;
    }

    if (p == nullptr) {
        // Remote (sky end) closed the TCP connection.
        session->closed = true;
        return ERR_OK;
    }

    for (struct pbuf *q = p; q != nullptr; q = q->next) {
        const auto *bytes = static_cast<const uint8_t *>(q->payload);
        session->to_browser_buf.insert(session->to_browser_buf.end(), bytes, bytes + q->len);
    }

    tcp_recved(tpcb, p->tot_len);
    pbuf_free(p);

    if (session->owner) {
        session->owner->flush_to_browser(session);
    }
    return ERR_OK;
}

signed char WebUiBridge::lwip_tcp_sent(void *arg, struct tcp_pcb *, uint16_t) {
    auto *session = static_cast<ClientSession *>(arg);
    if (session && session->owner) {
        session->owner->flush_to_sky(session);
    }
    return ERR_OK;
}

void WebUiBridge::lwip_tcp_err(void *arg, signed char err) {
    auto *session = static_cast<ClientSession *>(arg);
    if (session) {
        // LwIP has already freed the PCB before invoking tcp_err.
        session->tpcb = nullptr;
        session->closed = true;
        GuiInterface::Instance().PutLog(LogLevel::Warn, "WebUiBridge: LwIP TCP error {}", static_cast<int>(err));
    }
}

signed char WebUiBridge::lwip_tcp_connected(void *arg, struct tcp_pcb *, signed char err) {
    auto *session = static_cast<ClientSession *>(arg);
    if (!session || err != ERR_OK) {
        if (session) {
            session->closed = true;
        }
        return ERR_OK;
    }

    session->connected = true;
    if (session->owner) {
        session->owner->flush_to_sky(session);
    }
    return ERR_OK;
}

void WebUiBridge::lwip_thread_func() {
    // All LwIP raw API calls stay pinned to this single thread to avoid locking.
    lwip_init();

    struct netif sky_netif = {};
    ip4_addr_t ipaddr = {};
    ip4_addr_t netmask = {};
    ip4_addr_t gw = {};
    ip4addr_aton(local_ip_.c_str(), &ipaddr);
    IP4_ADDR(&netmask, 255, 255, 255, 0);
    ip4addr_aton(sky_ip_.c_str(), &gw);

    netif_add(&sky_netif, &ipaddr, &netmask, &gw, this, lwip_netif_init, ip_input);
    netif_set_default(&sky_netif);
    netif_set_up(&sky_netif);
    netif_set_link_up(&sky_netif);

    int opt = 1;

    // 1. UDP downlink socket receiving [2-byte BE length][IPv4 packet] from wfb-ng aggregator.
    const int udp_recv_fd = socket(AF_INET, SOCK_DGRAM, 0);
    wfb_setsockopt(udp_recv_fd, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char *>(&opt), sizeof(opt));
    struct sockaddr_in bind_addr = {};
    bind_addr.sin_family = AF_INET;
    bind_addr.sin_port = htons(udp_rx_port_);
    bind_addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(udp_recv_fd, reinterpret_cast<struct sockaddr *>(&bind_addr), sizeof(bind_addr)) < 0) {
        GuiInterface::Instance().PutLog(LogLevel::Error,
                                        "WebUiBridge: failed to bind UDP rx port {}",
                                        udp_rx_port_);
        netif_remove(&sky_netif);
        wfb_close(udp_recv_fd);
        running_ = false;
        return;
    }

    // 2. Local TCP proxy listener for browser HTTP requests.
    const wfb_socket_t server_fd = socket(AF_INET, SOCK_STREAM, 0);
    wfb_setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char *>(&opt), sizeof(opt));
    struct sockaddr_in server_addr = {};
    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(local_proxy_port_);
    server_addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(server_fd, reinterpret_cast<struct sockaddr *>(&server_addr), sizeof(server_addr)) < 0 ||
        listen(server_fd, 8) < 0) {
        GuiInterface::Instance().PutLog(LogLevel::Error,
                                        "WebUiBridge: failed to listen on 127.0.0.1:{}",
                                        local_proxy_port_);
        netif_remove(&sky_netif);
        wfb_close(udp_recv_fd);
        wfb_close(server_fd);
        running_ = false;
        return;
    }

    uint8_t udp_buf[kMaxPacketBuf];
    uint8_t tcp_buf[kMaxPacketBuf];
    auto last_timer = std::chrono::steady_clock::now();

    while (running_) {
        fd_set read_fds;
        fd_set write_fds;
        FD_ZERO(&read_fds);
        FD_ZERO(&write_fds);

        FD_SET(udp_recv_fd, &read_fds);
        FD_SET(server_fd, &read_fds);
        wfb_socket_t max_fd = std::max(static_cast<wfb_socket_t>(udp_recv_fd), server_fd);

        for (auto &pair : active_sessions_) {
            ClientSession *session = pair.second;
            if (session->closed || session->client_socket == WFB_INVALID_SOCKET) {
                continue;
            }
            FD_SET(session->client_socket, &read_fds);
            if (!session->to_browser_buf.empty()) {
                FD_SET(session->client_socket, &write_fds);
            }
            max_fd = std::max(max_fd, session->client_socket);
        }

        struct timeval tv = {0, kSelectTimeoutUs};
        const int activity = select(static_cast<int>(max_fd + 1), &read_fds, &write_fds, nullptr, &tv);

        if (activity > 0) {
            // A. Downlink IP packets from the sky end.
            if (FD_ISSET(udp_recv_fd, &read_fds)) {
                const ssize_t len = recv(udp_recv_fd, reinterpret_cast<char *>(udp_buf), sizeof(udp_buf), 0);
                if (len > 2) {
                    const uint16_t ip_len = static_cast<uint16_t>(len - 2);
                    struct pbuf *p = pbuf_alloc(PBUF_RAW, ip_len, PBUF_POOL);
                    if (p != nullptr) {
                        pbuf_take(p, udp_buf + 2, ip_len);
                        if (sky_netif.input(p, &sky_netif) != ERR_OK) {
                            pbuf_free(p);
                        }
                    }
                }
            }

            // B. Accept incoming browser connections.
            if (FD_ISSET(server_fd, &read_fds)) {
                const wfb_socket_t client_socket = accept(server_fd, nullptr, nullptr);
                if (client_socket != WFB_INVALID_SOCKET) {
                    set_nonblocking(client_socket);

                    auto *session = new ClientSession();
                    session->owner = this;
                    session->client_socket = client_socket;

                    struct tcp_pcb *tpcb = tcp_new();
                    ip4_addr_t dest_ip = {};
                    if (tpcb && ip4addr_aton(sky_ip_.c_str(), &dest_ip)) {
                        session->tpcb = tpcb;
                        tcp_arg(tpcb, session);
                        tcp_recv(tpcb, lwip_tcp_recv);
                        tcp_sent(tpcb, lwip_tcp_sent);
                        tcp_err(tpcb, lwip_tcp_err);

                        if (tcp_connect(tpcb, &dest_ip, sky_port_, lwip_tcp_connected) == ERR_OK) {
                            active_sessions_[client_socket] = session;
                        } else {
                            close_session(session);
                        }
                    } else {
                        if (tpcb) {
                            tcp_close(tpcb);
                        }
                        close_session(session);
                    }
                }
            }

            // C. Pump bidirectional browser socket traffic.
            for (auto it = active_sessions_.begin(); it != active_sessions_.end();) {
                ClientSession *session = it->second;
                const wfb_socket_t sock = session->client_socket;

                if (sock != WFB_INVALID_SOCKET && FD_ISSET(sock, &write_fds)) {
                    flush_to_browser(session);
                }

                if (!session->closed && sock != WFB_INVALID_SOCKET && FD_ISSET(sock, &read_fds)) {
                    const ssize_t r_len = recv(sock, reinterpret_cast<char *>(tcp_buf), sizeof(tcp_buf), 0);
                    if (r_len > 0) {
                        session->to_sky_buf.insert(session->to_sky_buf.end(), tcp_buf, tcp_buf + r_len);
                        flush_to_sky(session);
                    } else if (r_len == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
                        session->closed = true;
                    }
                }

                if (session->closed && session->to_browser_buf.empty()) {
                    close_session(session);
                    it = active_sessions_.erase(it);
                } else {
                    ++it;
                }
            }
        }

        // Drive LwIP retransmissions, delayed ACKs, and TIME_WAIT timers.
        const auto now = std::chrono::steady_clock::now();
        if (std::chrono::duration_cast<std::chrono::milliseconds>(now - last_timer).count() >= kLwipTimerIntervalMs) {
            sys_check_timeouts();
            last_timer = now;
        }
    }

    for (auto &pair : active_sessions_) {
        close_session(pair.second);
    }
    active_sessions_.clear();

    netif_remove(&sky_netif);
    wfb_close(udp_recv_fd);
    wfb_close(server_fd);
}
