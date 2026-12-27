#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "net_compat.h"

struct netif;
struct tcp_pcb;

/// User-space TCP/IP bridge that exposes the sky-end WebUI over localhost
/// using LwIP's raw API, avoiding TUN/VPN root privileges on desktop OSes.
class WebUiBridge {
public:
    WebUiBridge();
    ~WebUiBridge();

    WebUiBridge(const WebUiBridge &) = delete;
    WebUiBridge &operator=(const WebUiBridge &) = delete;

    bool start(uint16_t local_proxy_port = 8080,
               const std::string &local_ip = "10.5.0.1",
               const std::string &sky_ip = "10.5.0.10",
               uint16_t sky_port = 80,
               uint16_t udp_tx_port = 8001,
               uint16_t udp_rx_port = 8000);
    void stop();

    bool is_running() const {
        return running_;
    }

    uint16_t local_proxy_port() const {
        return local_proxy_port_;
    }

private:
    struct ClientSession {
        WebUiBridge *owner = nullptr;
        wfb_socket_t client_socket = WFB_INVALID_SOCKET;
        struct tcp_pcb *tpcb = nullptr;
        bool connected = false;
        bool closed = false;
        std::vector<uint8_t> to_sky_buf;
        std::vector<uint8_t> to_browser_buf;
    };

    void lwip_thread_func();
    void close_session(ClientSession *session);
    void flush_to_sky(ClientSession *session);
    void flush_to_browser(ClientSession *session);
    void send_outbound_ip_packet(const uint8_t *data, uint16_t len) const;

    // LwIP raw API callbacks (always invoked on lwip_thread_).
    static signed char lwip_netif_output(struct netif *netif, struct pbuf *p, const struct ip4_addr *ipaddr);
    static signed char lwip_netif_init(struct netif *netif);
    static signed char lwip_tcp_recv(void *arg, struct tcp_pcb *tpcb, struct pbuf *p, signed char err);
    static signed char lwip_tcp_sent(void *arg, struct tcp_pcb *tpcb, uint16_t len);
    static void lwip_tcp_err(void *arg, signed char err);
    static signed char lwip_tcp_connected(void *arg, struct tcp_pcb *tpcb, signed char err);

    std::atomic<bool> running_{false};
    std::unique_ptr<std::thread> lwip_thread_;

    uint16_t local_proxy_port_ = 8080;
    std::string local_ip_ = "10.5.0.1";
    std::string sky_ip_ = "10.5.0.10";
    uint16_t sky_port_ = 80;
    uint16_t udp_tx_port_ = 8001;
    uint16_t udp_rx_port_ = 8000;

    int udp_send_fd_ = -1;
    std::unordered_map<wfb_socket_t, ClientSession *> active_sessions_;
};
