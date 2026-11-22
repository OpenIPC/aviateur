#include "majestic_client.h"

#include <cctype>
#include <cerrno>
#include <cstring>
#include <map>
#include <thread>

#ifdef _WIN32
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #include <winsock2.h>
    #include <ws2tcpip.h>
#else
    #include <fcntl.h>
    #include <netdb.h>
    #include <poll.h>
    #include <sys/socket.h>
    #include <unistd.h>
#endif

namespace {

#ifdef _WIN32
using socket_t = SOCKET;
constexpr socket_t INVALID_SOCK = INVALID_SOCKET;

void close_socket(socket_t s) {
    closesocket(s);
}

int poll_socket(pollfd *fds, int timeout_ms) {
    return WSAPoll(fds, 1, timeout_ms);
}

bool set_nonblocking(socket_t s) {
    u_long mode = 1;
    return ioctlsocket(s, FIONBIO, &mode) == 0;
}

bool connect_in_progress() {
    return WSAGetLastError() == WSAEWOULDBLOCK;
}

bool would_block() {
    return WSAGetLastError() == WSAEWOULDBLOCK;
}
#else
using socket_t = int;
constexpr socket_t INVALID_SOCK = -1;

void close_socket(socket_t s) {
    close(s);
}

int poll_socket(pollfd *fds, int timeout_ms) {
    return poll(fds, 1, timeout_ms);
}

bool set_nonblocking(socket_t s) {
    int flags = fcntl(s, F_GETFL, 0);
    return flags >= 0 && fcntl(s, F_SETFL, flags | O_NONBLOCK) == 0;
}

bool connect_in_progress() {
    return errno == EINPROGRESS;
}

bool would_block() {
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
}
#endif

struct HttpResponse {
    int status = 0;
    std::string body;
    std::string error;
};

std::string base64_encode(const std::string &in) {
    static constexpr char table[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    size_t i = 0;
    for (; i + 2 < in.size(); i += 3) {
        uint32_t n = (uint8_t(in[i]) << 16) | (uint8_t(in[i + 1]) << 8) | uint8_t(in[i + 2]);
        out += table[(n >> 18) & 63];
        out += table[(n >> 12) & 63];
        out += table[(n >> 6) & 63];
        out += table[n & 63];
    }
    if (i + 1 == in.size()) {
        uint32_t n = uint8_t(in[i]) << 16;
        out += table[(n >> 18) & 63];
        out += table[(n >> 12) & 63];
        out += "==";
    } else if (i + 2 == in.size()) {
        uint32_t n = (uint8_t(in[i]) << 16) | (uint8_t(in[i + 1]) << 8);
        out += table[(n >> 18) & 63];
        out += table[(n >> 12) & 63];
        out += table[(n >> 6) & 63];
        out += '=';
    }
    return out;
}

std::string url_encode(const std::string &in) {
    static constexpr char hex[] = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : in) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out += char(c);
        } else {
            out += '%';
            out += hex[c >> 4];
            out += hex[c & 15];
        }
    }
    return out;
}

