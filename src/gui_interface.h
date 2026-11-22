#pragma once

#include <mini/ini.h>
#include <vecgui/app.h>
#include <vecgui/common/signal.h>
#include <vecgui/servers/translation_server.h>

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <future>
#include <mutex>
#include <nlohmann/json.hpp>
#include <optional>
#include <thread>

#ifdef __linux__
    #include <pwd.h>
    #include <unistd.h>
#endif

#include "gui/update_checker.h"
#include "majestic/majestic_client.h"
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

#define CONFIG_LOCALHOST "localhost"
#define CONFIG_LOCALHOST_PORT "port"
#define CONFIG_LOCALHOST_CODEC "codec"

#define CONFIG_APFPV "apfpv"
#define APFPV_PORT "port"
#define APFPV_CODEC "codec"
#define APFPV_DRONE_ADDRESS "drone_address"
#define APFPV_MAJESTIC_USER "majestic_user"
#define APFPV_MAJESTIC_PASSWORD "majestic_password"

/// APFPV codec choices. "Auto" detects the codec from the stream.
constexpr std::array APFPV_CODECS{"Auto", "H264", "H265"};

#define CONFIG_SETTINGS "settings"
#define CONFIG_SETTINGS_LANG "language"
#define CONFIG_SETTINGS_DARK_MODE "dark_mode"
#define CONFIG_SETTINGS_RENDER_BACKEND "render_backend"

#define DEFAULT_PORT 52356

constexpr auto LOGGER_MODULE = "Aviateur";

/// Bump this if the config structure changes.
constexpr auto CONFIG_VERSION_NUM = 10;

const vecgui::ColorU GREEN = vecgui::ColorU(78, 135, 82);
const vecgui::ColorU RED = vecgui::ColorU(201, 79, 79);
const vecgui::ColorU YELLOW = vecgui::ColorU(255, 201, 14);

