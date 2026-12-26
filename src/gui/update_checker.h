#pragma once

#include <string>

#ifndef AVIATEUR_VERSION_STR
    #error "AVIATEUR_VERSION_STR must be defined by CMake from PROJECT_VERSION"
#endif

inline constexpr const char* AVIATEUR_VERSION_NUM = AVIATEUR_VERSION_STR;
inline constexpr const char* AVIATEUR_REPO_URL = "https://github.com/OpenIPC/aviateur";
inline constexpr const char* AVIATEUR_RELEASES_API_URL =
    "https://api.github.com/repos/OpenIPC/aviateur/releases/latest";
inline constexpr const char* AVIATEUR_RELEASES_PAGE_URL =
    "https://github.com/OpenIPC/aviateur/releases/latest";

struct UpdateCheckResult {
    bool success = false;
    bool has_update = false;
    std::string latest_version;
    std::string release_url;
    std::string error_message;
};

/// Returns true if `latest` represents a strictly newer semantic version than `current`.
bool is_newer_version(const std::string& current, const std::string& latest);

/// Performs a synchronous HTTPS request to GitHub Releases API to check for a newer release.
UpdateCheckResult check_for_updates_sync();
