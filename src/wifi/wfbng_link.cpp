#include "wfbng_link.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <fstream>
#include <iomanip>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <sstream>

#include "../gui_interface.h"
#include "RxPacket.h"
#include "UsbOpen.h"
#include "WiFiDriver.h"
#include "cross/endian.h"
#include "logger.h"
#include "net_compat.h"
#include "rtp.h"
#include "rtp_stream_stats.h"
#include "rx_frame.h"
#include "signal_quality.h"

// clang-format off
#undef min
#undef max
#include "wfb-ng/rx.hpp"
// clang-format on

#include "tx_frame.h"

#ifdef __linux__
    #include <linux/ip.h>
    #include <linux/udp.h>
#else
    #include "cross/ip.h"
    #include "cross/udp.h"
#endif

#define GET_H264_NAL_UNIT_TYPE(buffer_ptr) (buffer_ptr[0] & 0x1F)

using u8 = uint8_t;

constexpr u8 WFB_TX_PORT = 160;
constexpr u8 WFB_RX_PORT = 32;
constexpr uint16_t kWebUiProxyPort = 8080;

namespace {
uint16_t ipv4_checksum(const void *buf, size_t hdr_len) {
    unsigned long sum = 0;
    const auto *words = static_cast<const uint16_t *>(buf);
    while (hdr_len > 1) {
        sum += *words++;
        if (sum & 0x80000000) {
            sum = (sum & 0xFFFF) + (sum >> 16);
        }
        hdr_len -= 2;
    }
    while (sum >> 16) {
        sum = (sum & 0xFFFF) + (sum >> 16);
    }
    return static_cast<uint16_t>(~sum);
}

// Wrap a raw alink message into [2-byte BE length][IPv4][UDP] so TxFrame can stay
// in raw passthrough mode and be shared cleanly with WebUiBridge on UDP port 8001.
std::vector<uint8_t> build_alink_ip_udp_packet(const uint8_t *payload, size_t payload_len) {
    constexpr size_t iphdr_len = sizeof(struct iphdr);
    constexpr size_t udphdr_len = sizeof(struct udphdr);
    const size_t total_len = 2 + iphdr_len + udphdr_len + payload_len;

    std::vector<uint8_t> packet(total_len, 0);
    const uint16_t net_packet_size = htons(static_cast<uint16_t>(total_len - 2));
    std::memcpy(packet.data(), &net_packet_size, 2);

    static uint16_t packet_id = 0;
    auto *ip = reinterpret_cast<struct iphdr *>(packet.data() + 2);
    ip->saddr = inet_addr("10.5.0.1");
    ip->daddr = inet_addr("10.5.0.10");
    ip->ihl = 5;
    ip->version = 4;
    ip->tos = 0;
    ip->tot_len = htons(static_cast<uint16_t>(total_len - 2));
    ip->id = htons(packet_id++);
    ip->frag_off = 0;
    ip->ttl = 64;
    ip->protocol = IPPROTO_UDP;
    ip->check = 0;
    ip->check = ipv4_checksum(ip, iphdr_len);

    auto *udp = reinterpret_cast<struct udphdr *>(ip + 1);
    udp->source = htons(54321);
    udp->dest = htons(9999);
    udp->len = htons(static_cast<uint16_t>(udphdr_len + payload_len));
    udp->check = 0;

    std::memcpy(udp + 1, payload, payload_len);
    return packet;
}
} // namespace

inline bool isH264(const uint8_t *data) {
    auto h264NalType = GET_H264_NAL_UNIT_TYPE(data);
    return h264NalType == 24 || h264NalType == 28;
}

class AggregatorX : public AggregatorUDPv4 {
public:
    AggregatorX(const std::string &client_addr,
                int video_port,
                const std::string &keypair,
                uint64_t epoch,
                uint32_t channel_id,
                int snd_buf_size,
                int audio_port = 0)
        : AggregatorUDPv4(client_addr, video_port, keypair, epoch, channel_id, snd_buf_size),
          audio_port_(audio_port) {
        if (audio_port_ > 0) {
            audio_sockfd_ = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
            if (audio_sockfd_ != WFB_INVALID_SOCKET) {
                audio_addr_.sin_family = AF_INET;
                inet_pton(AF_INET, client_addr.c_str(), &audio_addr_.sin_addr);
                audio_addr_.sin_port = htons(static_cast<uint16_t>(audio_port_));
            }
        }
    }

