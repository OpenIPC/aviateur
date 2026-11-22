// Tests MajesticClient against a fake Majestic HTTP server on loopback.

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <functional>
#include <iostream>
#include <map>
#include <mutex>
#include <set>
#include <thread>

#include "majestic/majestic_client.h"

namespace {

int failures = 0;

#define CHECK(cond)                                                                \
    do {                                                                           \
        if (!(cond)) {                                                             \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #cond "\n"; \
            failures++;                                                            \
        }                                                                          \
    } while (0)

struct Request {
    std::string method;
    std::string path;
    std::map<std::string, std::string> headers;
    std::string body;
};

struct Response {
    int status = 200;
    std::string body;
    bool chunked = false;
};

/// Serves one request per connection on 127.0.0.1 and records every request.
class FakeServer {
public:
    explicit FakeServer(std::function<Response(const Request &)> handler) : handler_(std::move(handler)) {
        fd_ = socket(AF_INET, SOCK_STREAM, 0);
        int one = 1;
        setsockopt(fd_, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = 0;
        bind(fd_, reinterpret_cast<sockaddr *>(&addr), sizeof(addr));
        socklen_t len = sizeof(addr);
        getsockname(fd_, reinterpret_cast<sockaddr *>(&addr), &len);
        port_ = ntohs(addr.sin_port);
        listen(fd_, 8);
        thread_ = std::thread([this] { run(); });
    }

    ~FakeServer() {
        stop_ = true;
        shutdown(fd_, SHUT_RDWR);
        close(fd_);
        thread_.join();
    }

    uint16_t port() const {
        return port_;
    }

    std::vector<Request> requests() {
        std::lock_guard lock(mutex_);
        return requests_;
    }

private:
    void run() {
        while (!stop_) {
            int client = accept(fd_, nullptr, nullptr);
            if (client < 0) {
                continue;
            }
            serve(client);
            close(client);
        }
    }

    void serve(int client) {
        std::string raw;
        char buf[4096];
        size_t header_end;
        while ((header_end = raw.find("\r\n\r\n")) == std::string::npos) {
            auto n = recv(client, buf, sizeof(buf), 0);
            if (n <= 0) {
                return;
            }
            raw.append(buf, n);
        }

        Request req;
        size_t sp1 = raw.find(' ');
        size_t sp2 = raw.find(' ', sp1 + 1);
        req.method = raw.substr(0, sp1);
        req.path = raw.substr(sp1 + 1, sp2 - sp1 - 1);
        size_t line_start = raw.find("\r\n") + 2;
        while (line_start < header_end) {
            size_t line_end = raw.find("\r\n", line_start);
            std::string line = raw.substr(line_start, line_end - line_start);
            size_t colon = line.find(':');
            req.headers[line.substr(0, colon)] = line.substr(colon + 2);
            line_start = line_end + 2;
        }

        size_t content_length = req.headers.count("Content-Length") ? std::stoul(req.headers["Content-Length"]) : 0;
        req.body = raw.substr(header_end + 4);
        while (req.body.size() < content_length) {
            auto n = recv(client, buf, sizeof(buf), 0);
            if (n <= 0) {
                break;
            }
            req.body.append(buf, n);
        }

        Response resp = handler_(req);
        {
            std::lock_guard lock(mutex_);
            requests_.push_back(req);
        }

        std::string out = "HTTP/1.1 " + std::to_string(resp.status) + " X\r\nConnection: close\r\n";
        if (resp.status == 302) {
            out += "Location: /\r\n";
        }
        if (resp.chunked) {
            // Split the body into two chunks to exercise the decoder.
            size_t half = resp.body.size() / 2;
            char size1[16], size2[16];
            snprintf(size1, sizeof(size1), "%zx", half);
            snprintf(size2, sizeof(size2), "%zx", resp.body.size() - half);
            out += "Transfer-Encoding: chunked\r\n\r\n";
            out += std::string(size1) + "\r\n" + resp.body.substr(0, half) + "\r\n";
            out += std::string(size2) + "\r\n" + resp.body.substr(half) + "\r\n0\r\n\r\n";
        } else {
            out += "Content-Length: " + std::to_string(resp.body.size()) + "\r\n\r\n" + resp.body;
        }
        send(client, out.data(), out.size(), 0);
    }

    std::function<Response(const Request &)> handler_;
    int fd_ = -1;
    uint16_t port_ = 0;
    std::atomic<bool> stop_ = false;
    std::thread thread_;
    std::mutex mutex_;
    std::vector<Request> requests_;
};

std::map<std::string, std::string> parse_form(const std::string &body) {
    std::map<std::string, std::string> fields;
    size_t pos = 0;
    while (pos <= body.size()) {
        size_t amp = body.find('&', pos);
        std::string pair = body.substr(pos, amp == std::string::npos ? std::string::npos : amp - pos);
        size_t eq = pair.find('=');
        std::string value = pair.substr(eq + 1);
        std::string decoded;
        for (size_t i = 0; i < value.size(); i++) {
            if (value[i] == '%' && i + 2 < value.size()) {
                decoded += char(std::stoi(value.substr(i + 1, 2), nullptr, 16));
                i += 2;
            } else {
                decoded += value[i];
            }
        }
        fields[pair.substr(0, eq)] = decoded;
        if (amp == std::string::npos) {
            break;
        }
        pos = amp + 1;
    }
    return fields;
}

MajesticClient::Options options_for(const FakeServer &server) {
    MajesticClient::Options options;
    options.host = "127.0.0.1";
    options.port = server.port();
    options.timeout = std::chrono::milliseconds(2000);
    options.verify_interval = std::chrono::milliseconds(10);
    return options;
}

const nlohmann::json INITIAL_CONFIG = {
    {"video0", {{"codec", "h265"}, {"bitrate", 12000}, {"fps", 60}}},
    {"outgoing", {{"server", "udp://224.0.0.1:5600"}}},
};

/// Modern Majestic: config API present.
struct ModernDrone {
    std::mutex mutex;
    nlohmann::json config = INITIAL_CONFIG;

