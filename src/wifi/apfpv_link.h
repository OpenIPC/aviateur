#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

#include "rtp_stream_stats.h"
#include "video_link.h"

constexpr int APFPV_DEFAULT_PORT = 5600;
constexpr auto APFPV_MULTICAST_GROUP = "224.0.0.1";

/// Receive APFPV video over the OS network stack and relay it to the player over loopback.
/// The drone sends plain RTP over UDP, either to multicast 224.0.0.1 or unicast to this host.
class ApfpvLink : public VideoLink {
public:
    struct Callbacks {
        /// Called on the relay thread when the codec of a new stream is known (also after an SSRC change).
        std::function<void(const std::string &codec, int payload_type)> on_stream;
        /// Called on the relay thread for every forwarded packet.
        std::function<void()> on_packet;
        std::function<void(bool is_error, const std::string &message)> on_log;
    };

    explicit ApfpvLink(Callbacks callbacks);
    ~ApfpvLink();

    /// Bind `port`, join the APFPV multicast group, and forward to 127.0.0.1:`player_port`.
    /// `codec` set to "H264" or "H265" skips detection.
    bool start(int port, int player_port, const std::optional<std::string> &codec = std::nullopt);

    void stop();

    /// Packets lost in the last 1 s window.
    int get_packet_loss() const override {
        return packets_lost_;
    }

    /// No signal data yet. The nl80211 monitor (C3) fills this.
    std::vector<int> get_link_score() const override {
        return {};
    }

    /// Packets received late or out of order in the last 1 s window.
    int get_packets_reordered() const {
        return packets_reordered_;
    }

    /// Packets received in the last 1 s window.
    int get_packets_received() const {
        return packets_received_;
    }

    /// RFC 3550 interarrival jitter.
    std::optional<double> get_jitter_ms() const override {
        return jitter_ms_.load();
    }

    /// Source IP of the last valid RTP packet. Empty until one arrives.
    std::string get_drone_address() const;

private:
    Callbacks callbacks_;

    int rx_socket_ = -1;
    int tx_socket_ = -1;
    int player_port_ = 0;
    std::optional<std::string> codec_override_;

    std::unique_ptr<std::thread> thread_;
    std::atomic<bool> should_stop_{false};

    std::atomic<int> packets_lost_{0};
    std::atomic<int> packets_reordered_{0};
    std::atomic<int> packets_received_{0};
    std::atomic<double> jitter_ms_{0};

    mutable std::mutex drone_address_mutex_;
    std::string drone_address_;

    void run();

    void close_sockets();

    void log(bool is_error, const std::string &message) const;
};
