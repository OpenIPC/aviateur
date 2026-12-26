#pragma once

#include <array>
#include <span>
#include <vector>

#include "wfb-ng/protocol/wifibroadcast.hpp"

/// An IEEE 802.11 (Wi-Fi) packet, formally known as a MAC frame.
class RxFrame {
public:
    explicit RxFrame(const std::span<uint8_t> &data) : _data(data) {}

    std::span<uint8_t> ControlField() const {
        return {_data.data(), 2};
    }
    std::span<uint8_t> Duration() const {
        return {_data.data() + 2, 2};
    }
    /// Receiver address
    std::span<uint8_t> MacAp() const {
        return {_data.data() + 4, 6};
    }
    /// Transmitter address
    std::span<uint8_t> MacSrcUniqueIdPart() const {
        return {_data.data() + 10, 1};
    }
    std::span<uint8_t> MacSrcNoncePart1() const {
        return {_data.data() + 11, 4};
    }
    std::span<uint8_t> MacSrcRadioPort() const {
        return {_data.data() + 15, 1};
    }
    /// Destination address
    std::span<uint8_t> MacDstUniqueIdPart() const {
        return {_data.data() + 16, 1};
    }
    std::span<uint8_t> MacDstNoncePart2() const {
        return {_data.data() + 17, 4};
    }
    std::span<uint8_t> MacDstRadioPort() const {
        return {_data.data() + 21, 1};
    }
    std::span<uint8_t> SequenceControl() const {
        return {_data.data() + 22, 2};
    }
    std::span<uint8_t> PayloadSpan() const {
        if (_data.size() < kMinFrameSize) {
            return {};
        }
        return {_data.data() + sizeof(ieee80211_header), _data.size() - kMinFrameSize};
    }
    std::span<uint8_t> GetNonce() const {
        std::array<uint8_t, 8> data;
        std::copy(_data.begin() + 11, _data.begin() + 15, data.begin());
        std::copy(_data.begin() + 17, _data.begin() + 21, data.begin() + 4);
        return {data.data(), data.size()};
    }

    bool IsValidWfbFrame() const {
        if (_data.size() < kMinFrameSize) return false;
        if (!IsDataFrame()) return false;
        const auto payload = PayloadSpan();
        if (payload.empty() || payload.size() > MAX_FORWARDER_PACKET_SIZE) return false;
        if (!HasValidAirGndId()) return false;
        if (!HasValidRadioPort()) return false;
        return true;
    }

    uint8_t GetValidAirGndId() const {
        return _data[10];
    }

    bool MatchesChannelID(const uint8_t *channel_id) const {
        //        0x57, 0x42, 0xaa, 0xbb, 0xcc, 0xdd,   // last four bytes are replaced by channel_id (x2)
        return _data[10] == 0x57 && _data[11] == 0x42 && _data[12] == channel_id[0] && _data[13] == channel_id[1] &&
               _data[14] == channel_id[2] && _data[15] == channel_id[3] && _data[16] == 0x57 && _data[17] == 0x42 &&
               _data[18] == channel_id[0] && _data[19] == channel_id[1] && _data[20] == channel_id[2] &&
               _data[21] == channel_id[3];
    }

private:
    std::span<uint8_t> _data;

    /// IEEE 802.11 Frame Check Sequence (FCS) trailer length in bytes.
    static constexpr size_t kFcsSize = 4;
    static constexpr size_t kMinFrameSize = sizeof(ieee80211_header) + kFcsSize;

    /// Frame control value for QoS data
    static constexpr std::array<uint8_t, 2> _dataHeader = {uint8_t(0x08), uint8_t(0x01)};

    bool IsDataFrame() const {
        return _data.size() >= 2 && _data[0] == _dataHeader[0] && _data[1] == _dataHeader[1];
    }

    bool HasValidAirGndId() const {
        return _data.size() >= 18 && _data[10] == _data[16];
    }

    bool HasValidRadioPort() const {
        return _data.size() >= 22 && _data[15] == _data[21];
    }
};
