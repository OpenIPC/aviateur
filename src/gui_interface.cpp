#include "gui_interface.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <sstream>
#include <thread>

#ifdef __linux__
    #include <pwd.h>
    #include <unistd.h>
#endif

std::string IniToString(const mINI::INIStructure &ini) {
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

GuiInterface &GuiInterface::Instance() {
    static GuiInterface interface;
    return interface;
}

void GuiInterface::init() {
#ifdef _WIN32
    ShowWindow(GetConsoleWindow(), SW_HIDE); // SW_RESTORE to bring back

    // Windows crash dump
    SetUnhandledExceptionFilter(UnhandledExceptionFilter);
#endif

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
    if (ReadConfig(ini_)) {
        set_locale(ini_[CONFIG_SETTINGS][CONFIG_SETTINGS_LANG]);
        use_vulkan_ = ini_[CONFIG_SETTINGS][CONFIG_SETTINGS_RENDER_BACKEND] == "vulkan";
        dark_mode_ = ini_[CONFIG_SETTINGS][CONFIG_SETTINGS_DARK_MODE] == "true";
        auto_check_update_ = ini_[CONFIG_SETTINGS][CONFIG_SETTINGS_AUTO_CHECK_UPDATE] != "false";
        auto_record_ = ini_[CONFIG_SETTINGS][CONFIG_SETTINGS_AUTO_RECORD] == "true";
        link_id_ = std::stoul(ini_[CONFIG_WIFI][WIFI_LINK_ID]);
    }
}

std::vector<DeviceId> GuiInterface::GetDeviceList() {
    return WfbngLink::get_device_list();
}

std::string GuiInterface::GetAppDataDir() {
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
const char *GuiInterface::GetAbsolutePathEnv(const char *name) {
    const auto *value = getenv(name);
    return value && value[0] == '/' ? value : nullptr;
}

std::string GuiInterface::GetHomeDir() {
    const auto *home_dir = GetAbsolutePathEnv("HOME");
    if (home_dir) {
        return home_dir;
    }
    const auto *pw = getpwuid(getuid());
    return (pw && pw->pw_dir) ? pw->pw_dir : "";
}
#endif

std::string GuiInterface::GetCaptureDir() {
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

bool GuiInterface::ReadConfig(mINI::INIStructure &ini) {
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

        ini[CONFIG_APFPV][APFPV_PORT] = std::to_string(APFPV_DEFAULT_PORT);
        ini[CONFIG_APFPV][APFPV_DRONE_ADDRESS] = "192.168.0.1";

        ini[CONFIG_SETTINGS][CONFIG_SETTINGS_LANG] = "en";
#ifdef __APPLE__
        ini[CONFIG_SETTINGS][CONFIG_SETTINGS_RENDER_BACKEND] = "metal";
#else
        ini[CONFIG_SETTINGS][CONFIG_SETTINGS_RENDER_BACKEND] = "opengl";
#endif
        ini[CONFIG_SETTINGS][CONFIG_SETTINGS_DARK_MODE] = "true";
        ini[CONFIG_SETTINGS][CONFIG_SETTINGS_AUTO_CHECK_UPDATE] = "true";
        ini[CONFIG_SETTINGS][CONFIG_SETTINGS_AUTO_RECORD] = "false";
    }

    if (read_success) {
        Instance().PutLog(LogLevel::Info, "Read config:\n{}", IniToString(Instance().ini_));
    }

    return read_success;
}

bool GuiInterface::SaveConfig() {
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
    Instance().ini_[CONFIG_SETTINGS][CONFIG_SETTINGS_AUTO_CHECK_UPDATE] =
        Instance().auto_check_update_ ? "true" : "false";
    Instance().ini_[CONFIG_SETTINGS][CONFIG_SETTINGS_AUTO_RECORD] = Instance().auto_record_ ? "true" : "false";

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

bool GuiInterface::Start(const DeviceId &deviceId,
                         int channel,
                         int channelWidthMode,
                         std::string gsKeyPath,
                         const std::optional<std::string> &forward_port) {
    Instance().forward_port_ = forward_port;

    // Set port.
    if (forward_port.has_value()) {
        Instance().ini_[CONFIG_WIFI][WIFI_FORWARD_PORT] = forward_port.value();
        Instance().playerVideoPort = std::stoi(forward_port.value());
        Instance().playerAudioPort = Instance().playerVideoPort;
    } else {
        Instance().ini_[CONFIG_WIFI][WIFI_FORWARD_PORT] = "";
        Instance().playerVideoPort = GetFreePort(DEFAULT_PORT);
        Instance().playerAudioPort = GetFreePort(Instance().playerVideoPort + 2);
    }

    Instance().PutLog(LogLevel::Info,
                      "Using ports: video={}, audio={}",
                      Instance().playerVideoPort,
                      Instance().playerAudioPort);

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

bool GuiInterface::Stop() {
    if (Instance().link_) {
        Instance().link_->stop();
    }
    Instance().link_.reset();
    return true;
}

bool GuiInterface::StartApfpv(int port, const std::string &drone_address) {
    Instance().forward_port_.reset();
    Instance().playerVideoPort = GetFreePort(DEFAULT_PORT);
    Instance().playerAudioPort = GetFreePort(Instance().playerVideoPort + 2);
    Instance().rtpPktCount_ = 0;

    Instance().PutLog(LogLevel::Info,
                      "Using ports: video={}, audio={}",
                      Instance().playerVideoPort,
                      Instance().playerAudioPort);

    ApfpvLink::Callbacks callbacks;
    callbacks.on_stream =
        [](const std::string &stream_codec, int payload_type, int audio_pt, const std::string &audio_rtpmap) {
            std::optional<AudioRtpInfo> audio;
            if (audio_pt >= 0 && !audio_rtpmap.empty()) {
                audio = AudioRtpInfo{audio_pt, Instance().playerAudioPort, audio_rtpmap};
            }
            Instance().NotifyRtpStream(payload_type, 0, Instance().playerVideoPort, stream_codec, audio);
        };
    callbacks.on_packet = [] { Instance().rtpPktCount_++; };
    callbacks.on_log = [](bool is_error, const std::string &message) {
        Instance().PutLog(is_error ? LogLevel::Error : LogLevel::Info, "{}", message);
    };

    auto link = std::make_shared<ApfpvLink>(std::move(callbacks));
    if (!link->start(port, Instance().playerVideoPort, Instance().playerAudioPort, drone_address)) {
        return false;
    }
    Instance().apfpv_link_ = link;
    return true;
}

void GuiInterface::StopApfpv() {
    if (Instance().apfpv_link_) {
        Instance().apfpv_link_->stop();
    }
    Instance().apfpv_link_.reset();
    Instance().EmitUrlStreamShouldStop();
}

std::shared_ptr<VideoLink> GuiInterface::GetActiveLink() const {
    if (link_) {
        return link_;
    }
    return apfpv_link_;
}

void GuiInterface::EnableAlink(bool enable) {
    Instance().PutLog(LogLevel::Info, "Enable alink: {}", enable);

    Instance().alink_enabled_ = enable;

    if (Instance().link_) {
        Instance().link_->enable_alink(enable);
    }
}

void GuiInterface::SetAlinkTxPower(int power) {
    Instance().alink_tx_power_ = power;

    if (Instance().link_) {
        Instance().link_->set_alink_tx_power(power);
    }
}

std::string GuiInterface::BuildSdp(const std::string &codec,
                                   int payloadType,
                                   int port,
                                   const std::optional<AudioRtpInfo> &audio) {
    std::stringstream sdp;
    sdp << "v=0\n";
    sdp << "o=- 0 0 IN IP4 127.0.0.1\n";
    sdp << "s=No Name\n";
    sdp << "c=IN IP4 127.0.0.1\n";
    sdp << "t=0 0\n";
    sdp << "m=video " << port << " RTP/AVP " << payloadType << "\n";
    sdp << "a=rtpmap:" << payloadType << " " << codec << "/90000\n";
    if (audio) {
        sdp << "m=audio " << audio->port << " RTP/AVP " << audio->payload_type << "\n";
        sdp << "a=rtpmap:" << audio->payload_type << " " << audio->rtpmap << "\n";
    }

    Instance().PutLog(LogLevel::Info,
                      "Generated SDP: Codec: " + codec + ", Payload type: " + std::to_string(payloadType) +
                          ", Port: " + std::to_string(port) +
                          (audio ? (", Audio: " + audio->rtpmap + ", Audio PT: " + std::to_string(audio->payload_type) +
                                    ", Audio Port: " + std::to_string(audio->port))
                                 : ""));
    return sdp.str();
}

void GuiInterface::NotifyRtpStream(int pt,
                                   uint16_t ssrc,
                                   int port,
                                   const std::string &codec,
                                   const std::optional<AudioRtpInfo> &audio) {
    if (Instance().forward_port_.has_value()) {
        return;
    }

    std::string sdpContent = BuildSdp(codec, pt, port, audio);

    EmitRtpStream(sdpContent);
}

void GuiInterface::UpdateCount() {
    EmitWifiFrameCountUpdated(wifiFrameCount_);
    EmitWfbFrameCountUpdated(wfbngFrameCount_);
    EmitRtpPktCountUpdated(rtpPktCount_);
}

int GuiInterface::GetFreePort(int start_port) {
#ifdef _WIN32
    WSADATA wsaData;
    int free_port = 0;
    int iResult = 0;
    SOCKET soc = INVALID_SOCKET;

    iResult = WSAStartup(MAKEWORD(2, 2), &wsaData);
    if (iResult != NO_ERROR) {
        wprintf(L"Error at WSAStartup()\n");
        return 0;
    }

    soc = socket(AF_INET, SOCK_DGRAM, 0);
    if (soc == INVALID_SOCKET) {
        wprintf(L"socket function failed with error: %u\n", WSAGetLastError());
        WSACleanup();
        return 0;
    }

    for (int port = start_port; port < start_port + 200; ++port) {
        sockaddr_in sin;
        sin.sin_family = AF_INET;
        sin.sin_addr.s_addr = inet_addr("0.0.0.0");
        sin.sin_port = htons(port);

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

void GuiInterface::CheckForUpdatesAsync(bool manual) {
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

std::optional<GuiInterface::PendingUpdateResult> GuiInterface::ConsumePendingUpdateResult() {
    std::lock_guard lock(update_mutex_);
    auto res = std::move(pending_update_result_);
    pending_update_result_.reset();
    return res;
}

void open_explorer(const std::string &dir) {
    if (!std::filesystem::exists(dir)) {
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
    std::system(cmd.c_str());
#else
    const std::string cmd = "xdg-open \"" + dir + "\"";
    const int rc = std::system(cmd.c_str());
    (void)rc;
#endif
}

void open_url(const std::string &url) {
#ifdef _WIN32
    ShellExecuteA(NULL, "open", url.c_str(), NULL, NULL, SW_SHOWDEFAULT);
#elif defined(__APPLE__)
    std::string cmd = "open \"" + url + "\"";
    std::system(cmd.c_str());
#else
    const std::string cmd = "xdg-open \"" + url + "\"";
    const int rc = std::system(cmd.c_str());
    (void)rc;
#endif
}
