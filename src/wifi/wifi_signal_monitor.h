#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

/// Station info for the access point this host is associated with, read via nl80211.
struct WifiStationInfo {
    std::string interface;
    int signal_dbm = 0;
    std::optional<int> signal_avg_dbm;
    std::optional<double> tx_bitrate_mbps;
    std::optional<double> rx_bitrate_mbps;
    std::optional<uint32_t> tx_retries;
    std::optional<uint32_t> tx_failed;
    std::optional<uint32_t> beacon_loss;
};

/// Poll the Wi-Fi station on the interface whose IPv4 subnet contains the drone address.
/// Linux only. Other platforms compile to a stub that never reports data.
class WifiSignalMonitor {
public:
    /// Returns the drone address to locate the interface by. Called on the monitor thread.
    using AddressSource = std::function<std::string()>;

    explicit WifiSignalMonitor(AddressSource address_source);
    ~WifiSignalMonitor();

    void start();

    void stop();

    /// Latest station info. Empty when no interface or station was found.
    std::optional<WifiStationInfo> get_station() const;

    /// Map signal strength to the HUD link score range [1000, 2000].
    static int signal_to_link_score(int signal_dbm);

private:
    AddressSource address_source_;

    std::unique_ptr<std::thread> thread_;
    std::atomic<bool> should_stop_{false};
    std::mutex stop_mutex_;
    std::condition_variable stop_cv_;

    mutable std::mutex station_mutex_;
    std::optional<WifiStationInfo> station_;

    void run();
};
