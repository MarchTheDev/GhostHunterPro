// Small synchronous HTTPS GET client on WinHTTP (replaces urllib.request).
#pragma once

#include <stdexcept>
#include <string>
#include <vector>

#include "util.hpp"

#include <winhttp.h>

#pragma comment(lib, "winhttp.lib")

namespace http {

struct HttpError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

class Handle {
public:
    explicit Handle(HINTERNET h = nullptr) : h_(h) {}
    ~Handle() { if (h_) WinHttpCloseHandle(h_); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    HINTERNET get() const { return h_; }
    explicit operator bool() const { return h_ != nullptr; }

private:
    HINTERNET h_;
};

inline HINTERNET session() {
    static HINTERNET s = [] {
        HINTERNET h = WinHttpOpen(L"GhostHunterPro", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (!h) h = WinHttpOpen(L"GhostHunterPro", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (h) {
            DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
            WinHttpSetOption(h, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof protocols);
            DWORD decompress = WINHTTP_DECOMPRESSION_FLAG_ALL;
            WinHttpSetOption(h, WINHTTP_OPTION_DECOMPRESSION, &decompress, sizeof decompress);
        }
        return h;
    }();
    return s;
}

// GET url. Throws HttpError on network failure or non-2xx status (like urlopen).
// timeout_seconds applies to connect/send/receive individually, as in urllib.
inline std::string get(const std::string& url, double timeout_seconds,
                       const std::vector<std::pair<std::string, std::string>>& headers = {},
                       size_t max_bytes = 512u * 1024u * 1024u) {
    if (!session()) throw HttpError("WinHTTP unavailable");
    std::wstring wurl = util::widen(url);
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof uc;
    wchar_t host[512], path[8192];
    uc.lpszHostName = host;
    uc.dwHostNameLength = 512;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 8192;
    wchar_t extra[8192];
    uc.lpszExtraInfo = extra;
    uc.dwExtraInfoLength = 8192;
    if (!WinHttpCrackUrl(wurl.c_str(), 0, 0, &uc)) throw HttpError("Invalid URL: " + url);
    std::wstring full_path = std::wstring(path, uc.dwUrlPathLength) + std::wstring(extra, uc.dwExtraInfoLength);
    if (full_path.empty()) full_path = L"/";

    Handle connect(WinHttpConnect(session(), std::wstring(host, uc.dwHostNameLength).c_str(), uc.nPort, 0));
    if (!connect) throw HttpError("Connection failed: " + util::last_error_message());
    DWORD flags = uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0;
    Handle request(WinHttpOpenRequest(connect.get(), L"GET", full_path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags));
    if (!request) throw HttpError("Request failed: " + util::last_error_message());

    int ms = timeout_seconds <= 0 ? 1 : static_cast<int>(timeout_seconds * 1000);
    WinHttpSetTimeouts(request.get(), ms, ms, ms, ms);

    std::wstring header_block;
    bool has_ua = false;
    for (auto& [k, v] : headers) {
        if (util::lower(k) == "user-agent") has_ua = true;
        header_block += util::widen(k + ": " + v + "\r\n");
    }
    if (!has_ua) header_block += L"User-Agent: Python-urllib/3.13\r\n";

    if (!WinHttpSendRequest(request.get(), header_block.c_str(), static_cast<DWORD>(-1L), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.get(), nullptr))
        throw HttpError("Request failed: " + util::last_error_message());

    DWORD status = 0, status_size = sizeof status;
    WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_size,
                        WINHTTP_NO_HEADER_INDEX);
    if (status < 200 || status >= 300) throw HttpError("HTTP Error " + std::to_string(status));

    std::string body;
    while (true) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(request.get(), &avail)) throw HttpError("Read failed: " + util::last_error_message());
        if (avail == 0) break;
        size_t old = body.size();
        body.resize(old + avail);
        DWORD read = 0;
        if (!WinHttpReadData(request.get(), body.data() + old, avail, &read)) throw HttpError("Read failed: " + util::last_error_message());
        body.resize(old + read);
        if (body.size() > max_bytes) throw HttpError("Response too large");
    }
    return body;
}

inline Value get_json(const std::string& url, double timeout_seconds, const std::vector<std::pair<std::string, std::string>>& headers = {}) {
    return json::parse(get(url, timeout_seconds, headers));
}

}  // namespace http