const std::map<int, std::string> CHANNELS = {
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

inline std::string IniToString(const mINI::INIStructure &ini) {
    std::ostringstream oss;

    for (const auto &[section, entries] : ini) {
        oss << "[" << section << "]\n";

        for (const auto &[key, value] : entries) {
            oss << key << "=" << value << "\n";
        }
        oss << "\n";
    }
    return oss.str();
}

/// Acts as an interface between GUI and core.
class GuiInterface {
public:
    static GuiInterface &Instance() {
        static GuiInterface interface;
        return interface;
    }

    GuiInterface() = default;

    ~GuiInterface() = default;

    std::shared_ptr<WfbngLink> link_;
    std::shared_ptr<ApfpvLink> apfpv_link_;

    void init() {
#ifdef _WIN32
        ShowWindow(GetConsoleWindow(), SW_HIDE); // SW_RESTORE to bring back

        // Windows crash dump
        SetUnhandledExceptionFilter(UnhandledExceptionFilter);
#endif

        // Redirect standard output to a file
        // DO NOT USE WHEN DEPLOYING, AS IT WILL CRASH THE APP ON USER PCs.
        // freopen((GetAppDataDir() + std::string("last_run_log.txt")).c_str(), "w", stdout);

        // Set up loggers
        {
            vecgui::Logger::set_module_level("vecgui", vecgui::Logger::Level::Info);
            vecgui::Logger::set_module_level(LOGGER_MODULE, vecgui::Logger::Level::Info);

            auto logCallback = [](LogLevel level, std::string msg) {
                switch (level) {
                    case LogLevel::Info: {
                        vecgui::Logger::info(msg, LOGGER_MODULE);
                    } break;
                    case LogLevel::Debug: {
                        vecgui::Logger::debug(msg, LOGGER_MODULE);
                    } break;
                    case LogLevel::Warn: {
                        vecgui::Logger::warn(msg, LOGGER_MODULE);
                    } break;
                    case LogLevel::Error: {
                        vecgui::Logger::error(msg, LOGGER_MODULE);
                    } break;
                    default:;
                }
            };
            on_log.connect(logCallback);
        }

        // Load config.
        if (bool read_success = ReadConfig(ini_)) {
            set_locale(ini_[CONFIG_SETTINGS][CONFIG_SETTINGS_LANG]);
            use_vulkan_ = ini_[CONFIG_SETTINGS][CONFIG_SETTINGS_RENDER_BACKEND] == "vulkan";
            rtp_codec_ = ini_[CONFIG_LOCALHOST][CONFIG_LOCALHOST_CODEC];
            dark_mode_ = ini_[CONFIG_SETTINGS][CONFIG_SETTINGS_DARK_MODE] == "true";
            link_id_ = std::stoul(ini_[CONFIG_WIFI][WIFI_LINK_ID]);
        }
    }

    static std::vector<DeviceId> GetDeviceList() {
        return WfbngLink::get_device_list();
    }

    static std::string GetAppDataDir() {
#if defined(_MSC_VER)
        auto dir = std::string(getenv("APPDATA")) + "\\Aviateur\\";
#elif defined(__APPLE__)
        std::string home_dir = getenv("HOME");
        auto dir = std::string(home_dir + "/Library/Application Support/Aviateur/");
#elif defined(__linux__)
        // Use the first location that already holds a config, so existing configs stay where they are.
        // Otherwise create the config in the most preferred location.
        std::vector<std::string> candidates;
        // XDG Base Directory spec: $XDG_CONFIG_HOME must be an absolute path, otherwise it is ignored.
        const auto *config_home = GetAbsolutePathEnv("XDG_CONFIG_HOME");
        if (config_home) {
            candidates.push_back(std::string(config_home) + "/aviateur/");
        }
        candidates.push_back(GetHomeDir() + "/.config/aviateur/");
        // Location used before adopting the XDG spec.
        candidates.push_back(GetHomeDir() + "/.aviateur/");

        std::error_code ec;
        auto it = std::find_if(candidates.begin(), candidates.end(), [&ec](const std::string &dir) {
            return std::filesystem::is_regular_file(dir + CONFIG_FILE, ec);
        });
        auto dir = it != candidates.end() ? *it : candidates.front();
#endif
        return dir;
    }

#if defined(__linux__)
    // Returns the value of the environment variable if it holds an absolute path, otherwise nullptr.
    static const char *GetAbsolutePathEnv(const char *name) {
        const auto *value = getenv(name);
        return value && value[0] == '/' ? value : nullptr;
    }

    static std::string GetHomeDir() {
        const auto *home_dir = GetAbsolutePathEnv("HOME");
        if (home_dir) {
            return home_dir;
        }
        const auto *pw = getpwuid(getuid());
        return (pw && pw->pw_dir) ? pw->pw_dir : "";
    }
#endif

    static std::string GetCaptureDir() {
#if defined(_WIN32)
        auto dir = std::string(getenv("USERPROFILE")) + R"(\Videos\Aviateur Captures\)";
#elif defined(__APPLE__)
        std::string home_dir = getenv("HOME");
        auto dir = std::string(home_dir + "/Movies/Aviateur Captures/");
#else
        auto dir = GetHomeDir() + "/Videos/Aviateur Captures/";
#endif
        return dir;
    }

    static bool ReadConfig(mINI::INIStructure &ini) {
        ini.clear();

        auto dir = GetAppDataDir();
        mINI::INIFile file(dir + CONFIG_FILE);
        bool read_success = file.read(ini);

        if (!ini.has(CONFIG_CONFIG)) {
            read_success = false;
        } else {
            int version_num = std::stoi(ini[CONFIG_CONFIG][CONFIG_VERSION]);

            // The config version is not compatible (no matter too old or too new).
            if (version_num != CONFIG_VERSION_NUM) {
                Instance().PutLog(LogLevel::Info, "Clear incompatible config");
                ini.clear();
                read_success = false;
            }
        }

        // Default config.
        if (!read_success) {
            ini[CONFIG_CONFIG][CONFIG_VERSION] = std::to_string(CONFIG_VERSION_NUM);

            ini[CONFIG_WIFI][WIFI_DEVICE] = "";
            ini[CONFIG_WIFI][WIFI_CHANNEL] = "161";
            ini[CONFIG_WIFI][WIFI_CHANNEL_WIDTH_MODE] = "0";
            ini[CONFIG_WIFI][WIFI_GS_KEY] = "";
            ini[CONFIG_WIFI][WIFI_LINK_ID] = std::to_string(DEFAULT_LINK_ID);
            ini[CONFIG_WIFI][WIFI_ALINK_ENABLED] = "false";
            ini[CONFIG_WIFI][WIFI_ALINK_TX_POWER] = "20";
            ini[CONFIG_WIFI][WIFI_FORWARD_PORT] = "5600";

            ini[CONFIG_LOCALHOST][CONFIG_LOCALHOST_PORT] = "5600";
            ini[CONFIG_LOCALHOST][CONFIG_LOCALHOST_CODEC] = "H264";

            ini[CONFIG_APFPV][APFPV_PORT] = std::to_string(APFPV_DEFAULT_PORT);
            ini[CONFIG_APFPV][APFPV_CODEC] = "Auto";
            ini[CONFIG_APFPV][APFPV_DRONE_ADDRESS] = "192.168.0.1";
            ini[CONFIG_APFPV][APFPV_MAJESTIC_USER] = "root";
            ini[CONFIG_APFPV][APFPV_MAJESTIC_PASSWORD] = "12345";

            ini[CONFIG_SETTINGS][CONFIG_SETTINGS_LANG] = "en";
#ifdef __APPLE__
            ini[CONFIG_SETTINGS][CONFIG_SETTINGS_RENDER_BACKEND] = "metal";
#else
            ini[CONFIG_SETTINGS][CONFIG_SETTINGS_RENDER_BACKEND] = "opengl";
#endif
            ini[CONFIG_SETTINGS][CONFIG_SETTINGS_DARK_MODE] = "true";
        }

        if (read_success) {
            Instance().PutLog(LogLevel::Info, "Read config:\n{}", IniToString(Instance().ini_));
        }

        return read_success;
    }

    static bool SaveConfig() {
        // For clearing obsolete entries.
        // Instance().ini_.clear();

        Instance().ini_[CONFIG_WIFI][WIFI_ALINK_ENABLED] = Instance().alink_enabled_ ? "true" : "false";
        Instance().ini_[CONFIG_WIFI][WIFI_ALINK_TX_POWER] = std::to_string(Instance().alink_tx_power_);
        Instance().ini_[CONFIG_WIFI][WIFI_LINK_ID] = std::to_string(Instance().link_id_);

        Instance().ini_[CONFIG_SETTINGS][CONFIG_SETTINGS_LANG] = Instance().locale_;
#ifdef __APPLE__
        Instance().ini_[CONFIG_SETTINGS][CONFIG_SETTINGS_RENDER_BACKEND] = "metal";
#else
        Instance().ini_[CONFIG_SETTINGS][CONFIG_SETTINGS_RENDER_BACKEND] = Instance().use_vulkan_ ? "vulkan" : "opengl";
#endif
        Instance().ini_[CONFIG_SETTINGS][CONFIG_SETTINGS_DARK_MODE] = Instance().dark_mode_ ? "true" : "false";

        Instance().ini_[CONFIG_LOCALHOST][CONFIG_LOCALHOST_CODEC] = Instance().rtp_codec_;

        auto dir = GetAppDataDir();

        try {
            if (!std::filesystem::exists(dir)) {
                std::filesystem::create_directories(dir);
            }
        } catch (const std::exception &e) {
            std::cerr << e.what() << std::endl;
        }

        mINI::INIFile file(dir + std::string(CONFIG_FILE));
        bool write_success = file.write(Instance().ini_, true);

        if (write_success) {
            Instance().PutLog(LogLevel::Info, "Save config:\n{}", IniToString(Instance().ini_));
        }

        return write_success;
    }

    static bool Start(const DeviceId &deviceId,
                      int channel,
                      int channelWidthMode,
                      std::string gsKeyPath,
                      const std::optional<std::string> &forward_port) {
        Instance().forward_port_ = forward_port;

        // Set port.
        if (forward_port.has_value()) {
            Instance().ini_[CONFIG_WIFI][WIFI_FORWARD_PORT] = forward_port.value();
            Instance().playerPort = std::stoi(forward_port.value());
        } else {
            Instance().ini_[CONFIG_WIFI][WIFI_FORWARD_PORT] = "";
            Instance().playerPort = GetFreePort(DEFAULT_PORT);
        }

        Instance().PutLog(LogLevel::Info, "Using port: {}", Instance().playerPort);

        // If no custom key provided by the user, use the default key.
        if (gsKeyPath.empty()) {
            gsKeyPath = vecgui::get_asset_dir("gs.key");
            Instance().PutLog(LogLevel::Info, "Using GS key: {}", gsKeyPath);
        }

        auto link = std::make_shared<WfbngLink>();
        link->set_link_id(Instance().link_id_);
        link->enable_alink(Instance().alink_enabled_);
        link->set_alink_tx_power(Instance().alink_tx_power_);

        const bool started = link->start(deviceId, channel, channelWidthMode, gsKeyPath);

        if (started) {
            Instance().link_ = link;
        }

        return started;
    }

    static bool Stop() {
        if (Instance().link_) {
            Instance().link_->stop();
        }
        Instance().link_.reset();
        return true;
    }

    /// Receive APFPV video on UDP `port` and relay it to the player. `codec` "Auto" detects it from the stream.
    /// `drone_address` locates the Wi-Fi interface for the link score bar.
    static bool StartApfpv(int port, const std::string &codec, const std::string &drone_address) {
        Instance().forward_port_.reset();
        Instance().playerPort = GetFreePort(DEFAULT_PORT);
        Instance().rtpPktCount_ = 0;

        Instance().PutLog(LogLevel::Info, "Using port: {}", Instance().playerPort);

        ApfpvLink::Callbacks callbacks;
        callbacks.on_stream = [](const std::string &stream_codec, int payload_type) {
            Instance().NotifyRtpStream(payload_type, 0, Instance().playerPort, stream_codec);
        };
        callbacks.on_packet = [] { Instance().rtpPktCount_++; };
        callbacks.on_log = [](bool is_error, const std::string &message) {
            Instance().PutLog(is_error ? LogLevel::Error : LogLevel::Info, "{}", message);
        };

        std::optional<std::string> codec_override;
        if (codec != "Auto") {
            codec_override = codec;
        }

        auto link = std::make_shared<ApfpvLink>(std::move(callbacks));
        if (!link->start(port, Instance().playerPort, codec_override, drone_address)) {
            return false;
        }
        Instance().apfpv_link_ = link;
        return true;
    }

    static void StopApfpv() {
        if (Instance().apfpv_link_) {
            Instance().apfpv_link_->stop();
        }
        Instance().apfpv_link_.reset();
        Instance().EmitUrlStreamShouldStop();
    }

    /// The running link the HUD reads from, or null.
    std::shared_ptr<VideoLink> GetActiveLink() const {
        if (link_) {
            return link_;
        }
        return apfpv_link_;
    }

    static void EnableAlink(bool enable) {
        Instance().PutLog(LogLevel::Info, "Enable alink: {}", enable);

        Instance().alink_enabled_ = enable;

        if (Instance().link_) {
            Instance().link_->enable_alink(enable);
        }
    }

    static void SetAlinkTxPower(int power) {
        Instance().alink_tx_power_ = power;

        if (Instance().link_) {
            Instance().link_->set_alink_tx_power(power);
        }
    }

    /// Creates the Majestic client used by later reads and writes. Replaces any previous client.
    static void MajesticConnect(const std::string &host, const std::string &user, const std::string &password) {
        MajesticClient::Options options;
        options.host = host;
        options.user = user;
        options.password = password;
        Instance().majestic_client_ = std::make_shared<MajesticClient>(options);
    }

    /// Reads the drone config on a worker thread. Result arrives via on_majestic_config.
    static void MajesticReadConfig() {
        auto client = Instance().majestic_client_;
        if (!client) {
            return;
        }
        std::thread([client] {
            auto result = client->read_config();
            if (!result.ok) {
                Instance().PutLog(LogLevel::Error, result.error);
            }
            Instance().EmitMajesticConfig(result.ok, result.error, result.config);
        }).detach();
    }

    /// Writes changed keys on a worker thread. Result arrives via on_majestic_write.
    static void MajesticWriteConfig(const nlohmann::json &changes) {
        auto client = Instance().majestic_client_;
        if (!client) {
            return;
        }
        std::thread([client, changes] {
            bool was_legacy = client->is_legacy();
            auto result = client->write_config(changes);
            if (!was_legacy && client->is_legacy()) {
                Instance().PutLog(LogLevel::Warn, "Majestic has no config API, using legacy mj-settings.cgi");
            }
            if (!result.ok) {
                Instance().PutLog(LogLevel::Error, result.error);
            }
            Instance().EmitMajesticWrite(result.ok, result.error, result.mismatched_keys);
        }).detach();
    }

    static std::string BuildSdp(const std::string &codec, int payloadType, int port) {
        std::stringstream sdp;
        sdp << "v=0\n";
        sdp << "o=- 0 0 IN IP4 127.0.0.1\n";
        sdp << "s=No Name\n";
        sdp << "c=IN IP4 127.0.0.1\n";
        sdp << "t=0 0\n";
        sdp << "m=video " << port << " RTP/AVP " << payloadType << "\n";
        sdp << "a=rtpmap:" << payloadType << " " << codec << "/90000\n";

        Instance().PutLog(LogLevel::Info,
                          "Generated SDP: Codec: " + codec + ", Payload type: " + std::to_string(payloadType) +
                              ", Port: " + std::to_string(port));
        return sdp.str();
    }

    template <typename... Args>
    void PutLog(LogLevel level, const std::string_view message, Args... format_items) {
        std::string str = std::vformat(message, std::make_format_args(format_items...));
        EmitLog(level, str);
    }

    void NotifyRtpStream(int pt, uint16_t ssrc, int port, const std::string &codec) {
        if (Instance().forward_port_.has_value()) {
            return;
        }

        std::string sdpContent = BuildSdp(codec, pt, port);

        EmitRtpStream(sdpContent);
    }

    void UpdateCount() {
        EmitWifiFrameCountUpdated(wifiFrameCount_);
        EmitWfbFrameCountUpdated(wfbngFrameCount_);
        EmitRtpPktCountUpdated(rtpPktCount_);
    }

    long long GetWfbngFrameCount() const {
        return wfbngFrameCount_;
    }
    long long GetRtpPktCount() const {
        return rtpPktCount_;
    }
    long long GetWifiFrameCount() const {
        return wifiFrameCount_;
    }

    int GetPlayerPort() const {
        return playerPort;
    }
    std::string GetPlayerCodec() const {
        return playerCodec;
    }

    static int GetFreePort(int start_port) {
#ifdef _WIN32
        // Declare some variables
        WSADATA wsaData;

        int free_port = 0;

        int iResult = 0; // used to return function results

        // the listening socket to be created
        SOCKET soc = INVALID_SOCKET;

        //----------------------
        // Initialize Winsock
        iResult = WSAStartup(MAKEWORD(2, 2), &wsaData);
        if (iResult != NO_ERROR) {
            wprintf(L"Error at WSAStartup()\n");
            return 0;
        }

        // Create a SOCKET for listening for incoming connection requests
        soc = socket(AF_INET, SOCK_DGRAM, 0);
        if (soc == INVALID_SOCKET) {
            wprintf(L"socket function failed with error: %u\n", WSAGetLastError());
            WSACleanup();
            return 0;
        }

        for (int port = start_port; port < start_port + 200; ++port) {
            // The sockaddr_in structure specifies the address family,
            // IP address, and port for the socket that is being bound.
            sockaddr_in sin;
            sin.sin_family = AF_INET;
            sin.sin_addr.s_addr = inet_addr("0.0.0.0");
            sin.sin_port = htons(port);

            // Bind the socket.
            iResult = bind(soc, (sockaddr *)&sin, sizeof(sin));
            if (iResult == SOCKET_ERROR) {
                Instance().PutLog(LogLevel::Info, "bind failed with error {}", WSAGetLastError());
            } else {
                free_port = port;
                break;
            }
        }

        closesocket(soc);
        WSACleanup();

        return free_port;
#else
        return start_port;
#endif
    }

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
    long long rtpPktCount_ = 0;

    int playerPort = 0;
    std::string playerCodec;

    // Local RTP listener
    std::string rtp_codec_;

    bool dark_mode_ = false;

    bool config_file_exists = true;

    // float link_quality_ = 0; // Percentage
    // float packet_loss_ = 0;  // Percentage
    int drone_fec_level_ = 0;

    bool alink_enabled_ = false;
    int alink_tx_power_ = 0;
    uint32_t link_id_ = DEFAULT_LINK_ID;

    std::optional<std::string> forward_port_;

    bool use_vulkan_ = false;

    std::shared_ptr<MajesticClient> majestic_client_;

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

    vecgui::Signal<bool, std::string, nlohmann::json> on_majestic_config;
    vecgui::Signal<bool, std::string, std::vector<std::string>> on_majestic_write;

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

    void EmitMajesticConfig(bool ok, std::string error, nlohmann::json config) const {
        on_majestic_config.emit(ok, std::move(error), std::move(config));
    }

    void EmitMajesticWrite(bool ok, std::string error, std::vector<std::string> mismatched_keys) const {
        on_majestic_write.emit(ok, std::move(error), std::move(mismatched_keys));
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

    void CheckForUpdatesAsync(bool manual = false) {
        if (update_check_in_progress_.exchange(true)) {
            return;
        }
        std::thread([this, manual] {
            UpdateCheckResult res = check_for_updates_sync();
            {
                std::lock_guard lock(update_mutex_);
                pending_update_result_ = PendingUpdateResult{std::move(res), manual};
            }
            update_check_in_progress_.store(false);
        }).detach();
    }

    std::optional<PendingUpdateResult> ConsumePendingUpdateResult() {
        std::lock_guard lock(update_mutex_);
        auto res = std::move(pending_update_result_);
        pending_update_result_.reset();
        return res;
    }
};

static void open_explorer(const std::string &dir) {
    // Check if the directory exists
    if (!std::filesystem::exists(dir)) {
        // If it doesn't exist, create it
        if (std::filesystem::create_directory(dir)) {
            GuiInterface::Instance().PutLog(LogLevel::Info, "Directory '{}' created successfully.", dir);
        } else {
            GuiInterface::Instance().PutLog(LogLevel::Error, "Failed to create directory '{}'!", dir);
        }
    }

#ifdef _WIN32
    ShellExecuteA(NULL, "open", dir.c_str(), NULL, NULL, SW_SHOWDEFAULT);
#elif defined(__APPLE__)
    std::string cmd = "open \"" + dir + "\"";
    system(cmd.c_str());
#else
    const std::string cmd = "xdg-open \"" + dir + "\"";
    std::system(cmd.c_str());
#endif
}

static void open_url(const std::string &url) {
#ifdef _WIN32
    ShellExecuteA(NULL, "open", url.c_str(), NULL, NULL, SW_SHOWDEFAULT);
#elif defined(__APPLE__)
    std::string cmd = "open \"" + url + "\"";
    system(cmd.c_str());
#else
    const std::string cmd = "xdg-open \"" + url + "\"";
    std::system(cmd.c_str());
#endif
}
