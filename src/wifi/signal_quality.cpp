#include "signal_quality.h"

#include <chrono>
#include <random>

namespace {

std::string generate_random_string(size_t length) {
    const std::string characters = "abcdefghijklmnopqrstuvwxyz";
    std::random_device rd;
    std::mt19937 gen(rd());
    std::uniform_int_distribution<> distrib(0, characters.size() - 1);

    std::string result;
    result.reserve(length);
    for (size_t i = 0; i < length; ++i) {
        result += characters[distrib(gen)];
    }
    return result;
}

} // namespace

// Remove RSSI samples older than 1 second
void SignalQualityCalculator::cleanup_old_rssi_data() {
    const auto now = std::chrono::steady_clock::now();
    const auto cutoff = now - averaging_window_;

    // Erase-remove idiom for data older than cutoff
    std::erase_if(rssi_data_, [&](const RssiEntry &entry) { return entry.timestamp < cutoff; });
}

void SignalQualityCalculator::cleanup_old_snr_data() {
    const auto now = std::chrono::steady_clock::now();
    const auto cutoff = now - averaging_window_;

    // Erase-remove idiom for data older than cutoff
    std::erase_if(snr_data_, [&](const SnrEntry &entry) { return entry.timestamp < cutoff; });
}

void SignalQualityCalculator::cleanup_old_fec_data() {
    const auto now = std::chrono::steady_clock::now();
    const auto cutoff = now - averaging_window_;

    std::erase_if(fec_data_, [&](const FecEntry &entry) { return entry.timestamp < cutoff; });
}

void SignalQualityCalculator::add_rssi(uint8_t ant1, uint8_t ant2) {
    std::lock_guard lock(mutex_);

    RssiEntry entry;
    entry.timestamp = std::chrono::steady_clock::now();
    entry.ant1 = ant1;
    entry.ant2 = ant2;
    rssi_data_.push_back(entry);
}

void SignalQualityCalculator::add_snr(int8_t ant1, int8_t ant2) {
    std::lock_guard lock(mutex_);

    SnrEntry entry;
    entry.timestamp = std::chrono::steady_clock::now();
    entry.ant1 = ant1;
    entry.ant2 = ant2;
    snr_data_.push_back(entry);
}

SignalQualityCalculator::SignalQuality SignalQualityCalculator::calculate_signal_quality() {
    SignalQuality ret;
    std::lock_guard lock(mutex_);

    // Make sure we clean up old data first
    cleanup_old_rssi_data();
    cleanup_old_snr_data();
    cleanup_old_fec_data();

    auto avg_rssi = get_average(rssi_data_);
    auto avg_snr = get_average(snr_data_);

    auto [p_recovered, p_lost, p_total] = get_accumulated_fec_data();

    ret.lost_last_second = p_lost;
    ret.recovered_last_second = p_recovered;
    ret.total_last_second = p_total;

    // Convert devourer raw phy-status values to physical units (see devourer/src/RxQuality.h):
    //   rssi_dbm = rssi_raw - 110
    //   snr_db   = snr_raw / 2
    const double rssi_dbm[2] = {avg_rssi.first - 110.0, avg_rssi.second - 110.0};
    const double snr_db[2] = {avg_snr.first / 2.0, avg_snr.second / 2.0};

    ret.rssi[0] = round(rssi_dbm[0]);
    ret.rssi[1] = round(rssi_dbm[1]);
    ret.snr[0] = round(snr_db[0]);
    ret.snr[1] = round(snr_db[1]);
    ret.idr_code = idr_code_;

    // Map RSSI [-85, -35] dBm and SNR [10, 25] dB to [1000, 2000].
    const double rssi0 = map_range(rssi_dbm[0], -85.0, -35.0, 1000.0, 2000.0);
    const double rssi1 = map_range(rssi_dbm[1], -85.0, -35.0, 1000.0, 2000.0);

    const double snr0 = map_range(snr_db[0], 10.0, 25.0, 1000.0, 2000.0);
    const double snr1 = map_range(snr_db[1], 10.0, 25.0, 1000.0, 2000.0);

    // Link Score = (weight1 * RSSI) + (weight2 * SNR)
    // See https://github.com/OpenIPC/adaptive-link
    ret.link_score[0] = round(0.5 * rssi0 + 0.5 * snr0);
    ret.link_score[1] = round(0.5 * rssi1 + 0.5 * snr1);

    return ret;
}

std::tuple<uint32_t, uint32_t, uint32_t> SignalQualityCalculator::get_accumulated_fec_data() const {
    uint32_t p_recovered = 0;
    uint32_t p_all = 0;
    uint32_t p_lost = 0;

    for (const auto &data : fec_data_) {
        p_all += data.all;
        p_recovered += data.recovered;
        p_lost += data.lost;
    }

    return {p_recovered, p_lost, p_all};
}

void SignalQualityCalculator::add_fec(uint32_t p_all, uint32_t p_recovered, uint32_t p_lost) {
    std::lock_guard lock(mutex_);

    FecEntry entry;
    entry.timestamp = std::chrono::steady_clock::now();
    entry.all = p_all;
    entry.recovered = p_recovered;
    entry.lost = p_lost;

    if (p_lost > 0) {
        idr_code_ = generate_random_string(4);
    }

    fec_data_.push_back(entry);
}