    ~AggregatorX() override {
        if (audio_sockfd_ != WFB_INVALID_SOCKET) {
            wfb_close(audio_sockfd_);
            audio_sockfd_ = WFB_INVALID_SOCKET;
        }
    }

protected:
    void send_to_socket(const uint8_t *payload, uint16_t packet_size) override {
        GuiInterface::Instance().rtpPktCount_++;
        GuiInterface::Instance().UpdateCount();

        if (packet_size < 12) {
            return;
        }

        auto *header = (RtpHeader *)payload;

        if (const auto audio_rtpmap = detect_rtp_audio_rtpmap(header->pt)) {
            if (audio_sockfd_ != WFB_INVALID_SOCKET && audio_port_ > 0) {
                wfb_sendto(audio_sockfd_,
                           payload,
                           packet_size,
                           0,
                           reinterpret_cast<sockaddr *>(&audio_addr_),
                           sizeof(audio_addr_));
            }

            if (!audio_info_ || audio_info_->payload_type != header->pt || audio_info_->rtpmap != *audio_rtpmap) {
                audio_info_ = GuiInterface::AudioRtpInfo{header->pt, audio_port_, *audio_rtpmap};
                if (prev_seq_num.has_value()) {
                    GuiInterface::Instance().NotifyRtpStream(current_pt_,
                                                             current_ssrc_,
                                                             GuiInterface::Instance().playerVideoPort,
                                                             GuiInterface::Instance().playerVideoCodec,
                                                             audio_info_);
                }
            }
            return;
        }

        const uint16_t seq_num = be16toh(header->seq);
        const uint32_t ssrc = be32toh(header->ssrc);
        const auto now = std::chrono::steady_clock::now();

        // GuiInterface::Instance().PutLog(LogLevel::Debug, "RTP sequence number: {}", seq_num);
        // GuiInterface::Instance().PutLog(LogLevel::Debug, "RTP timestamp: {}", be32toh(header->stamp));

        const bool is_first_pkt = !prev_seq_num.has_value();
        const bool is_stream_reset =
            is_first_pkt || (current_ssrc_ != ssrc) || (current_pt_ != header->pt) ||
            (std::chrono::duration_cast<std::chrono::milliseconds>(now - last_pkt_time_).count() > 1500);

        if (is_stream_reset) {
            const std::string detected_codec = isH264(header->getPayloadData()) ? "H264" : "H265";
            if (is_first_pkt || detected_codec != GuiInterface::Instance().playerVideoCodec ||
                current_pt_ != header->pt) {
                GuiInterface::Instance().playerVideoCodec = detected_codec;
                GuiInterface::Instance().NotifyRtpStream(header->pt,
                                                         ssrc,
                                                         GuiInterface::Instance().playerVideoPort,
                                                         GuiInterface::Instance().playerVideoCodec,
                                                         audio_info_);
            }
            current_ssrc_ = ssrc;
            current_pt_ = header->pt;
        }
        last_pkt_time_ = now;

        if (prev_seq_num.has_value() && seq_num - prev_seq_num.value() > 1) {
            GuiInterface::Instance().PutLog(LogLevel::Info, "RTP packets lost: {}", seq_num - prev_seq_num.value() - 1);
        }
        prev_seq_num = seq_num;

        // Send payload via socket.
        AggregatorUDPv4::send_to_socket(payload, packet_size);
    }

private:
    AggregatorX(const AggregatorX &);
    AggregatorX &operator=(const AggregatorX &);

    std::optional<uint16_t> prev_seq_num;
    uint32_t current_ssrc_ = 0;
    uint8_t current_pt_ = 0;
    std::chrono::steady_clock::time_point last_pkt_time_{};
    int audio_port_ = 0;
    wfb_socket_t audio_sockfd_ = WFB_INVALID_SOCKET;
    sockaddr_in audio_addr_{};
    std::optional<GuiInterface::AudioRtpInfo> audio_info_;
};

