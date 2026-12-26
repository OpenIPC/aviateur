#pragma once

#include <mini/ini.h>
#include <vecgui/app.h>
#include <vecgui/common/signal.h>
#include <vecgui/servers/translation_server.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "gui/update_checker.h"
#include "wifi/apfpv_link.h"
#include "wifi/wfbng_link.h"

#define CONFIG_FILE "config.ini"

#define CONFIG_CONFIG "config"
#define CONFIG_VERSION "version"

#define CONFIG_WIFI "wifi"
#define WIFI_DEVICE "pid_vid"
#define WIFI_CHANNEL "channel"
#define WIFI_CHANNEL_WIDTH_MODE "channel_width_mode"
#define WIFI_GS_KEY "key"
#define WIFI_ALINK_ENABLED "alink_enabled"
#define WIFI_ALINK_TX_POWER "alink_tx_power"
#define WIFI_FORWARD_PORT "forward_port"
#define WIFI_LINK_ID "link_id"

#define CONFIG_APFPV "apfpv"
#define APFPV_PORT "port"
#define APFPV_DRONE_ADDRESS "drone_address"

#define CONFIG_SETTINGS "settings"
#define CONFIG_SETTINGS_LANG "language"
#define CONFIG_SETTINGS_DARK_MODE "dark_mode"
#define CONFIG_SETTINGS_RENDER_BACKEND "render_backend"
#define CONFIG_SETTINGS_AUTO_CHECK_UPDATE "auto_check_update"
#define CONFIG_SETTINGS_AUTO_RECORD "auto_record"

#define DEFAULT_PORT 52356

constexpr auto LOGGER_MODULE = "Aviateur";

/// Bump this if the config structure changes.
constexpr auto CONFIG_VERSION_NUM = 10;

inline const vecgui::ColorU GREEN = vecgui::ColorU(78, 135, 82);
inline const vecgui::ColorU RED = vecgui::ColorU(201, 79, 79);
inline const vecgui::ColorU YELLOW = vecgui::ColorU(255, 201, 14);

inline const std::map<int, std::string> CHANNELS = {
    // 2.4GHz
    {1, "2412 MHz [1]"},
    {2, "2417 MHz [2]"},
    {3, "2422 MHz [3]"},
    {4, "2427 MHz [4]"},
    {5, "2432 MHz [5]"},
    {6, "2437 MHz [6]"},
    {7, "2442 MHz [7]"},
    {8, "2447 MHz [8]"},
    {9, "2452 MHz [9]"},
    {10, "2457 MHz [10]"},
    {11, "2462 MHz [11]"},
    {12, "2467 MHz [12]"},
    {13, "2472 MHz [13]"},
    {14, "2484 MHz [14]"},
    // 5.8GHz
    {36, "5180 MHz [36]"},
    {40, "5200 MHz [40]"},
    {44, "5220 MHz [44]"},
    {48, "5240 MHz [48]"},
    {52, "5260 MHz [52]"},
    {56, "5280 MHz [56]"},
    {60, "5300 MHz [60]"},
    {64, "5320 MHz [64]"},
    {100, "5500 MHz [100]"},
    {104, "5520 MHz [104]"},
    {108, "5540 MHz [108]"},
    {112, "5560 MHz [112]"},
    {116, "5580 MHz [116]"},
    {120, "5600 MHz [120]"},
    {124, "5620 MHz [124]"},
    {128, "5640 MHz [128]"},
    {132, "5660 MHz [132]"},
    {136, "5680 MHz [136]"},
    {140, "5700 MHz [140]"},
    {144, "5720 MHz [144]"},
    {149, "5745 MHz [149]"},
    {153, "5765 MHz [153]"},
    {157, "5785 MHz [157]"},
    {161, "5805 MHz [161]"},
    {165, "5825 MHz [165]"},
    {169, "5845 MHz [169]"},
    {173, "5865 MHz [173]"},
    {177, "5885 MHz [177]"},
};

/// Channel widths.
constexpr std::array CHANNEL_WIDTHS{
    "20 MHz",
    "40 MHz",
};

enum class LogLevel {
    Info,
    Debug,
    Warn,
    Error,
};

std::string IniToString(const mINI::INIStructure &ini);

/// Acts as an interface between GUI and core.
class GuiInterface {
public:
    static GuiInterface &Instance();

    GuiInterface() = default;
    ~GuiInterface() = default;

    std::shared_ptr<WfbngLink> link_;
    std::shared_ptr<ApfpvLink> apfpv_link_;

    void init();

    static std::vector<DeviceId> GetDeviceList();
    static std::string GetAppDataDir();
#if defined(__linux__)
    static const char *GetAbsolutePathEnv(const char *name);
    static std::string GetHomeDir();
#endif
    static std::string GetCaptureDir();

    static bool ReadConfig(mINI::INIStructure &ini);
    static bool SaveConfig();

    static bool Start(const DeviceId &deviceId,
                      int channel,
                      int channelWidthMode,
                      std::string gsKeyPath,
                      const std::optional<std::string> &forward_port);
    static bool Stop();

