#pragma once

#include <array>
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "net_compat.h"
#include "signal_quality.h"
#include "video_link.h"

#if defined(_WIN32) || defined(__APPLE__)
    #ifdef _WIN32
        #include <winsock2.h> // To solve winsock.h redefinition errors, include before libusb.h
    #endif
    #include <libusb.h>
#else
    #include <libusb-1.0/libusb.h>
#endif

#ifndef INVALID_SOCKET
    #define INVALID_SOCKET (-1)
#endif

#include "IRadio.h"
#include "RxPacket.h"
#include "WiFiDriver.h"
#include "fec_controller.h"
#include "tx_frame.h"
#include "web_ui_bridge.h"

struct DeviceId {
    uint16_t vendor_id;
    uint16_t product_id;
    uint8_t bus_num;
    uint8_t port_num;
    /// Human-readable, shown in the UI, e.g. "RTL8812AU-VS [1:11]".
    std::string display_name;
    /// True for adapters devourer can actually drive; these sort to the top.
    bool known_adapter = false;

    [[nodiscard]] bool matches_saved_name(const std::string &saved) const {
        return !saved.empty() && saved == display_name;
    }
};

class AggregatorX;

constexpr int ANTENNA_COUNT = 2;
constexpr uint32_t DEFAULT_LINK_ID = 7669206;

/// Receive packets from a Wi-Fi adapter.
class WfbngLink : public VideoLink {
public:
    WfbngLink();
    ~WfbngLink();

    static std::vector<DeviceId> get_device_list();

    /// Start Wi-Fi monitoring with a device.
    bool start(const DeviceId &deviceId, uint8_t channel, int channelWidth, const std::string &kPath);

    void stop();

    bool get_alink_enabled() const;

    void enable_alink(bool enable);

    int get_alink_tx_power() const;

    void set_alink_tx_power(int tx_power);

    bool is_web_ui_bridge_running() const;

    uint16_t get_web_ui_bridge_port() const;

    void set_link_id(uint32_t id) {
        link_id = id;
    }
    uint32_t get_link_id() const {
        return link_id;
    }

    /// Process a 802.11 frame.
    void handle_80211_frame(const Packet &packet);

    std::vector<int> get_link_score() const override;

    int get_packet_loss() const override;

    std::optional<double> get_jitter_ms() const override {
        return std::nullopt;
    }

protected:
    libusb_context *ctx{};
    libusb_device_handle *dev_handle{};

    std::shared_ptr<std::thread> usb_thread;
    std::unique_ptr<IRadio> rtl_device;

    // In case a link is stopped before initializing an RTL device.
    std::atomic<bool> exit_requested{false};

    std::string key_path;

    bool first_rtp_packet_received = false;

    /// Unique identifier for this link. Must match between transmitter and receiver.
    /// Use different values for separate links to avoid interference.
    uint32_t link_id = DEFAULT_LINK_ID;

    std::mutex agg_mutex;

    std::unique_ptr<AggregatorX> video_aggregator;
    std::unique_ptr<AggregatorX> udp_aggregator;

    std::shared_ptr<SignalQualityCalculator> signal_quality_calculator;
    std::array<std::atomic<int>, ANTENNA_COUNT> link_score_{1000, 1000}; // [1000, 2000]
    std::atomic<bool> has_second_antenna_{false};
    std::atomic<int64_t> last_video_frame_time_ns_{0};
    int packets_lost_ = 0; // Number over the last second

    // --------------- Adaptive link
    std::unique_ptr<std::thread> usb_event_thread;
    std::unique_ptr<std::thread> usb_tx_thread;
    std::recursive_mutex thread_mutex;
    std::shared_ptr<TxFrame> tx_frame;
    std::atomic<bool> alink_should_stop{false};
    std::unique_ptr<std::thread> link_quality_thread;
    FecController fec_controller;

    void start_link_quality_thread();

    void stop_adaptive_link();

    void init_thread(std::unique_ptr<std::thread> &thread,
                     const std::function<std::unique_ptr<std::thread>()> &init_func);

    void destroy_thread(std::unique_ptr<std::thread> &thread);

    bool alink_enabled = false;
    int alink_tx_power = 30;
    // --------------- Adaptive link

    std::unique_ptr<WebUiBridge> web_ui_bridge_;
};