namespace {

/// Adapters devourer can actually drive. They sort to the top of the device list and
/// get a meaningful label even when the OS will not hand us a product string.
const std::map<uint32_t, const char *> kKnownAdapters = {
    {0x0bda8812, "RTL8812AU"},
    {0x0bda881a, "RTL8812AU-VS"},
    {0x0bda8813, "RTL8814AU"},
    {0x0bdaa81a, "RTL8812EU"},
    {0x0bdac812, "RTL8812CU"},
    {0x0bda8821, "RTL8821AU"},
    {0x0b0517d2, "RTL8812AU (ASUS USB-AC56)"},
    {0x23570120, "RTL8821AU (TP-Link Archer T2U Plus)"},
    {0x35bc0108, "RTL8852BU (TP-Link Archer TX20U Nano)"},
};

/// Product strings are vendor-controlled and occasionally absurd. The button label is
/// sized by its text, so cap the human-readable part; the vid:pid[bus:port] suffix is
/// always kept because it is what disambiguates two identical adapters.
constexpr size_t kMaxProductNameChars = 32;

std::string elide(const std::string &text, size_t max_chars) {
    if (text.size() <= max_chars) {
        return text;
    }
    return text.substr(0, max_chars > 3 ? max_chars - 3 : 0) + "...";
}

uint32_t make_device_key(uint16_t vendor_id, uint16_t product_id) {
    return (static_cast<uint32_t>(vendor_id) << 16) | product_id;
}

std::string read_first_line(const std::string &path) {
    std::ifstream f(path);
    std::string line;
    if (f && std::getline(f, line)) {
        while (!line.empty() && (line.back() == '\n' || line.back() == '\r' || line.back() == ' ')) {
            line.pop_back();
        }
        return line;
    }
    return {};
}

/// Best-effort product string for a device.
///
/// On Linux sysfs is preferred: it needs no permissions, so we can name every device
/// rather than only the ones we are allowed to open. Elsewhere (and as a fallback) we
/// ask the device itself, which requires opening it and therefore usually only works
/// for the adapter our udev rule covers.
std::string query_product_name(libusb_device *dev, const libusb_device_descriptor &desc) {
#ifdef __linux__
    std::array<uint8_t, 8> ports{};
    const int depth = libusb_get_port_numbers(dev, ports.data(), static_cast<int>(ports.size()));
    if (depth > 0) {
        std::string sysfs_name = std::to_string(static_cast<int>(libusb_get_bus_number(dev))) + "-";
        for (int i = 0; i < depth; ++i) {
            sysfs_name += std::to_string(static_cast<int>(ports[i]));
            if (i + 1 < depth) {
                sysfs_name += ".";
            }
        }
        const std::string base = "/sys/bus/usb/devices/" + sysfs_name + "/";
        std::string product = read_first_line(base + "product");
        if (!product.empty()) {
            const std::string manufacturer = read_first_line(base + "manufacturer");
            // Some devices repeat the vendor inside the product string; do not say it twice.
            if (!manufacturer.empty() && product.find(manufacturer) == std::string::npos) {
                product = manufacturer + " " + product;
            }
            return product;
        }
    }
#endif

    if (desc.iProduct == 0) {
        return {};
    }

    libusb_device_handle *handle = nullptr;
    if (libusb_open(dev, &handle) != LIBUSB_SUCCESS || handle == nullptr) {
        // Almost always a permissions issue; the caller falls back to the known table.
        return {};
    }

    unsigned char buf[256] = {};
    const int len = libusb_get_string_descriptor_ascii(handle, desc.iProduct, buf, sizeof(buf) - 1);
    libusb_close(handle);

    if (len > 0) {
        return std::string(reinterpret_cast<char *>(buf), len);
    }
    return {};
}

} // namespace

std::vector<DeviceId> WfbngLink::get_device_list() {
    std::vector<DeviceId> list;

    // Initialize libusb
    libusb_context *find_ctx;
    libusb_init(&find_ctx);

    // Get a list of USB devices
    libusb_device **devs;
    const ssize_t count = libusb_get_device_list(find_ctx, &devs);
    if (count < 0) {
        return list;
    }

    // Iterate over devices
    for (ssize_t i = 0; i < count; ++i) {
        libusb_device *dev = devs[i];

        libusb_device_descriptor desc{};
        if (libusb_get_device_descriptor(dev, &desc) == 0) {
            // Check if the device is using libusb driver
            if (desc.bDeviceClass == LIBUSB_CLASS_PER_INTERFACE) {
                uint8_t bus_num = libusb_get_bus_number(dev);
                uint8_t port_num = libusb_get_port_number(dev);

                // Prefer the chip name we know over a vague product string like
                // "802.11n NIC", but fall back to whatever the OS reports.
                const auto known = kKnownAdapters.find(make_device_key(desc.idVendor, desc.idProduct));
                const bool is_known = known != kKnownAdapters.end();

                std::string product_name = query_product_name(dev, desc);
                std::string final_product_name = is_known ? known->second : product_name;
                if (final_product_name.empty()) {
                    final_product_name = "Unknown USB device";
                }

                DeviceId dev_id = {
                    .vendor_id = desc.idVendor,
                    .product_id = desc.idProduct,
                    .bus_num = bus_num,
                    .port_num = port_num,
                    .display_name = elide(final_product_name, kMaxProductNameChars) + " [" + std::to_string(bus_num) +
                                    ":" + std::to_string(port_num) + "]",
                    .known_adapter = is_known,
                };

                list.push_back(dev_id);
            }
        }
    }

    // Supported FPV adapters first, then alphabetically, so the one the user
    // actually wants is at the top instead of buried among mice and hubs.
    std::sort(list.begin(), list.end(), [](const DeviceId &a, const DeviceId &b) {
        if (a.known_adapter != b.known_adapter) {
            return a.known_adapter;
        }
        return a.display_name < b.display_name;
    });

    // Free the list of devices
    libusb_free_device_list(devs, 1);

    // Deinitialize libusb
    libusb_exit(find_ctx);

    return list;
}