    /// Receive APFPV video on UDP `port` and relay it to the player.
    /// `drone_address` locates the Wi-Fi interface for the link score bar.
    static bool StartApfpv(int port, const std::string &drone_address);
    static void StopApfpv();

    /// The running link the HUD reads from, or null.
    std::shared_ptr<VideoLink> GetActiveLink() const;

    static void EnableAlink(bool enable);
    static void SetAlinkTxPower(int power);

    struct AudioRtpInfo {
        int payload_type = 0;
        int port = 0;
        std::string rtpmap;
    };

    static std::string BuildSdp(const std::string &codec,
                                int payloadType,
                                int port,
                                const std::optional<AudioRtpInfo> &audio = std::nullopt);

    template <typename... Args>
    void PutLog(LogLevel level, const std::string_view message, Args... format_items) {
        std::string str = std::vformat(message, std::make_format_args(format_items...));
        EmitLog(level, str);
    }

    void NotifyRtpStream(int pt,
                         uint16_t ssrc,
                         int port,
                         const std::string &codec,
                         const std::optional<AudioRtpInfo> &audio = std::nullopt);

    void UpdateCount();

    long long GetWfbngFrameCount() const {
        return wfbngFrameCount_;
    }
    long long GetRtpPktCount() const {
        return rtpPktCount_;
    }
    long long GetWifiFrameCount() const {
        return wifiFrameCount_;
    }

    int GetPlayerVideoPort() const {
        return playerVideoPort;
    }
    std::string GetPlayerVideoCodec() const {
        return playerVideoCodec;
    }

    static int GetFreePort(int start_port);

    void set_locale(const std::string &locale) {
        locale_ = locale;
    }

    mINI::INIStructure ini_;

    std::string locale_ = "en";

    /// Number of received 802.11 frames
    long long wifiFrameCount_ = 0;
    /// Number of received wfb-ng frames
    long long wfbngFrameCount_ = 0;
    /// Number of received RTP packets
    std::atomic<long long> rtpPktCount_{0};

    int playerVideoPort = 0;
    int playerAudioPort = 0;
    std::string playerVideoCodec;

    bool dark_mode_ = false;
    bool auto_check_update_ = true;
    bool auto_record_ = false;

    bool config_file_exists = true;

    int drone_fec_level_ = 0;

    bool alink_enabled_ = false;
    int alink_tx_power_ = 0;
    uint32_t link_id_ = DEFAULT_LINK_ID;

    std::optional<std::string> forward_port_;

    bool use_vulkan_ = false;

    // Signals.
    vecgui::Signal<LogLevel, std::string> on_log;
    vecgui::Signal<std::string, bool> on_tip;
    vecgui::Signal<> on_wifi_stopped;
    vecgui::Signal<long long> on_wifi_frame_count_updated;
    vecgui::Signal<long long> on_wfb_frame_count_updated;
    vecgui::Signal<long long> on_rtp_pkt_count_updated;
    vecgui::Signal<std::string> on_rtp_stream;
    vecgui::Signal<uint64_t> on_bitrate_update;
    vecgui::Signal<uint32_t, uint32_t, float, std::string> on_decoder_ready;
    vecgui::Signal<> on_url_stream_should_stop;

    void EmitLog(LogLevel level, std::string msg) const {
        on_log.emit(level, std::move(msg));
    }

    void ShowTip(std::string msg, bool bad_news) const {
        on_tip.emit(std::move(msg), bad_news);
    }

    void EmitWifiStopped() const {
        on_wifi_stopped.emit();
    }

    void EmitWifiFrameCountUpdated(long long count) const {
        on_wifi_frame_count_updated.emit(count);
    }

    void EmitWfbFrameCountUpdated(long long count) const {
        on_wfb_frame_count_updated.emit(count);
    }

    void EmitRtpPktCountUpdated(long long count) const {
        on_rtp_pkt_count_updated.emit(count);
    }

    void EmitRtpStream(std::string sdp) const {
        on_rtp_stream.emit(std::move(sdp));
    }

    void EmitBitrateUpdate(uint64_t bitrate) const {
        on_bitrate_update.emit(bitrate);
    }

    void EmitDecoderReady(uint32_t width, uint32_t height, float videoFps, std::string decoder_name) const {
        on_decoder_ready.emit(width, height, videoFps, std::move(decoder_name));
    }

    void EmitUrlStreamShouldStop() const {
        on_url_stream_should_stop.emit();
    }

    struct PendingUpdateResult {
        UpdateCheckResult result;
        bool manual_check = false;
    };

    std::atomic<bool> update_check_in_progress_{false};
    std::mutex update_mutex_;
    std::optional<PendingUpdateResult> pending_update_result_;

    void CheckForUpdatesAsync(bool manual = false);
    std::optional<PendingUpdateResult> ConsumePendingUpdateResult();
};

void open_explorer(const std::string &dir);
void open_url(const std::string &url);
