#include "rtp_stream_stats.h"

#include <algorithm>
#include <cmath>

namespace {

constexpr size_t RTP_HEADER_SIZE = 12;

uint16_t read_be16(const uint8_t *p) {
    return static_cast<uint16_t>((p[0] << 8) | p[1]);
}

uint32_t read_be32(const uint8_t *p) {
    return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) | p[3];
}

} // namespace

std::optional<RtpPacketInfo> parse_rtp(const uint8_t *packet, size_t size) {
    if (size < RTP_HEADER_SIZE || (packet[0] >> 6) != 2) {
        return std::nullopt;
    }

    const bool padding = packet[0] & 0x20;
    const bool extension = packet[0] & 0x10;
    const size_t csrc_count = packet[0] & 0x0F;

    size_t offset = RTP_HEADER_SIZE + csrc_count * 4;
    if (extension) {
        if (size < offset + 4) {
            return std::nullopt;
        }
        offset += 4 + read_be16(packet + offset + 2) * 4;
    }

    size_t end = size;
    if (padding) {
        const size_t padding_size = packet[size - 1];
        if (padding_size > size) {
            return std::nullopt;
        }
        end = size - padding_size;
    }

    if (offset > end) {
        return std::nullopt;
    }

    RtpPacketInfo info{};
    info.payload_type = packet[1] & 0x7F;
    info.seq = read_be16(packet + 2);
    info.timestamp = read_be32(packet + 4);
    info.ssrc = read_be32(packet + 8);
    info.payload_offset = offset;
    info.payload_size = end - offset;
    return info;
}

bool RtpCodecDetector::looks_like_h265(const uint8_t *payload, size_t size) {
    if (size < 2 || (payload[0] & 0x80)) {
        return false;
    }
    const int type = (payload[0] >> 1) & 0x3F;
    const bool valid_type = type <= 40 || type == 48 || type == 49;
    // Layer id spans both bytes and must be 0. Temporal id plus one (low 3 bits) must be nonzero.
    const int layer_id = ((payload[0] & 0x01) << 5) | (payload[1] >> 3);
    const int temporal_id_plus1 = payload[1] & 0x07;
    return valid_type && layer_id == 0 && temporal_id_plus1 != 0;
}

bool RtpCodecDetector::looks_like_h264(const uint8_t *payload, size_t size) {
    if (size < 1 || (payload[0] & 0x80)) {
        return false;
    }
    const int type = payload[0] & 0x1F;
    return (type >= 1 && type <= 23) || type == 24 || type == 28;
}

std::optional<std::string> RtpCodecDetector::feed(const uint8_t *packet, size_t size) {
    const auto info = parse_rtp(packet, size);
    if (!info) {
        return std::nullopt;
    }

    const uint8_t *payload = packet + info->payload_offset;
    if (looks_like_h265(payload, info->payload_size)) {
        h265_votes_++;
    }
    if (looks_like_h264(payload, info->payload_size)) {
        h264_votes_++;
    }
    packets_++;

    if (packets_ < VOTE_PACKETS) {
        return std::nullopt;
    }

    // H265 headers also tend to pass the looser H264 check, so H265 wins when both have a majority.
    std::optional<std::string> codec;
    if (h265_votes_ * 2 > packets_) {
        codec = "H265";
    } else if (h264_votes_ * 2 > packets_) {
        codec = "H264";
    }

    // Undecided: start a new vote window.
    reset();
    return codec;
}

void RtpCodecDetector::reset() {
    packets_ = 0;
    h265_votes_ = 0;
    h264_votes_ = 0;
}

void RtpStreamStats::reset() {
    *this = RtpStreamStats();
}

void RtpStreamStats::start_window(Clock::time_point now) {
    window_start_ = now;
    current_ = {};
    gaps_ = 0;
}

bool RtpStreamStats::on_packet(const RtpPacketInfo &info, Clock::time_point arrival) {
    bool ssrc_kept = true;

    if (started_ && info.ssrc != ssrc_) {
        reset();
        ssrc_kept = false;
    }

    if (!started_) {
        started_ = true;
        ssrc_ = info.ssrc;
        max_seq_ = info.seq;
        first_arrival_ = arrival;
        start_window(arrival);
        current_.received++;
    } else {
        const auto delta = static_cast<int16_t>(static_cast<uint16_t>(info.seq - static_cast<uint16_t>(max_seq_)));

        if (delta > 0 && delta < MAX_DROPOUT) {
            max_seq_ += delta;
            gaps_ += delta - 1;
            current_.received++;
        } else if (delta < 0 && delta > -MAX_MISORDER) {
            // Late packet. Its slot was already expected, so it is not lost.
            current_.received++;
            current_.reordered++;
        } else if (delta == 0) {
            // Duplicate.
            return ssrc_kept;
        } else {
            // Sequence jump (sender restart). Resync without counting loss.
            max_seq_ = info.seq;
            current_.received++;
            has_transit_ = false;
        }
    }

    // RFC 3550 interarrival jitter.
    const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(arrival - first_arrival_).count();
    const int64_t arrival_units = elapsed * CLOCK_RATE / 1000000;
    // Unwrap the 32-bit timestamp relative to arrival so that transit stays continuous.
    const int64_t transit = static_cast<int32_t>(static_cast<uint32_t>(arrival_units) - info.timestamp);
    if (has_transit_) {
        const auto d = static_cast<double>(static_cast<int32_t>(static_cast<uint32_t>(transit - transit_)));
        jitter_ += (std::abs(d) - jitter_) / 16.0;
        has_jitter_ = true;
    }
    transit_ = transit;
    has_transit_ = true;

    return ssrc_kept;
}

bool RtpStreamStats::tick(Clock::time_point now) {
    if (!started_ || now - window_start_ < std::chrono::seconds(1)) {
        return false;
    }

    // Late packets fill gaps. One whose gap fell in the previous window leaves that window overcounted by one.
    last_window_ = current_;
    last_window_.lost = std::max(0, gaps_ - current_.reordered);

    start_window(now);
    return true;
}
