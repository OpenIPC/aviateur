#include "apfpv_link.h"

#include <vector>

#include "net_compat.h"

namespace {

constexpr int POLL_TIMEOUT_MS = 100;
constexpr int RX_BUFFER_SIZE = 4 * 1024 * 1024;
constexpr size_t MAX_DATAGRAM_SIZE = 65536;
// Another sender is accepted only after the current one has been silent this long.
constexpr auto SOURCE_TIMEOUT = std::chrono::seconds(1);

} // namespace

ApfpvLink::ApfpvLink(Callbacks callbacks)
    : callbacks_(std::move(callbacks)), signal_monitor_([this] {
          std::lock_guard lock(drone_address_mutex_);
          return drone_address_.empty() ? configured_drone_address_ : drone_address_;
      }) {
#ifdef _WIN32
    WSADATA wsaData;
    if (WSAStartup(MAKEWORD(2, 2), &wsaData) != 0) {
        log(true, "WSAStartup failed");
    }
#endif
}

ApfpvLink::~ApfpvLink() {
    stop();

#ifdef _WIN32
    WSACleanup();
#endif
}

void ApfpvLink::log(bool is_error, const std::string &message) const {
    if (callbacks_.on_log) {
        callbacks_.on_log(is_error, message);
    }
}

bool ApfpvLink::start(int port,
                      int player_video_port,
                      int player_audio_port,
                      const std::optional<std::string> &codec,
                      const std::string &drone_address) {
    if (thread_) {
        log(true, "APFPV link already started");
        return false;
    }

    player_video_port_ = player_video_port;
    player_audio_port_ = player_audio_port;
    codec_override_ = codec;
    {
        std::lock_guard lock(drone_address_mutex_);
        configured_drone_address_ = drone_address;
        drone_address_.clear();
    }

    rx_socket_ = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    tx_socket_ = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (rx_socket_ == WFB_INVALID_SOCKET || tx_socket_ == WFB_INVALID_SOCKET) {
        log(true, "Failed to create APFPV sockets");
        close_sockets();
        return false;
    }

    int reuse = 1;
    wfb_setsockopt(rx_socket_, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));

    int rx_buffer_size = RX_BUFFER_SIZE;
    wfb_setsockopt(rx_socket_, SOL_SOCKET, SO_RCVBUF, &rx_buffer_size, sizeof(rx_buffer_size));

    sockaddr_in bind_addr{};
    bind_addr.sin_family = AF_INET;
    bind_addr.sin_addr.s_addr = htonl(INADDR_ANY);
    bind_addr.sin_port = htons(static_cast<uint16_t>(port));
    if (bind(rx_socket_, reinterpret_cast<sockaddr *>(&bind_addr), sizeof(bind_addr)) != 0) {
        log(true, "Failed to bind UDP port " + std::to_string(port));
        close_sockets();
        return false;
    }

    // Stock APFPV sends to multicast. Unicast variants arrive on the same socket.
    ip_mreq mreq{};
    inet_pton(AF_INET, APFPV_MULTICAST_GROUP, &mreq.imr_multiaddr);
    mreq.imr_interface.s_addr = htonl(INADDR_ANY);
    if (wfb_setsockopt(rx_socket_, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mreq, sizeof(mreq)) != 0) {
        log(false, std::string("Failed to join multicast group ") + APFPV_MULTICAST_GROUP + ", unicast only");
    }

    log(false,
        "APFPV link listening on UDP " + std::to_string(port) +
            ", forwarding video to 127.0.0.1:" + std::to_string(player_video_port_) +
            ", audio to 127.0.0.1:" + std::to_string(player_audio_port_));

    should_stop_ = false;
    thread_ = std::make_unique<std::thread>([this] { run(); });
    signal_monitor_.start();
    return true;
}

void ApfpvLink::stop() {
    signal_monitor_.stop();
    should_stop_ = true;
    if (thread_) {
        if (thread_->joinable()) {
            thread_->join();
        }
        thread_.reset();
        log(false, "APFPV link stopped");
    }
    close_sockets();

    packets_lost_ = 0;
    packets_reordered_ = 0;
    packets_received_ = 0;
    has_jitter_ = false;
    jitter_ms_ = 0;
}

void ApfpvLink::close_sockets() {
    if (rx_socket_ != WFB_INVALID_SOCKET) {
        wfb_close(rx_socket_);
        rx_socket_ = WFB_INVALID_SOCKET;
    }
    if (tx_socket_ != WFB_INVALID_SOCKET) {
        wfb_close(tx_socket_);
        tx_socket_ = WFB_INVALID_SOCKET;
    }
}

std::vector<int> ApfpvLink::get_link_score() const {
    const auto station = signal_monitor_.get_station();
    if (!station) {
        return {};
    }
    return {WifiSignalMonitor::signal_to_link_score(station->signal_dbm)};
}

std::string ApfpvLink::get_drone_address() const {
    std::lock_guard lock(drone_address_mutex_);
    return drone_address_;
}

