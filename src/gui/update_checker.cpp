#include "update_checker.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <nlohmann/json.hpp>
#include <vector>

#ifdef _WIN32
    #define WIN32_LEAN_AND_MEAN
    #include <windows.h>
    #include <winhttp.h>
#endif

#ifdef __APPLE__
bool fetch_https_get_mac(const std::string& url, std::string& response_body, std::string& error_message);
#endif

namespace {

std::vector<int> parse_version_parts(const std::string& version) {
    std::vector<int> parts;
    size_t i = 0;

    while (i < version.size() && std::isspace(static_cast<unsigned char>(version[i]))) {
        ++i;
    }
    if (i < version.size() && (version[i] == 'v' || version[i] == 'V')) {
        ++i;
    }

    while (i < version.size()) {
        if (!std::isdigit(static_cast<unsigned char>(version[i]))) {
            // Stop at pre-release / build metadata suffix such as "-rc1" or "+build".
            break;
        }
        int val = 0;
        while (i < version.size() && std::isdigit(static_cast<unsigned char>(version[i]))) {
            val = val * 10 + (version[i] - '0');
            ++i;
        }
        parts.push_back(val);

        if (i < version.size() && version[i] == '.') {
            ++i;
        } else {
            break;
        }
    }

    return parts;
}

#ifdef _WIN32
bool fetch_https_get_win(const std::string& url, std::string& response_body, std::string& error_message) {
    std::wstring wurl(url.begin(), url.end());

    URL_COMPONENTS url_comp{};
    url_comp.dwStructSize = sizeof(url_comp);
    wchar_t host[256] = {};
    wchar_t path[1024] = {};
    url_comp.lpszHostName = host;
    url_comp.dwHostNameLength = _countof(host);
    url_comp.lpszUrlPath = path;
    url_comp.dwUrlPathLength = _countof(path);

    if (!WinHttpCrackUrl(wurl.c_str(), static_cast<DWORD>(wurl.size()), 0, &url_comp)) {
        error_message = "Failed to parse URL";
        return false;
    }

    HINTERNET session = WinHttpOpen(L"Aviateur/1.0",
                                    WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                    WINHTTP_NO_PROXY_NAME,
                                    WINHTTP_NO_PROXY_BYPASS,
                                    0);
    if (!session) {
        error_message = "WinHttpOpen failed";
        return false;
    }

    WinHttpSetTimeouts(session, 10000, 10000, 10000, 10000);

    HINTERNET connect = WinHttpConnect(session, host, url_comp.nPort, 0);
    if (!connect) {
        WinHttpCloseHandle(session);
        error_message = "WinHttpConnect failed";
        return false;
    }

    DWORD flags = (url_comp.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET request = WinHttpOpenRequest(connect,
                                           L"GET",
                                           path,
                                           nullptr,
                                           WINHTTP_NO_REFERER,
                                           WINHTTP_DEFAULT_ACCEPT_TYPES,
                                           flags);
    if (!request) {
        WinHttpCloseHandle(connect);
        WinHttpCloseHandle(session);
        error_message = "WinHttpOpenRequest failed";
        return false;
    }

    const wchar_t* headers = L"Accept: application/vnd.github+json\r\n";
    BOOL sent = WinHttpSendRequest(request,
                                   headers,
                                   static_cast<DWORD>(-1L),
                                   WINHTTP_NO_REQUEST_DATA,
                                   0,
                                   0,
                                   0);
    if (!sent || !WinHttpReceiveResponse(request, nullptr)) {
        WinHttpCloseHandle(request);
        WinHttpCloseHandle(connect);
        WinHttpCloseHandle(session);
        error_message = "HTTP request failed";
        return false;
    }

    DWORD status_code = 0;
    DWORD status_size = sizeof(status_code);
    WinHttpQueryHeaders(request,
                        WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX,
                        &status_code,
                        &status_size,
                        WINHTTP_NO_HEADER_INDEX);

    if (status_code < 200 || status_code >= 300) {
        WinHttpCloseHandle(request);
        WinHttpCloseHandle(connect);
        WinHttpCloseHandle(session);
        error_message = "HTTP status " + std::to_string(status_code);
        return false;
    }

    response_body.clear();
    DWORD available = 0;
    while (WinHttpQueryDataAvailable(request, &available) && available > 0) {
        std::string chunk(available, '\0');
        DWORD read_bytes = 0;
        if (!WinHttpReadData(request, chunk.data(), available, &read_bytes)) {
            break;
        }
        response_body.append(chunk.data(), read_bytes);
    }

    WinHttpCloseHandle(request);
    WinHttpCloseHandle(connect);
    WinHttpCloseHandle(session);
    return !response_body.empty();
}
#endif

#if !defined(__APPLE__) && !defined(_WIN32)
bool fetch_https_get_linux(const std::string& url, std::string& response_body, std::string& error_message) {
    const std::string cmd =
        "curl -fsSL --max-time 10 -H \"Accept: application/vnd.github+json\" -H \"User-Agent: Aviateur\" \"" +
        url + "\" 2>/dev/null";
    FILE* pipe = popen(cmd.c_str(), "r");
    if (!pipe) {
        error_message = "Failed to run curl";
        return false;
    }

    response_body.clear();
    std::array<char, 4096> buffer{};
    while (fgets(buffer.data(), static_cast<int>(buffer.size()), pipe) != nullptr) {
        response_body += buffer.data();
    }

    int rc = pclose(pipe);
    if (rc != 0 || response_body.empty()) {
        error_message = "HTTP request failed";
        return false;
    }
    return true;
}
#endif

bool fetch_https_get(const std::string& url, std::string& response_body, std::string& error_message) {
#ifdef __APPLE__
    return fetch_https_get_mac(url, response_body, error_message);
#elif defined(_WIN32)
    return fetch_https_get_win(url, response_body, error_message);
#else
    return fetch_https_get_linux(url, response_body, error_message);
#endif
}

}  // namespace

bool is_newer_version(const std::string& current, const std::string& latest) {
    auto cur_parts = parse_version_parts(current);
    auto lat_parts = parse_version_parts(latest);

    if (cur_parts.empty() || lat_parts.empty()) {
        return false;
    }

    const size_t max_len = std::max(cur_parts.size(), lat_parts.size());
    for (size_t i = 0; i < max_len; ++i) {
        const int cur = i < cur_parts.size() ? cur_parts[i] : 0;
        const int lat = i < lat_parts.size() ? lat_parts[i] : 0;
        if (lat > cur) {
            return true;
        }
        if (lat < cur) {
            return false;
        }
    }

    return false;
}

UpdateCheckResult check_for_updates_sync() {
    UpdateCheckResult result;
    std::string response_body;

    if (!fetch_https_get(AVIATEUR_RELEASES_API_URL, response_body, result.error_message)) {
        return result;
    }

    auto doc = nlohmann::json::parse(response_body, nullptr, false);
    if (doc.is_discarded() || !doc.is_object()) {
        result.error_message = "Invalid JSON response";
        return result;
    }

    if (!doc.contains("tag_name") || !doc["tag_name"].is_string()) {
        result.error_message = "Missing tag_name in release response";
        return result;
    }

    result.latest_version = doc["tag_name"].get<std::string>();
    if (doc.contains("html_url") && doc["html_url"].is_string()) {
        result.release_url = doc["html_url"].get<std::string>();
    } else {
        result.release_url = AVIATEUR_RELEASES_PAGE_URL;
    }

    result.has_update = is_newer_version(AVIATEUR_VERSION_NUM, result.latest_version);
    result.success = true;
    return result;
}