    Response handle(const Request &req) {
        std::lock_guard lock(mutex);
        if (req.headers.at("Authorization") != "Basic cm9vdDoxMjM0NQ==") {
            return {401, ""};
        }
        if (req.method == "GET" && req.path == "/api/v1/config.json") {
            return {200, config.dump(), true};
        }
        if (req.method == "POST" && req.path == "/api/v1/config") {
            auto patch = nlohmann::json::parse(req.body);
            if (patch["video0"].contains("bitrate") && !patch["video0"]["bitrate"].is_number()) {
                return {400, R"({"error":"video0.bitrate: expected integer"})"};
            }
            config.merge_patch(patch);
            return {200, R"({"ok":true})"};
        }
        return {404, "Not found"};
    }
};

/// Legacy Majestic: no config API, writes through mj-settings.cgi.
struct LegacyDrone {
    std::mutex mutex;
    nlohmann::json config = INITIAL_CONFIG;
    nlohmann::json pending;
    std::set<std::string> ignored_fields;
    int failed_reads_after_restart = 0;

    Response handle(const Request &req) {
        std::lock_guard lock(mutex);
        if (req.method == "GET" && req.path == "/api/v1/config.json") {
            if (failed_reads_after_restart > 0) {
                failed_reads_after_restart--;
                return {503, ""};
            }
            return {200, config.dump()};
        }
        if (req.method == "POST" && req.path == "/cgi-bin/mj-settings.cgi") {
            auto fields = parse_form(req.body);
            if (fields["action"] == "update") {
                for (const auto &[name, value] : fields) {
                    if (name == "action" || ignored_fields.count(name)) {
                        continue;
                    }
                    // _a_b -> /a/b, as yaml-cli writes it: untyped.
                    std::string pointer = name;
                    std::replace(pointer.begin(), pointer.end(), '_', '/');
                    if (value.empty()) {
                        config[nlohmann::json::json_pointer(pointer).parent_pointer()].erase(
                            nlohmann::json::json_pointer(pointer).back());
                    } else {
                        config[nlohmann::json::json_pointer(pointer)] = value;
                    }
                }
            }
            return {302, ""};
        }
        return {404, "Not found"};
    }
};

void test_read_config() {
    ModernDrone drone;
    FakeServer server([&](const Request &req) { return drone.handle(req); });
    MajesticClient client(options_for(server));

    auto result = client.read_config();
    CHECK(result.ok);
    CHECK(result.config == INITIAL_CONFIG);

    auto requests = server.requests();
    CHECK(requests.size() == 1);
    CHECK(requests[0].headers["Authorization"] == "Basic cm9vdDoxMjM0NQ==");
}

void test_read_config_auth_failure() {
    ModernDrone drone;
    FakeServer server([&](const Request &req) { return drone.handle(req); });
    auto options = options_for(server);
    options.password = "wrong";
    MajesticClient client(options);

    auto result = client.read_config();
    CHECK(!result.ok);
    CHECK(result.error.find("authentication failed") != std::string::npos);
}

void test_api_write() {
    ModernDrone drone;
    FakeServer server([&](const Request &req) { return drone.handle(req); });
    MajesticClient client(options_for(server));

    auto result = client.write_config({{"video0", {{"bitrate", 8000}, {"fps", 90}}}});
    CHECK(result.ok);
    CHECK(!client.is_legacy());
    CHECK(drone.config["video0"]["bitrate"] == 8000);
    CHECK(drone.config["video0"]["fps"] == 90);

    auto requests = server.requests();
    CHECK(requests.size() == 1);
    CHECK(requests[0].method == "POST");
    CHECK(requests[0].path == "/api/v1/config");
    CHECK(requests[0].headers["Content-Type"] == "application/json");
    CHECK(nlohmann::json::parse(requests[0].body) == (nlohmann::json{{"video0", {{"bitrate", 8000}, {"fps", 90}}}}));
}

void test_api_write_rejected() {
    ModernDrone drone;
    FakeServer server([&](const Request &req) { return drone.handle(req); });
    MajesticClient client(options_for(server));

    auto result = client.write_config({{"video0", {{"bitrate", "fast"}}}});
    CHECK(!result.ok);
    CHECK(!client.is_legacy());
    CHECK(result.error.find("HTTP 400") != std::string::npos);
    CHECK(result.error.find("expected integer") != std::string::npos);
}

void test_legacy_write() {
    LegacyDrone drone;
    drone.failed_reads_after_restart = 2;
    FakeServer server([&](const Request &req) { return drone.handle(req); });
    MajesticClient client(options_for(server));

    auto result = client.write_config({{"video0", {{"bitrate", 8000}}}, {"outgoing", {{"server", "udp://192.168.0.10:5600"}}}});
    CHECK(result.ok);
    CHECK(result.mismatched_keys.empty());
    CHECK(client.is_legacy());
    CHECK(result.config["outgoing"]["server"] == "udp://192.168.0.10:5600");

    auto requests = server.requests();
    CHECK(requests.size() == 6);
    CHECK(requests[0].path == "/api/v1/config");
    CHECK(requests[1].path == "/cgi-bin/mj-settings.cgi");
    CHECK(requests[1].headers["Content-Type"] == "application/x-www-form-urlencoded");
    auto fields = parse_form(requests[1].body);
    CHECK(fields["action"] == "update");
    CHECK(fields["_video0_bitrate"] == "8000");
    CHECK(fields["_outgoing_server"] == "udp://192.168.0.10:5600");
    CHECK(requests[2].body == "action=restart");
    // Two failed reads while Majestic reloads, then a good one.
    CHECK(requests[3].path == "/api/v1/config.json");
    CHECK(requests[5].path == "/api/v1/config.json");

    // The legacy path sticks for the session: no second API attempt.
    result = client.write_config({{"video0", {{"fps", 90}}}});
    CHECK(result.ok);
    requests = server.requests();
    CHECK(requests.size() == 9);
    CHECK(requests[6].path == "/cgi-bin/mj-settings.cgi");
}

void test_legacy_write_mismatch() {
    LegacyDrone drone;
    drone.ignored_fields = {"_video0_fps"};
    FakeServer server([&](const Request &req) { return drone.handle(req); });
    MajesticClient client(options_for(server));

    auto result = client.write_config({{"video0", {{"bitrate", 8000}, {"fps", 90}}}});
    CHECK(!result.ok);
    CHECK(result.mismatched_keys == std::vector<std::string>{"video0.fps"});
    CHECK(result.error.find("video0.fps") != std::string::npos);
}

void test_legacy_delete() {
    LegacyDrone drone;
    FakeServer server([&](const Request &req) { return drone.handle(req); });
    MajesticClient client(options_for(server));

    auto result = client.write_config({{"video0", {{"fps", nullptr}}}});
    CHECK(result.ok);
    CHECK(!drone.config["video0"].contains("fps"));
    CHECK(parse_form(server.requests()[1].body)["_video0_fps"] == "");
}

void test_legacy_rejects_underscore_keys() {
    LegacyDrone drone;
    FakeServer server([&](const Request &req) { return drone.handle(req); });
    MajesticClient client(options_for(server));

    auto result = client.write_config({{"video0", {{"some_key", 1}}}});
    CHECK(!result.ok);
    CHECK(result.error.find("video0.some_key") != std::string::npos);
    // Only the API attempt went out. Nothing was written through the CGI.
    CHECK(server.requests().size() == 1);
}

void test_unreachable() {
    MajesticClient::Options options;
    options.host = "127.0.0.1";
    options.port = 1; // Nothing listens here.
    options.timeout = std::chrono::milliseconds(500);
    MajesticClient client(options);

    auto result = client.read_config();
    CHECK(!result.ok);
    CHECK(result.error.find("Cannot connect") != std::string::npos);
}

} // namespace

int main() {
    test_read_config();
    test_read_config_auth_failure();
    test_api_write();
    test_api_write_rejected();
    test_legacy_write();
    test_legacy_write_mismatch();
    test_legacy_delete();
    test_legacy_rejects_underscore_keys();
    test_unreachable();

    if (failures) {
        std::cerr << failures << " check(s) failed\n";
        return 1;
    }
    std::cout << "All Majestic client tests passed\n";
    return 0;
}