bool WfbngLink::start(const DeviceId &deviceId, uint8_t channel, int channelWidthMode, const std::string &kPath) {
    GuiInterface::Instance().wifiFrameCount_ = 0;
    GuiInterface::Instance().wfbngFrameCount_ = 0;
    GuiInterface::Instance().rtpPktCount_ = 0;
    GuiInterface::Instance().UpdateCount();

    link_score_[0].store(1000, std::memory_order_relaxed);
    link_score_[1].store(1000, std::memory_order_relaxed);
    has_second_antenna_.store(false, std::memory_order_relaxed);
    last_video_frame_time_ns_.store(0, std::memory_order_relaxed);

    key_path = kPath;

    if (usb_thread) {
        GuiInterface::Instance().PutLog(LogLevel::Error, "USB thread already exists");
        return false;
    }

    exit_requested = false;

    auto logger = std::make_shared<Logger>();
    logger->set_level(Logger::Level::Info);

    if (ctx) {
        GuiInterface::Instance().PutLog(LogLevel::Error, "libusb context should be null");
        return false;
    }

    int rc = libusb_init(&ctx);
    if (rc < 0) {
        GuiInterface::Instance().PutLog(LogLevel::Error, "Failed to initialize libusb");
        return false;
    }

    libusb_set_option(ctx, LIBUSB_OPTION_LOG_LEVEL, LIBUSB_LOG_LEVEL_ERROR);

    // Get a list of USB devices
    libusb_device **devs;
    ssize_t count = libusb_get_device_list(ctx, &devs);
    if (count < 0) {
        libusb_exit(ctx);
        ctx = nullptr;
        return false;
    }

    libusb_device *target_dev{};

    // Iterate over devices
    for (ssize_t i = 0; i < count; ++i) {
        libusb_device *dev = devs[i];
        libusb_device_descriptor desc{};
        if (libusb_get_device_descriptor(dev, &desc) == 0) {
            // Check if the device is using libusb driver
            if (desc.bDeviceClass == LIBUSB_CLASS_PER_INTERFACE) {
                const int bus_num = libusb_get_bus_number(dev);
                const int port_num = libusb_get_port_number(dev);

                if (desc.idVendor == deviceId.vendor_id && desc.idProduct == deviceId.product_id &&
                    bus_num == deviceId.bus_num && port_num == deviceId.port_num) {
                    target_dev = dev;
                }
            }
        }
    }

    if (!target_dev) {
        GuiInterface::Instance().PutLog(LogLevel::Error, "Invalid device ID!");
        // Free the list of devices
        libusb_free_device_list(devs, 1);
        libusb_exit(ctx);
        ctx = nullptr;
        return false;
    }

    // This cannot handle multiple devices with the same vendor_id and product_id.
    // devHandle = libusb_open_device_with_vid_pid(ctx, wifiDeviceVid, wifiDevicePid);
    libusb_open(target_dev, &dev_handle);

    // Free the list of devices
    libusb_free_device_list(devs, 1);

    if (dev_handle == nullptr) {
        libusb_exit(ctx);
        ctx = nullptr;

        GuiInterface::Instance().PutLog(LogLevel::Error,
                                        "Cannot open device {:04x}:{:04x} at [{:}:{:}]",
                                        deviceId.vendor_id,
                                        deviceId.product_id,
                                        deviceId.bus_num,
                                        deviceId.port_num);
        GuiInterface::Instance().ShowTip("invalid usb msg", true);

        return false;
    }

    // Find the Wi-Fi interface (handles composite devices like RTL8822BU)
    int iface = devourer::find_wifi_interface(dev_handle);

    // Prepare the USB device: lock, detach kernel driver, set config, claim
    // (do_reset=false: libusb_reset_device can cause RTL8812AU to re-enumerate
    //  with a stale handle on Windows/WinUSB, breaking URB completion)
    std::shared_ptr<devourer::UsbDeviceLock> usb_lock;
    rc = devourer::claim_interface_then_reset(dev_handle, iface, logger, false, usb_lock);
    if (rc < 0) {
        libusb_close(dev_handle);
        dev_handle = nullptr;

        libusb_exit(ctx);
        ctx = nullptr;

        GuiInterface::Instance().PutLog(LogLevel::Error, "Failed to claim interface: {}", rc);

        return false;
    }

    // Raw passthrough mode: callers (WebUiBridge and alink) frame their own
    // [2-byte BE length][IPv4 packet] datagrams before sending to UDP port 8001.
    // Using a single TxFrame keeps one wfb-ng session key and FEC sequence on WFB_TX_PORT.
    tx_frame = std::make_shared<TxFrame>(false);

    usb_thread = std::make_shared<std::thread>([=, this]() {
        WiFiDriver wifi_driver{logger};
        try {
            if (exit_requested) {
                return;
            }

            rtl_device = wifi_driver.CreateRadio(dev_handle, ctx, usb_lock);

            if (exit_requested) {
                return;
            }

            // Unconditionally spawn the USB TX thread on link startup.
            // The TX worker (tx_frame) listens on UDP port 8001 to route uplink packets to USB Wi-Fi.
            //
            // Note: Do NOT conditionally wrap this thread creation with `alink_enabled`.
            // Adaptive Link can be enabled/disabled dynamically at runtime via enable_alink().
            // Pre-starting the TX worker guarantees uplink readiness whenever Adaptive Link is turned on.
            // When no TX packets are being sent, the thread blocks in socket wait with negligible overhead.
            if (!usb_tx_thread) {
                std::shared_ptr<TxArgs> args = std::make_shared<TxArgs>();
                args->udp_port = 8001;
                args->link_id = link_id;
                args->keypair = key_path;
                args->stbc = true;
                args->ldpc = true;
                args->mcs_index = 0;
                args->vht_mode = false;
                args->short_gi = false;
                args->bandwidth = 20;
                args->k = 1;
                args->n = 5;
                args->radio_port = WFB_TX_PORT;

                // printf("Radio link ID %d, radio port %d\n", args->link_id, args->radio_port);

                init_thread(usb_tx_thread, [&]() {
                    return std::make_unique<std::thread>([this, args] {
                        tx_frame->run(rtl_device.get(), args.get());
                        GuiInterface::Instance().PutLog(LogLevel::Info, "USB TX thread should stop");
                    });
                });
            }

            if (alink_enabled) {
                stop_adaptive_link();
                start_link_quality_thread();
            }

            // Note: Init() brings up RX DMA and enters a blocking receive loop.
            // Must be called last after initializing all worker threads (TX, alink, etc.).
            rtl_device->Init(
                [this](const Packet &p) {
                    handle_80211_frame(p);
                    GuiInterface::Instance().UpdateCount();
                },
                SelectedChannel{
                    .Channel = channel,
                    .ChannelOffset = 0,
                    .ChannelWidth = static_cast<ChannelWidth_t>(channelWidthMode),
                });

            GuiInterface::Instance().PutLog(LogLevel::Info, "RTL device loop exited");
        } catch (const std::runtime_error &e) {
            GuiInterface::Instance().PutLog(LogLevel::Error, e.what());

            GuiInterface::Instance().ShowTip("invalid device", true);
        } catch (...) {
        }

        // Clean shutdown: halt TRX DMA and power down the chip while USB is
        // still open, then destroy the device object so its destructor
        // (quiesce_tx, thread joins, hal_deinit) runs BEFORE libusb_close.
        // Destroying after close is UB (destructor does USB register writes).
        if (rtl_device) {
            rtl_device->Stop();
            rtl_device.reset();
        }

        auto rc1 = libusb_release_interface(dev_handle, iface);
        if (rc1 < 0) {
            GuiInterface::Instance().PutLog(LogLevel::Error, "Failed to release interface");
        }

        stop_adaptive_link();
        tx_frame->stop();
        destroy_thread(usb_tx_thread);
        GuiInterface::Instance().PutLog(LogLevel::Info, "USB TX thread stopped");
        // destroy_thread(usb_event_thread);

        libusb_close(dev_handle);
        libusb_exit(ctx);

        dev_handle = nullptr;
        ctx = nullptr;

        GuiInterface::Instance().EmitWifiStopped();
        first_rtp_packet_received = false;

        GuiInterface::Instance().PutLog(LogLevel::Info, "USB thread stopped");
    });

    // Expose the sky-end WebUI on localhost without requiring a privileged TUN interface.
    web_ui_bridge_ = std::make_unique<WebUiBridge>();
    web_ui_bridge_->start(kWebUiProxyPort, "10.5.0.1", "10.5.0.10", 80, 8001, 8000);

    return true;
}