void ApfpvLink::run() {
    sockaddr_in player_addr{};
    player_addr.sin_family = AF_INET;
    player_addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    player_addr.sin_port = htons(static_cast<uint16_t>(player_video_port_));

    sockaddr_in audio_addr{};
    audio_addr.sin_family = AF_INET;
    audio_addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    audio_addr.sin_port = htons(static_cast<uint16_t>(player_audio_port_));

    std::vector<uint8_t> buffer(MAX_DATAGRAM_SIZE);

    RtpCodecDetector detector;
    RtpStreamStats stats;
    bool stream_announced = false;
    std::optional<std::pair<std::string, int>> video_stream;
    std::optional<std::pair<int, std::string>> audio_stream;
    uint32_t last_source = 0;
    RtpStreamStats::Clock::time_point last_source_arrival{};

    while (!should_stop_) {
        pollfd fds{};
        fds.fd = rx_socket_;
        fds.events = POLLIN;
        const int ready = wfb_poll(&fds, 1, POLL_TIMEOUT_MS);

        if (ready > 0 && (fds.revents & POLLIN)) {
            sockaddr_in source{};
            socklen_t source_len = sizeof(source);
            const auto size = recvfrom(rx_socket_,
                                       reinterpret_cast<char *>(buffer.data()),
                                       static_cast<int>(buffer.size()),
                                       0,
                                       reinterpret_cast<sockaddr *>(&source),
                                       &source_len);
            const auto arrival = RtpStreamStats::Clock::now();

            const auto info = size > 0 ? parse_rtp(buffer.data(), static_cast<size_t>(size)) : std::nullopt;
            // Drop non-RTP datagrams, and datagrams from other senders while the current one is active.
            if (info && (source.sin_addr.s_addr == last_source || arrival - last_source_arrival > SOURCE_TIMEOUT)) {
                last_source_arrival = arrival;

                if (callbacks_.on_packet) {
                    callbacks_.on_packet();
                }

                if (source.sin_addr.s_addr != last_source) {
                    last_source = source.sin_addr.s_addr;
                    char address[INET_ADDRSTRLEN] = {};
                    inet_ntop(AF_INET, &source.sin_addr, address, sizeof(address));
                    {
                        std::lock_guard lock(drone_address_mutex_);
                        drone_address_ = address;
                    }
                    log(false, std::string("APFPV drone address: ") + address);
                }

                if (const auto audio_rtpmap = detect_rtp_audio_rtpmap(info->payload_type)) {
                    if (player_audio_port_ > 0) {
                        wfb_sendto(tx_socket_,
                                   buffer.data(),
                                   static_cast<size_t>(size),
                                   0,
                                   reinterpret_cast<sockaddr *>(&audio_addr),
                                   sizeof(audio_addr));
                    }

                    const int audio_pt = static_cast<int>(info->payload_type);
                    if (!audio_stream || audio_stream->first != audio_pt || audio_stream->second != *audio_rtpmap) {
                        audio_stream = std::make_pair(audio_pt, *audio_rtpmap);
                        log(false,
                            "APFPV audio stream: " + *audio_rtpmap + ", payload type " + std::to_string(audio_pt));
                        if (stream_announced && video_stream && callbacks_.on_stream) {
                            callbacks_.on_stream(video_stream->first,
                                                 video_stream->second,
                                                 audio_stream->first,
                                                 audio_stream->second);
                        }
                    }
                } else {
                    // Forward unchanged. FFmpeg reads the stream through the SDP announced in on_stream.
                    wfb_sendto(tx_socket_,
                               buffer.data(),
                               static_cast<size_t>(size),
                               0,
                               reinterpret_cast<sockaddr *>(&player_addr),
                               sizeof(player_addr));

                    if (!stats.on_packet(*info, arrival)) {
                        log(false, "APFPV stream SSRC changed");
                        stream_announced = false;
                        video_stream.reset();
                        detector.reset();
                    }

                    if (!stream_announced) {
                        auto codec = codec_override_;
                        if (!codec) {
                            codec = detector.feed(buffer.data(), static_cast<size_t>(size));
                        }
                        if (codec) {
                            stream_announced = true;
                            video_stream = std::make_pair(*codec, static_cast<int>(info->payload_type));
                            log(false,
                                "APFPV stream: " + *codec + ", payload type " + std::to_string(info->payload_type));
                            if (callbacks_.on_stream) {
                                callbacks_.on_stream(video_stream->first,
                                                     video_stream->second,
                                                     audio_stream ? audio_stream->first : -1,
                                                     audio_stream ? audio_stream->second : "");
                            }
                        }
                    }
                }
            }
        }

        if (stats.tick(RtpStreamStats::Clock::now())) {
            const auto window = stats.last_window();
            packets_lost_ = window.lost;
            packets_reordered_ = window.reordered;
            packets_received_ = window.received;
            if (const auto jitter = stats.jitter_ms()) {
                jitter_ms_ = *jitter;
                has_jitter_ = true;
            }
        }
    }
}
