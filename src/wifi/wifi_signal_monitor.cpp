#include "wifi_signal_monitor.h"

#include <algorithm>
#include <chrono>

#ifdef __linux__
    #include <arpa/inet.h>
    #include <ifaddrs.h>
    #include <linux/genetlink.h>
    #include <linux/netlink.h>
    #include <linux/nl80211.h>
    #include <net/if.h>
    #include <sys/socket.h>
    #include <unistd.h>

    #include <cstring>
    #include <vector>
#endif

namespace {

constexpr auto POLL_INTERVAL = std::chrono::milliseconds(200);

constexpr int SIGNAL_MIN_DBM = -90;
constexpr int SIGNAL_MAX_DBM = -40;
constexpr int LINK_SCORE_MIN = 1000;
constexpr int LINK_SCORE_MAX = 2000;

#ifdef __linux__

constexpr size_t RECV_BUFFER_SIZE = 64 * 1024;

/// Minimal generic netlink client for the nl80211 station query. Avoids a libnl dependency.
class Nl80211Socket {
public:
    Nl80211Socket() {
        fd_ = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_GENERIC);
        if (fd_ < 0) {
            return;
        }

        sockaddr_nl local{};
        local.nl_family = AF_NETLINK;
        timeval timeout{1, 0};
        if (bind(fd_, reinterpret_cast<sockaddr *>(&local), sizeof(local)) != 0 ||
            setsockopt(fd_, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) != 0) {
            close_fd();
            return;
        }

        family_id_ = resolve_family();
        if (family_id_ == 0) {
            close_fd();
        }
    }

    ~Nl80211Socket() {
        close_fd();
    }

    Nl80211Socket(const Nl80211Socket &) = delete;
    Nl80211Socket &operator=(const Nl80211Socket &) = delete;

    bool is_open() const {
        return fd_ >= 0;
    }

    /// Dump stations on `ifindex` and return the first one with a signal value.
    std::optional<WifiStationInfo> get_station(uint32_t ifindex) {
        std::vector<uint8_t> request;
        begin_message(request, family_id_, NLM_F_REQUEST | NLM_F_DUMP, NL80211_CMD_GET_STATION);
        put_attr(request, NL80211_ATTR_IFINDEX, &ifindex, sizeof(ifindex));
        if (!send_message(request)) {
            return std::nullopt;
        }

        std::optional<WifiStationInfo> result;
        receive([&](const nlmsghdr *header) {
            if (result || header->nlmsg_type != family_id_) {
                return;
            }
            for_each_attr(genl_payload(header),
                          genl_payload_len(header),
                          [&](uint16_t type, const uint8_t *data, size_t len) {
                              if (type == NL80211_ATTR_STA_INFO) {
                                  result = parse_station_info(data, len);
                              }
                          });
        });
        return result;
    }

private:
    int fd_ = -1;
    uint16_t family_id_ = 0;
    uint32_t seq_ = 0;

    void close_fd() {
        if (fd_ >= 0) {
            close(fd_);
            fd_ = -1;
        }
    }

    void begin_message(std::vector<uint8_t> &message, uint16_t type, uint16_t flags, uint8_t cmd) {
        message.assign(NLMSG_HDRLEN + GENL_HDRLEN, 0);
        auto *header = reinterpret_cast<nlmsghdr *>(message.data());
        header->nlmsg_type = type;
        header->nlmsg_flags = flags;
        header->nlmsg_seq = ++seq_;
        auto *genl = reinterpret_cast<genlmsghdr *>(message.data() + NLMSG_HDRLEN);
        genl->cmd = cmd;
        genl->version = 1;
    }

    static void put_attr(std::vector<uint8_t> &message, uint16_t type, const void *data, size_t len) {
        const size_t offset = message.size();
        message.resize(offset + NLA_ALIGN(NLA_HDRLEN + len), 0);
        auto *attr = reinterpret_cast<nlattr *>(message.data() + offset);
        attr->nla_len = static_cast<uint16_t>(NLA_HDRLEN + len);
        attr->nla_type = type;
        std::memcpy(message.data() + offset + NLA_HDRLEN, data, len);
    }

    bool send_message(std::vector<uint8_t> &message) {
        reinterpret_cast<nlmsghdr *>(message.data())->nlmsg_len = static_cast<uint32_t>(message.size());
        sockaddr_nl kernel{};
        kernel.nl_family = AF_NETLINK;
        return sendto(fd_, message.data(), message.size(), 0, reinterpret_cast<sockaddr *>(&kernel), sizeof(kernel)) ==
               static_cast<ssize_t>(message.size());
    }