void WfbngLink::init_thread(std::unique_ptr<std::thread> &thread,
                            const std::function<std::unique_ptr<std::thread>()> &init_func) {
    std::unique_lock lock(thread_mutex);
    destroy_thread(thread);
    thread = init_func();
}

void WfbngLink::destroy_thread(std::unique_ptr<std::thread> &thread) {
    std::unique_ptr<std::thread> target_thread;
    {
        std::unique_lock lock(thread_mutex);
        target_thread = std::move(thread);
    }
    if (target_thread && target_thread->joinable()) {
        target_thread->join();
    }
}

void WfbngLink::start_link_quality_thread() {
    GuiInterface::Instance().PutLog(LogLevel::Info, "Start alink thread");

    auto thread_func = [this]() {
        std::this_thread::sleep_for(std::chrono::seconds(1));

        fec_controller.setEnabled(true);

        std::string ip = "127.0.0.1";
        int port = 8001;

        const int sock_fd = socket(AF_INET, SOCK_DGRAM, 0);

        // Create UDP socket
        if (sock_fd < 0) {
            printf("Socket creation failed");
            return;
        }

        int opt = 1;
        wfb_setsockopt(sock_fd, SOL_SOCKET, SO_REUSEADDR, (const char *)&opt, sizeof(opt));

        struct sockaddr_in server_addr = {};
        server_addr.sin_family = AF_INET;
        server_addr.sin_port = htons(port);

        // Convert the IP address from text to binary form
        if (inet_pton(AF_INET, ip.c_str(), &server_addr.sin_addr) <= 0) {
            printf("Invalid IP address");
            wfb_close(sock_fd);
            return;
        }

        while (!this->alink_should_stop) {
            auto quality = signal_quality_calculator->calculate_signal_quality();

            // Best values of the antennas.
            int best_rssi = std::max(quality.rssi[0], quality.rssi[1]);
            int best_snr = std::max(quality.snr[0], quality.snr[1]);
            int best_link_score = std::max(quality.link_score[0], quality.link_score[1]);

            time_t currentEpoch = time(nullptr);

            // Prepare & send a message
            {
                uint32_t len;
                char message[100];

                /**
                     1741491090:1602:1602:1:0:-70:24:num_ants:pnlt:fec_change:code

                     <gs_time>:<link_score>:<link_score>:<fec>:<lost>:<rssi_dB>:<snr_dB>:<num_ants>:<noise_penalty>:<fec_change>:<idr_request_code>

                    gs_time: gs clock
                    link_score: 1000 - 2000 sent twice (already including any penalty)
                    link_score: 1000 - 2000 sent twice (already including any penalty)
                    fec: instantaneus fec_rec (only used by old fec_rec_pntly now disabled by default)
                    lost: instantaneus lost (not used)
                    rssi_dB: best antenna rssi (for osd)
                    snr_dB: best antenna snr_dB (for osd)
                    num_ants: number of gs antennas (for osd)
                    noise_penalty: penalty deducted from score due to noise (for osd)
                    fec_change: int from 0 to 5 : how much to alter fec based on noise
                    optional idr_request_code: 4 char unique code to request 1 keyframe (no need to send special extra
                   packets)
                 */

                // Change FEC level.
                if (quality.lost_last_second > 2)
                    fec_controller.bump(5);
                else {
                    if (quality.recovered_last_second > 30) {
                        fec_controller.bump(5);
                    } else if (quality.recovered_last_second > 24) {
                        fec_controller.bump(3);
                    } else if (quality.recovered_last_second > 22) {
                        fec_controller.bump(2);
                    } else if (quality.recovered_last_second > 18) {
                        fec_controller.bump(1);
                    } else {
                        fec_controller.bump(0);
                    }
                }

                const int fec_lvl = fec_controller.value();
                GuiInterface::Instance().drone_fec_level_ = fec_lvl;

                // Prepare the TX message
                snprintf(message + sizeof(len),
                         sizeof(message) - sizeof(len),
                         "%ld:%d:%d:%d:%d:%d:%f:0:-1:%d:%s\n",
                         static_cast<long>(currentEpoch),
                         best_link_score,
                         best_link_score,
                         quality.recovered_last_second,
                         quality.lost_last_second,
                         best_rssi,
                         (float)best_snr,
                         fec_lvl,
                         quality.idr_code.c_str());

                len = (uint32_t)strlen(message + sizeof(len));

                // Put message length in the message header
                uint32_t net_len = htonl(len);
                memcpy(message, &net_len, sizeof(len));

                // printf("TX message: %s", message + sizeof(len));

                const size_t buf_size = len + sizeof(len);

                // printf("Alink thread sends a packet, size %lu\n", buf_size);

                const auto packet =
                    build_alink_ip_udp_packet(reinterpret_cast<const uint8_t *>(message), buf_size);

                const ssize_t sent = wfb_sendto(sock_fd,
                                                packet.data(),
                                                static_cast<int>(packet.size()),
                                                0,
                                                (struct sockaddr *)&server_addr,
                                                sizeof(server_addr));
                if (sent < 0) {
                    printf("Failed to send message");
                    break;
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }

        wfb_close(sock_fd);
        this->alink_should_stop = false;
    };

    init_thread(link_quality_thread, [=]() { return std::make_unique<std::thread>(thread_func); });

    rtl_device->SetTxPower(static_cast<uint8_t>(alink_tx_power));
}

void WfbngLink::stop_adaptive_link() {
    GuiInterface::Instance().PutLog(LogLevel::Info, "Stopping alink thread");

    std::unique_lock lock(thread_mutex);

    if (!link_quality_thread) {
        return;
    }

    alink_should_stop = true;
    destroy_thread(link_quality_thread);

    GuiInterface::Instance().PutLog(LogLevel::Info, "Alink thread stopped");
}

void WfbngLink::handle_80211_frame(const Packet &packet) {
    GuiInterface::Instance().wifiFrameCount_++;
    GuiInterface::Instance().UpdateCount();

    const RxFrame frame(packet.Data);
    if (!frame.IsValidWfbFrame()) {
        return;
    }

    GuiInterface::Instance().wfbngFrameCount_++;
    GuiInterface::Instance().UpdateCount();

    const uint8_t video_radio_port = 0;
    const uint64_t epoch = 0;

    const uint32_t video_channel_id_f = (link_id << 8) + video_radio_port;
    const uint32_t video_channel_id_be = htobe32(video_channel_id_f);

    const auto *video_channel_id_be8 = reinterpret_cast<const uint8_t *>(&video_channel_id_be);

    int mavlink_client_port = 14550;
    uint8_t mavlink_radio_port = 0x10;
    uint32_t mavlink_channel_id_f = (link_id << 8) + mavlink_radio_port;
    const uint32_t mavlink_channel_id_be = htobe32(mavlink_channel_id_f);
    const auto *mavlink_channel_id_be8 = reinterpret_cast<const uint8_t *>(&mavlink_channel_id_be);

    int udp_client_port = 8000;
    uint8_t udp_radio_port = WFB_RX_PORT;
    uint32_t udp_channel_id_f = (link_id << 8) + udp_radio_port;
    const uint32_t udp_channel_id_be = htobe32(udp_channel_id_f);
    const auto *udp_channel_id_be8 = reinterpret_cast<const uint8_t *>(&udp_channel_id_be);

    std::string client_addr = "127.0.0.1";

    if (!video_aggregator) {
        video_aggregator = std::make_unique<AggregatorX>(client_addr,
                                                         GuiInterface::Instance().playerVideoPort,
                                                         key_path.c_str(),
                                                         epoch,
                                                         video_channel_id_f,
                                                         0,
                                                         GuiInterface::Instance().playerAudioPort);
    }
    if (!udp_aggregator) {
        udp_aggregator =
            std::make_unique<AggregatorX>(client_addr, udp_client_port, key_path, epoch, udp_channel_id_f, 0);
    }

    static int8_t rssi[2] = {1, 1};
    static uint8_t antenna[4] = {1, 1, 1, 1};
    uint32_t freq = 0;
    int8_t noise[4] = {1, 1, 1, 1};

    std::lock_guard lock(agg_mutex);

    // Video frame
    if (frame.MatchesChannelID(video_channel_id_be8)) {
        // Update signal quality
        signal_quality_calculator->add_rssi(packet.RxAtrib.rssi[0], packet.RxAtrib.rssi[1]);
        signal_quality_calculator->add_snr(packet.RxAtrib.snr[0], packet.RxAtrib.snr[1]);

        video_aggregator->process_packet(packet.Data.data() + sizeof(ieee80211_header),
                                         packet.Data.size() - sizeof(ieee80211_header) - 4,
                                         0,
                                         antenna,
                                         rssi,
                                         noise,
                                         freq,
                                         0,
                                         0,
                                         NULL);

        signal_quality_calculator->add_fec(video_aggregator->count_p_all,
                                           video_aggregator->count_p_fec_recovered,
                                           video_aggregator->count_p_lost);

        // This is necessary.
        video_aggregator->clear_stats();

        const auto quality = signal_quality_calculator->calculate_signal_quality();
        link_score_[0].store(quality.link_score[0], std::memory_order_relaxed);
        link_score_[1].store(quality.link_score[1], std::memory_order_relaxed);
        if (packet.RxAtrib.rssi[1] > 0) {
            has_second_antenna_.store(true, std::memory_order_relaxed);
        }
        const auto now_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                                std::chrono::steady_clock::now().time_since_epoch())
                                .count();
        last_video_frame_time_ns_.store(now_ns, std::memory_order_relaxed);
        packets_lost_ = quality.lost_last_second;
    }
    // MAVLink frame
    else if (frame.MatchesChannelID(mavlink_channel_id_be8)) {
        // GuiInterface::Instance().PutLog(LogLevel::Warn, "Received a MAVLink frame, but we're unable to handle it!");
    }
    // UDP tunnel downlink frame -> forward to localhost:8000 for WebUiBridge.
    else if (frame.MatchesChannelID(udp_channel_id_be8)) {
        udp_aggregator->process_packet(packet.Data.data() + sizeof(ieee80211_header),
                                       packet.Data.size() - sizeof(ieee80211_header) - 4,
                                       0,
                                       antenna,
                                       rssi,
                                       noise,
                                       freq,
                                       0,
                                       0,
                                       NULL);
    }
}

std::vector<int> WfbngLink::get_link_score() const {
    const auto now_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                            std::chrono::steady_clock::now().time_since_epoch())
                            .count();
    const auto last_ns = last_video_frame_time_ns_.load(std::memory_order_relaxed);
    const bool stale = (last_ns == 0) || (now_ns - last_ns > 1'000'000'000LL);

    const int score0 = stale ? 1000 : link_score_[0].load(std::memory_order_relaxed);
    if (!has_second_antenna_.load(std::memory_order_relaxed)) {
        return {score0};
    }

    const int score1 = stale ? 1000 : link_score_[1].load(std::memory_order_relaxed);
    return {score0, score1};
}

int WfbngLink::get_packet_loss() const {
    return packets_lost_;
}

void WfbngLink::stop() {
    // Signal the thread immediately.
    exit_requested = true;

    if (rtl_device) {
        rtl_device->StopRxLoop();
    }

    // Wait for the USB thread to exit.
    if (usb_thread && usb_thread->joinable()) {
        usb_thread->join();
        usb_thread.reset();
    }

    if (web_ui_bridge_) {
        web_ui_bridge_->stop();
        web_ui_bridge_.reset();
    }

    // Destroy video and UDP aggregators, forcibly close the socket ports they hold
    {
        std::lock_guard lock(agg_mutex);
        video_aggregator.reset();
        udp_aggregator.reset();
    }
}

bool WfbngLink::get_alink_enabled() const {
    return alink_enabled;
}

int WfbngLink::get_alink_tx_power() const {
    return alink_tx_power;
}

bool WfbngLink::is_web_ui_bridge_running() const {
    return web_ui_bridge_ && web_ui_bridge_->is_running();
}

uint16_t WfbngLink::get_web_ui_bridge_port() const {
    return web_ui_bridge_ ? web_ui_bridge_->local_proxy_port() : kWebUiProxyPort;
}

void WfbngLink::enable_alink(const bool enable) {
    if (alink_enabled == enable) {
        return;
    }

    alink_enabled = enable;
    alink_should_stop = !enable;

    // Enable alink during playing.
    if (alink_enabled && usb_thread) {
        if (link_quality_thread && link_quality_thread->joinable()) {
            link_quality_thread->join();
            link_quality_thread = nullptr;
        }
        start_link_quality_thread();
    }
}

void WfbngLink::set_alink_tx_power(const int tx_power) {
    if (tx_power <= 0) {
        GuiInterface::Instance().PutLog(LogLevel::Warn, "Invalid alink tx power!");
        return;
    }
    alink_tx_power = tx_power;

    // Change alink tx power during playing.
    if (alink_enabled && link_quality_thread && rtl_device) {
        GuiInterface::Instance().PutLog(LogLevel::Info, "Set alink tx power dynamically: {}", tx_power);

        rtl_device->SetTxPower(static_cast<uint8_t>(alink_tx_power));
    } else {
        GuiInterface::Instance().PutLog(LogLevel::Info, "Set alink tx power: {}", tx_power);
    }
}

WfbngLink::WfbngLink() {
#ifdef _WIN32
    WSADATA wsaData;
    if (WSAStartup(MAKEWORD(2, 2), &wsaData) != 0) {
        GuiInterface::Instance().PutLog(LogLevel::Error, "WSAStartup failed");
        return;
    }
#endif

    signal_quality_calculator = std::make_unique<SignalQualityCalculator>();
}

WfbngLink::~WfbngLink() {
#ifdef _WIN32
    WSACleanup();
#endif

    stop();
}