std::string to_lower(std::string s) {
    for (auto &c : s) {
        c = char(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

/// Returns false on malformed chunked encoding.
bool decode_chunked(const std::string &in, std::string &out) {
    size_t pos = 0;
    while (true) {
        size_t line_end = in.find("\r\n", pos);
        if (line_end == std::string::npos) {
            return false;
        }
        size_t size = std::strtoul(in.substr(pos, line_end - pos).c_str(), nullptr, 16);
        pos = line_end + 2;
        if (size == 0) {
            return true;
        }
        if (pos + size > in.size()) {
            return false;
        }
        out.append(in, pos, size);
        pos += size + 2;
    }
}

/// Minimal HTTP/1.1 client. One request per connection (`Connection: close`).
HttpResponse http_request(const MajesticClient::Options &options,
                          const std::string &method,
                          const std::string &path,
                          const std::string &content_type,
                          const std::string &body) {
    HttpResponse response;
    const int timeout_ms = static_cast<int>(options.timeout.count());

    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo *addr = nullptr;
    if (getaddrinfo(options.host.c_str(), std::to_string(options.port).c_str(), &hints, &addr) != 0 || !addr) {
        response.error = "Cannot resolve " + options.host;
        return response;
    }

    socket_t sock = socket(addr->ai_family, addr->ai_socktype, addr->ai_protocol);
    if (sock == INVALID_SOCK || !set_nonblocking(sock)) {
        freeaddrinfo(addr);
        if (sock != INVALID_SOCK) {
            close_socket(sock);
        }
        response.error = "Cannot create socket";
        return response;
    }

    int rc = connect(sock, addr->ai_addr, static_cast<int>(addr->ai_addrlen));
    freeaddrinfo(addr);
    if (rc != 0) {
        if (!connect_in_progress()) {
            close_socket(sock);
            response.error = "Cannot connect to " + options.host;
            return response;
        }
        pollfd pfd{sock, POLLOUT, 0};
        int so_error = 0;
        socklen_t len = sizeof(so_error);
        if (poll_socket(&pfd, timeout_ms) <= 0 ||
            getsockopt(sock, SOL_SOCKET, SO_ERROR, reinterpret_cast<char *>(&so_error), &len) != 0 || so_error != 0) {
            close_socket(sock);
            response.error = "Cannot connect to " + options.host;
            return response;
        }
    }

    std::string request = method + " " + path + " HTTP/1.1\r\n";
    request += "Host: " + options.host + "\r\n";
    request += "Authorization: Basic " + base64_encode(options.user + ":" + options.password) + "\r\n";
    request += "Connection: close\r\n";
    if (!content_type.empty()) {
        request += "Content-Type: " + content_type + "\r\n";
    }
    if (method == "POST") {
        request += "Content-Length: " + std::to_string(body.size()) + "\r\n";
    }
    request += "\r\n";
    request += body;

    size_t sent = 0;
    while (sent < request.size()) {
        pollfd pfd{sock, POLLOUT, 0};
        if (poll_socket(&pfd, timeout_ms) <= 0) {
            close_socket(sock);
            response.error = "Timeout sending request";
            return response;
        }
        auto n = send(sock, request.data() + sent, static_cast<int>(request.size() - sent), 0);
        if (n < 0) {
            if (would_block()) {
                continue;
            }
            close_socket(sock);
            response.error = "Send failed";
            return response;
        }
        sent += static_cast<size_t>(n);
    }

    std::string raw;
    char buf[4096];
    while (true) {
        pollfd pfd{sock, POLLIN, 0};
        if (poll_socket(&pfd, timeout_ms) <= 0) {
            close_socket(sock);
            response.error = "Timeout reading response";
            return response;
        }
        auto n = recv(sock, buf, sizeof(buf), 0);
        if (n < 0) {
            if (would_block()) {
                continue;
            }
            close_socket(sock);
            response.error = "Receive failed";
            return response;
        }
        if (n == 0) {
            break;
        }
        raw.append(buf, static_cast<size_t>(n));
    }
    close_socket(sock);

    size_t header_end = raw.find("\r\n\r\n");
    if (header_end == std::string::npos || raw.compare(0, 5, "HTTP/") != 0) {
        response.error = "Malformed HTTP response";
        return response;
    }

    size_t status_pos = raw.find(' ');
    response.status = std::atoi(raw.c_str() + status_pos + 1);

    std::map<std::string, std::string> headers;
    size_t line_start = raw.find("\r\n") + 2;
    while (line_start < header_end) {
        size_t line_end = raw.find("\r\n", line_start);
        std::string line = raw.substr(line_start, line_end - line_start);
        size_t colon = line.find(':');
        if (colon != std::string::npos) {
            size_t value_start = line.find_first_not_of(' ', colon + 1);
            headers[to_lower(line.substr(0, colon))] =
                value_start == std::string::npos ? "" : line.substr(value_start);
        }
        line_start = line_end + 2;
    }

    std::string payload = raw.substr(header_end + 4);
    if (to_lower(headers["transfer-encoding"]).find("chunked") != std::string::npos) {
        if (!decode_chunked(payload, response.body)) {
            response.error = "Malformed chunked body";
        }
    } else if (headers.count("content-length")) {
        response.body = payload.substr(0, std::strtoul(headers["content-length"].c_str(), nullptr, 10));
    } else {
        response.body = std::move(payload);
    }

    return response;
}

/// Calls `fn(path, value)` for every leaf of a nested object. `path` holds the keys from the root.
template <typename Fn>
void for_each_leaf(const nlohmann::json &node, std::vector<std::string> &path, Fn &&fn) {
    if (!node.is_object()) {
        fn(path, node);
        return;
    }
    for (const auto &[key, value] : node.items()) {
        path.push_back(key);
        for_each_leaf(value, path, fn);
        path.pop_back();
    }
}

std::string join(const std::vector<std::string> &parts, const std::string &sep) {
    std::string out;
    for (size_t i = 0; i < parts.size(); i++) {
        out += (i ? sep : "") + parts[i];
    }
    return out;
}

/// How the legacy CGI receives a value. YAML stores it untyped, so this is also the comparison form.
std::string legacy_value(const nlohmann::json &value) {
    if (value.is_null()) {
        return "";
    }
    if (value.is_string()) {
        return value.get<std::string>();
    }
    return value.dump();
}

std::string http_failure(const std::string &what, const HttpResponse &response) {
    if (!response.error.empty()) {
        return what + ": " + response.error;
    }
    if (response.status == 401) {
        return what + ": authentication failed";
    }
    return what + ": HTTP " + std::to_string(response.status) + (response.body.empty() ? "" : " " + response.body);
}

} // namespace

MajesticClient::MajesticClient(Options options) : options_(std::move(options)) {
#ifdef _WIN32
    WSADATA wsaData;
    WSAStartup(MAKEWORD(2, 2), &wsaData);
#endif
}

MajesticClient::~MajesticClient() {
#ifdef _WIN32
    WSACleanup();
#endif
}

bool MajesticClient::is_legacy() const {
    std::lock_guard lock(mutex_);
    return legacy_;
}

MajesticClient::Result MajesticClient::read_config() {
    Result result;

    auto response = http_request(options_, "GET", "/api/v1/config.json", "", "");
    if (!response.error.empty() || response.status != 200) {
        result.error = http_failure("Reading config", response);
        return result;
    }

    result.config = nlohmann::json::parse(response.body, nullptr, false);
    if (result.config.is_discarded() || !result.config.is_object()) {
        result.config = nullptr;
        result.error = "Reading config: invalid JSON";
        return result;
    }

    result.ok = true;
    return result;
}

MajesticClient::Result MajesticClient::write_config(const nlohmann::json &changes) {
    std::lock_guard lock(mutex_);

    if (!changes.is_object() || changes.empty()) {
        Result result;
        result.error = "Writing config: no changes";
        return result;
    }

    if (!legacy_) {
        bool not_found = false;
        auto result = write_config_api(changes, not_found);
        if (!not_found) {
            return result;
        }
        legacy_ = true;
    }

    return write_config_legacy(changes);
}

MajesticClient::Result MajesticClient::write_config_api(const nlohmann::json &changes, bool &not_found) {
    Result result;

    auto response = http_request(options_, "POST", "/api/v1/config", "application/json", changes.dump());
    if (response.error.empty() && response.status == 404) {
        not_found = true;
        return result;
    }
    if (!response.error.empty() || response.status < 200 || response.status >= 300) {
        result.error = http_failure("Writing config", response);
        return result;
    }

    result.ok = true;
    return result;
}

MajesticClient::Result MajesticClient::write_config_legacy(const nlohmann::json &changes) {
    Result result;

    // The CGI maps every '_' in a field name to '.', so keys containing '_' cannot be addressed.
    std::string form = "action=update";
    std::vector<std::string> path;
    std::vector<std::string> bad_keys;
    for_each_leaf(changes, path, [&](const std::vector<std::string> &keys, const nlohmann::json &value) {
        for (const auto &key : keys) {
            if (key.find('_') != std::string::npos) {
                bad_keys.push_back(join(keys, "."));
                return;
            }
        }
        form += "&" + url_encode("_" + join(keys, "_")) + "=" + url_encode(legacy_value(value));
    });
    if (!bad_keys.empty()) {
        result.error = "Writing config: legacy API cannot write keys with '_': " + join(bad_keys, ", ");
        return result;
    }

    // The CGI redirects on success and failure alike, so only transport and auth errors are visible here.
    auto is_failure = [](const HttpResponse &response) {
        return !response.error.empty() || response.status == 401 || response.status == 404 || response.status >= 500;
    };

    auto response =
        http_request(options_, "POST", "/cgi-bin/mj-settings.cgi", "application/x-www-form-urlencoded", form);
    if (is_failure(response)) {
        result.error = http_failure("Writing config (legacy)", response);
        return result;
    }

    response = http_request(options_,
                            "POST",
                            "/cgi-bin/mj-settings.cgi",
                            "application/x-www-form-urlencoded",
                            "action=restart");
    if (is_failure(response)) {
        result.error = http_failure("Restarting Majestic (legacy)", response);
        return result;
    }

    // Majestic reloads after the restart. Retry the read until it answers.
    Result read;
    for (int attempt = 0; attempt < options_.verify_attempts; attempt++) {
        if (attempt > 0) {
            std::this_thread::sleep_for(options_.verify_interval);
        }
        read = read_config();
        if (read.ok) {
            break;
        }
    }
    if (!read.ok) {
        result.error = "Verifying config (legacy): " + read.error;
        return result;
    }

    for_each_leaf(changes, path, [&](const std::vector<std::string> &keys, const nlohmann::json &value) {
        const nlohmann::json *node = &read.config;
        for (const auto &key : keys) {
            if (!node->is_object() || !node->contains(key)) {
                node = nullptr;
                break;
            }
            node = &(*node)[key];
        }

        bool matches = value.is_null() ? (node == nullptr || node->is_null())
                                       : (node != nullptr && legacy_value(*node) == legacy_value(value));
        if (!matches) {
            result.mismatched_keys.push_back(join(keys, "."));
        }
    });

    result.config = std::move(read.config);
    if (!result.mismatched_keys.empty()) {
        result.error = "Writing config (legacy): not applied: " + join(result.mismatched_keys, ", ");
        return result;
    }

    result.ok = true;
    return result;
}
