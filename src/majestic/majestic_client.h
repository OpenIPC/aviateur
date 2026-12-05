#pragma once

#include <chrono>
#include <cstdint>
#include <mutex>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

/// Talks to Majestic's HTTP API on the drone.
/// Reads go to `GET /api/v1/config.json`. Writes go to `POST /api/v1/config`.
/// A 404 on the write switches the client to the legacy `mj-settings.cgi` path for its lifetime.
/// Calls block. Run them off the UI thread.
class MajesticClient {
public:
    struct Options {
        std::string host = "192.168.0.1";
        uint16_t port = 80;
        std::string user = "root";
        std::string password = "12345";
        std::chrono::milliseconds timeout{3000};
        /// Re-read attempts after a legacy write, while Majestic reloads.
        int verify_attempts = 5;
        std::chrono::milliseconds verify_interval{500};
    };

    struct Result {
        bool ok = false;
        std::string error;
        /// Full config on a successful read.
        nlohmann::json config;
        /// Dotted keys whose re-read value differs from the written one (legacy path only).
        std::vector<std::string> mismatched_keys;
    };

    explicit MajesticClient(Options options);

    ~MajesticClient();

    Result read_config();

    /// `changes` is a nested object, e.g. `{"video0":{"bitrate":8000}}`. `null` removes a key.
    Result write_config(const nlohmann::json &changes);

    bool is_legacy() const;

private:
    Result write_config_api(const nlohmann::json &changes, bool &not_found);

    Result write_config_legacy(const nlohmann::json &changes);

    Options options_;
    bool legacy_ = false;
    mutable std::mutex mutex_;
};