    /// Read replies to the last request until it completes, an error arrives, or the receive times out.
    template <typename Handler>
    void receive(Handler &&handler) {
        std::vector<uint8_t> buffer(RECV_BUFFER_SIZE);
        while (true) {
            const auto size = recv(fd_, buffer.data(), buffer.size(), 0);
            if (size <= 0) {
                return;
            }

            auto remaining = static_cast<int>(size);
            for (auto *header = reinterpret_cast<const nlmsghdr *>(buffer.data()); NLMSG_OK(header, remaining);
                 header = NLMSG_NEXT(header, remaining)) {
                if (header->nlmsg_seq != seq_) {
                    continue;
                }
                if (header->nlmsg_type == NLMSG_DONE || header->nlmsg_type == NLMSG_ERROR) {
                    return;
                }
                handler(header);
                if (!(header->nlmsg_flags & NLM_F_MULTI)) {
                    return;
                }
            }
        }
    }

    static const uint8_t *genl_payload(const nlmsghdr *header) {
        return reinterpret_cast<const uint8_t *>(NLMSG_DATA(header)) + GENL_HDRLEN;
    }

    static size_t genl_payload_len(const nlmsghdr *header) {
        const size_t len = header->nlmsg_len;
        return len > NLMSG_HDRLEN + GENL_HDRLEN ? len - NLMSG_HDRLEN - GENL_HDRLEN : 0;
    }

    template <typename Visitor>
    static void for_each_attr(const uint8_t *data, size_t len, Visitor &&visitor) {
        while (len >= NLA_HDRLEN) {
            const auto *attr = reinterpret_cast<const nlattr *>(data);
            if (attr->nla_len < NLA_HDRLEN || attr->nla_len > len) {
                return;
            }
            visitor(static_cast<uint16_t>(attr->nla_type & NLA_TYPE_MASK),
                    data + NLA_HDRLEN,
                    attr->nla_len - NLA_HDRLEN);
            const size_t step = std::min<size_t>(NLA_ALIGN(attr->nla_len), len);
            data += step;
            len -= step;
        }
    }

    template <typename T>
    static std::optional<T> read_value(const uint8_t *data, size_t len) {
        if (len < sizeof(T)) {
            return std::nullopt;
        }
        T value;
        std::memcpy(&value, data, sizeof(T));
        return value;
    }

    /// Bitrate in Mbit/s from an NL80211_STA_INFO_{TX,RX}_BITRATE nest.
    static std::optional<double> parse_bitrate(const uint8_t *data, size_t len) {
        std::optional<uint32_t> bitrate32;
        std::optional<uint16_t> bitrate16;
        for_each_attr(data, len, [&](uint16_t type, const uint8_t *value, size_t value_len) {
            if (type == NL80211_RATE_INFO_BITRATE32) {
                bitrate32 = read_value<uint32_t>(value, value_len);
            } else if (type == NL80211_RATE_INFO_BITRATE) {
                bitrate16 = read_value<uint16_t>(value, value_len);
            }
        });
        // Both are in units of 100 kbit/s.
        if (bitrate32) {
            return *bitrate32 / 10.0;
        }
        if (bitrate16) {
            return *bitrate16 / 10.0;
        }
        return std::nullopt;
    }

    static std::optional<WifiStationInfo> parse_station_info(const uint8_t *data, size_t len) {
        WifiStationInfo info;
        bool has_signal = false;
        for_each_attr(data, len, [&](uint16_t type, const uint8_t *value, size_t value_len) {
            switch (type) {
                case NL80211_STA_INFO_SIGNAL:
                    if (const auto signal = read_value<int8_t>(value, value_len)) {
                        info.signal_dbm = *signal;
                        has_signal = true;
                    }
                    break;
                case NL80211_STA_INFO_SIGNAL_AVG:
                    info.signal_avg_dbm = read_value<int8_t>(value, value_len);
                    break;
                case NL80211_STA_INFO_TX_BITRATE:
                    info.tx_bitrate_mbps = parse_bitrate(value, value_len);
                    break;
                case NL80211_STA_INFO_RX_BITRATE:
                    info.rx_bitrate_mbps = parse_bitrate(value, value_len);
                    break;
                case NL80211_STA_INFO_TX_RETRIES:
                    info.tx_retries = read_value<uint32_t>(value, value_len);
                    break;
                case NL80211_STA_INFO_TX_FAILED:
                    info.tx_failed = read_value<uint32_t>(value, value_len);
                    break;
                case NL80211_STA_INFO_BEACON_LOSS:
                    info.beacon_loss = read_value<uint32_t>(value, value_len);
                    break;
                default:
                    break;
            }
        });
        if (!has_signal) {
            return std::nullopt;
        }
        return info;
    }

