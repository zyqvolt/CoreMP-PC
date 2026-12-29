#pragma once

#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <functional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace saol {

struct HttpUrl {
    std::wstring host;
    std::wstring path;
    INTERNET_PORT port = 0;
    bool secure = false;
};

inline HttpUrl parseHttpUrl(std::wstring_view link)
{
    if (link.empty() || link.size() > 2048 || link.find_first_of(L"\"<>\\") != std::wstring_view::npos ||
        std::any_of(link.begin(), link.end(), [](wchar_t c) { return c <= 0x20 || c == 0x7f; }))
        return {};
    URL_COMPONENTSW split{};
    split.dwStructSize = sizeof(split);
    split.dwSchemeLength = split.dwHostNameLength = split.dwUrlPathLength = split.dwExtraInfoLength = DWORD(-1);
    if (!WinHttpCrackUrl(link.data(), static_cast<DWORD>(link.size()), ICU_REJECT_USERPWD, &split) ||
        !split.dwHostNameLength ||
        (split.nScheme != INTERNET_SCHEME_HTTPS && split.nScheme != INTERNET_SCHEME_HTTP))
        return {};
    HttpUrl url;
    url.host.assign(split.lpszHostName, split.dwHostNameLength);
    url.path = split.dwUrlPathLength ? std::wstring(split.lpszUrlPath, split.dwUrlPathLength) : L"/";
    if (split.dwExtraInfoLength)
        url.path.append(split.lpszExtraInfo, split.dwExtraInfoLength);
    if (const auto fragment = url.path.find(L'#'); fragment != std::wstring::npos)
        url.path.resize(fragment);
    url.port = split.nPort;
    url.secure = split.nScheme == INTERNET_SCHEME_HTTPS;
    return url;
}


class HttpHandle {
public:
    explicit HttpHandle(HINTERNET handle) : get(handle) {}
    ~HttpHandle() { if (get) WinHttpCloseHandle(get); }
    HttpHandle(const HttpHandle&) = delete;
    HttpHandle& operator=(const HttpHandle&) = delete;

    HINTERNET get;
};

struct HttpRange {
    size_t offset, total;
    std::function<void()> restart;
};

template<class Cancelled, class Write>
bool readHttps(const wchar_t* host, INTERNET_PORT port, const wchar_t* path, size_t maxBytes,
               ULONGLONG timeout, Cancelled cancelled, Write write, const HttpRange* range = nullptr)
{
    if (cancelled())
        return false;
    auto handle = WinHttpOpen(L"Core Multiplayer", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                              WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    const bool legacy = !handle;
    if (legacy)
        handle = WinHttpOpen(L"Core Multiplayer", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                             WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    HttpHandle session(handle);
    if (!session.get || !WinHttpSetTimeouts(session.get, 4000, 4000, 5000, 8000))
        throw std::runtime_error("Could not start the HTTPS request.");
    if (legacy) {
        DWORD protocol = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
        if (!WinHttpSetOption(session.get, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocol, sizeof(protocol)))
            throw std::runtime_error("Could not enable TLS 1.2 for the HTTPS request.");
    }

    HttpHandle connection(WinHttpConnect(session.get, host, port, 0));
    if (!connection.get)
        throw std::runtime_error("Could not connect to the HTTPS server.");
    HttpHandle request(WinHttpOpenRequest(connection.get, L"GET", path, nullptr, WINHTTP_NO_REFERER,
                                          WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
    DWORD disabled = WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION;
    DWORD redirects = 3;
    DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    if (!request.get ||
        !WinHttpSetOption(request.get, WINHTTP_OPTION_DISABLE_FEATURE, &disabled, sizeof(disabled)) ||
        !WinHttpSetOption(request.get, WINHTTP_OPTION_MAX_HTTP_AUTOMATIC_REDIRECTS, &redirects, sizeof(redirects)) ||
        !WinHttpSetOption(request.get, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy)))
        throw std::runtime_error("Could not configure the HTTPS request.");
    if (!legacy && !range) {
        DWORD decompression = WINHTTP_DECOMPRESSION_FLAG_ALL;
        WinHttpSetOption(request.get, WINHTTP_OPTION_DECOMPRESSION, &decompression, sizeof(decompression));
    }
    const bool resume = range && range->offset;
    if (range && !WinHttpAddRequestHeaders(request.get, L"Accept-Encoding: identity", DWORD(-1), WINHTTP_ADDREQ_FLAG_ADD))
        throw std::runtime_error("Could not configure the client download.");
    if (resume) {
        const auto header = L"Range: bytes=" + std::to_wstring(range->offset) + L"-";
        if (!WinHttpAddRequestHeaders(request.get, header.c_str(), DWORD(-1), WINHTTP_ADDREQ_FLAG_ADD))
            throw std::runtime_error("Could not resume the client download.");
    }
    if (!WinHttpSendRequest(request.get, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.get, nullptr))
        throw std::runtime_error("Could not download the HTTPS resource (WinHTTP error " +
                                 std::to_string(GetLastError()) + ").");

    DWORD status = 0, statusSize = sizeof(status);
    if (!WinHttpQueryHeaders(request.get, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX))
        throw std::runtime_error("The HTTPS response had no status.");
    if (status == 206 && resume) {
        wchar_t contentRange[128]{};
        DWORD bytes = sizeof(contentRange);
        const auto expected = L"bytes " + std::to_wstring(range->offset) + L"-" +
                              std::to_wstring(range->total - 1) + L"/" + std::to_wstring(range->total);
        if (!WinHttpQueryHeaders(request.get, WINHTTP_QUERY_CONTENT_RANGE, WINHTTP_HEADER_NAME_BY_INDEX,
                                 contentRange, &bytes, WINHTTP_NO_HEADER_INDEX) || expected != contentRange)
            throw std::runtime_error("The server returned an unexpected byte range.");
        maxBytes -= range->offset;
    } else if (status != 200) {
        throw std::runtime_error("The HTTPS server returned HTTP " + std::to_string(status) + ".");
    } else if (resume) {
        range->restart();
    }

    const auto deadline = GetTickCount64() + timeout;
    size_t size = 0;
    std::array<char, 65536> buffer;
    while (!cancelled()) {
        DWORD read = 0;
        if (GetTickCount64() > deadline)
            throw std::runtime_error("The HTTPS download timed out.");
        if (!WinHttpReadData(request.get, buffer.data(), static_cast<DWORD>(buffer.size()), &read))
            throw std::runtime_error("Could not read the HTTPS response.");
        if (!read)
            return true;
        if (read > maxBytes - size)
            throw std::runtime_error("The HTTPS download exceeded its size limit.");
        size += read;
        write(buffer.data(), read, size);
    }
    return false;
}

inline std::string getHttps(const wchar_t* host, INTERNET_PORT port, const wchar_t* path,
                            size_t maxBytes, const std::atomic_bool& cancel)
{
    std::string body;
    const bool complete = readHttps(host, port, path, maxBytes, 20000,
                                    [&] { return cancel.load(); },
                                    [&](const char* data, DWORD bytes, size_t) { body.append(data, bytes); });
    return complete ? std::move(body) : std::string();
}

}
