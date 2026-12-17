#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

/// Detects H264 or H265 from the NAL header at the start of RTP payloads.
/// Every packet of a single NAL, aggregation or fragmentation unit starts with a NAL header,
/// so detection works on any packet, including when joining mid-stream.
class RtpCodecDetector {
public:
    static constexpr int VOTE_PACKETS = 16;

    /// Feed one RTP packet. Returns the codec ("H264" or "H265") once a vote window is decided.
    std::optional<std::string> feed(const uint8_t *packet, size_t size);

    void reset();

    static bool looks_like_h265(const uint8_t *payload, size_t size);
    static bool looks_like_h264(const uint8_t *payload, size_t size);

private:
    int packets_ = 0;
    int h265_votes_ = 0;
    int h264_votes_ = 0;
};

/// Parsed fields of an RTP fixed header.
struct RtpPacketInfo {
    uint8_t payload_type;
    uint16_t seq;
    uint32_t timestamp;
    uint32_t ssrc;
    size_t payload_offset;
    size_t payload_size;
};

/// Parse an RTP packet. Returns nothing if it is not RTP version 2 or is truncated.
std::optional<RtpPacketInfo> parse_rtp(const uint8_t *packet, size_t size);

/// Returns the SDP rtpmap string (e.g. "opus/48000/2") if the RTP payload type
/// corresponds to a known audio stream, or std::nullopt for video streams.
inline std::optional<std::string> detect_rtp_audio_rtpmap(uint8_t payload_type) {
    switch (payload_type) {
        case 0:
            return "PCMU/8000";
        case 8:
            return "PCMA/8000";
        case 98:
        case 111:
            return "opus/48000/2";
        default:
            return std::nullopt;
    }
}

/// Counts RTP loss and reordering per 1 s window and computes RFC 3550 interarrival jitter.
/// Not thread-safe. The caller publishes the results.
class RtpStreamStats {
public:
    using Clock = std::chrono::steady_clock;

    static constexpr int CLOCK_RATE = 90000;
    static constexpr int MAX_DROPOUT = 3000;
    static constexpr int MAX_MISORDER = 100;

    struct Window {
        int received = 0;
        int lost = 0;
        int reordered = 0;
    };

    /// Account for one packet. Returns false if the SSRC changed and the stats were reset.
    bool on_packet(const RtpPacketInfo &info, Clock::time_point arrival);

    /// Close the current window if 1 s has passed since it opened.
    /// Returns true when a window was closed.
    bool tick(Clock::time_point now);

    /// Stats of the last closed window.
    Window last_window() const {
        return last_window_;
    }

    /// Interarrival jitter in ms, or empty until at least two packets have been measured.
    std::optional<double> jitter_ms() const {
        if (!has_jitter_) {
            return std::nullopt;
        }
        return jitter_ / (CLOCK_RATE / 1000.0);
    }

    void reset();

private:
    bool started_ = false;
    uint32_t ssrc_ = 0;

    // Extended highest sequence number.
    int64_t max_seq_ = 0;
    Clock::time_point window_start_;
    Window current_;
    // Sequence numbers skipped in the current window.
    int gaps_ = 0;
    Window last_window_;

    // RFC 3550 A.8, in RTP timestamp units.
    bool has_transit_ = false;
    bool has_jitter_ = false;
    int64_t transit_ = 0;
    double jitter_ = 0;
    Clock::time_point first_arrival_;

    void start_window(Clock::time_point now);
};