    uint16_t resolve_family() {
        std::vector<uint8_t> request;
        begin_message(request, GENL_ID_CTRL, NLM_F_REQUEST, CTRL_CMD_GETFAMILY);
        constexpr char name[] = NL80211_GENL_NAME;
        put_attr(request, CTRL_ATTR_FAMILY_NAME, name, sizeof(name));
        if (!send_message(request)) {
            return 0;
        }

        uint16_t family_id = 0;
        receive([&](const nlmsghdr *header) {
            if (header->nlmsg_type != GENL_ID_CTRL) {
                return;
            }
            for_each_attr(genl_payload(header),
                          genl_payload_len(header),
                          [&](uint16_t type, const uint8_t *data, size_t len) {
                              if (type == CTRL_ATTR_FAMILY_ID) {
                                  family_id = read_value<uint16_t>(data, len).value_or(0);
                              }
                          });
        });
        return family_id;
    }
};

/// Name of the interface whose IPv4 subnet contains `address`. Empty if none.
std::string find_interface_for(const std::string &address) {
    in_addr target{};
    if (inet_pton(AF_INET, address.c_str(), &target) != 1) {
        return {};
    }

    ifaddrs *list = nullptr;
    if (getifaddrs(&list) != 0) {
        return {};
    }

    std::string result;
    for (const ifaddrs *entry = list; entry; entry = entry->ifa_next) {
        if (!entry->ifa_addr || !entry->ifa_netmask || entry->ifa_addr->sa_family != AF_INET ||
            (entry->ifa_flags & IFF_LOOPBACK)) {
            continue;
        }
        const auto local = reinterpret_cast<const sockaddr_in *>(entry->ifa_addr)->sin_addr.s_addr;
        const auto mask = reinterpret_cast<const sockaddr_in *>(entry->ifa_netmask)->sin_addr.s_addr;
        if ((local & mask) == (target.s_addr & mask)) {
            result = entry->ifa_name;
            break;
        }
    }
    freeifaddrs(list);
    return result;
}

#endif

} // namespace

WifiSignalMonitor::WifiSignalMonitor(AddressSource address_source) : address_source_(std::move(address_source)) {}

WifiSignalMonitor::~WifiSignalMonitor() {
    stop();
}

void WifiSignalMonitor::start() {
#ifdef __linux__
    if (thread_) {
        return;
    }
    should_stop_ = false;
    thread_ = std::make_unique<std::thread>([this] { run(); });
#endif
}

void WifiSignalMonitor::stop() {
    {
        std::lock_guard lock(stop_mutex_);
        should_stop_ = true;
    }
    stop_cv_.notify_all();
    if (thread_) {
        if (thread_->joinable()) {
            thread_->join();
        }
        thread_.reset();
    }

    std::lock_guard lock(station_mutex_);
    station_.reset();
}

std::optional<WifiStationInfo> WifiSignalMonitor::get_station() const {
    std::lock_guard lock(station_mutex_);
    return station_;
}

int WifiSignalMonitor::signal_to_link_score(int signal_dbm) {
    const int clamped = std::clamp(signal_dbm, SIGNAL_MIN_DBM, SIGNAL_MAX_DBM);
    return LINK_SCORE_MIN +
           (clamped - SIGNAL_MIN_DBM) * (LINK_SCORE_MAX - LINK_SCORE_MIN) / (SIGNAL_MAX_DBM - SIGNAL_MIN_DBM);
}

void WifiSignalMonitor::run() {
#ifdef __linux__
    std::unique_ptr<Nl80211Socket> socket;

    while (!should_stop_) {
        std::optional<WifiStationInfo> station;

        if (!socket || !socket->is_open()) {
            socket = std::make_unique<Nl80211Socket>();
        }

        const auto interface = find_interface_for(address_source_());
        const auto ifindex = interface.empty() ? 0 : if_nametoindex(interface.c_str());
        if (socket->is_open() && ifindex != 0) {
            station = socket->get_station(ifindex);
            if (station) {
                station->interface = interface;
            }
        }

        {
            std::lock_guard lock(station_mutex_);
            station_ = station;
        }

        std::unique_lock lock(stop_mutex_);
        stop_cv_.wait_for(lock, POLL_INTERVAL, [this] { return should_stop_.load(); });
    }
#endif
}
