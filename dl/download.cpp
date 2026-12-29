#include "download.h"
#include "rpc.h"
#include "../launcher/http.h"

#include <cstdio>
#include <optional>

namespace coremp {
namespace {

struct File {
    HANDLE handle;
    ~File() { if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle); }
};

int systemError(ModelDownload& download, int code)
{
    download.detail = GetLastError();
    return code;
}

std::optional<std::wstring> artworkProxy()
{
    wchar_t text[261]{};
    DWORD bytes = sizeof(text);
    const auto result = RegGetValueW(HKEY_CURRENT_USER, L"Software\\SAMP", L"artwork_proxy",
                                     RRF_RT_REG_SZ, nullptr, text, &bytes);
    if (result == ERROR_FILE_NOT_FOUND || (result == ERROR_SUCCESS && !*text))
        return std::wstring();
    if (result != ERROR_SUCCESS)
        return std::nullopt;
    std::wstring url = text;
    if (url.find(L"://") == std::wstring::npos)
        url.insert(0, L"http://");
    const auto proxy = saol::parseHttpUrl(url);
    if (proxy.host.empty() || proxy.secure || proxy.path != L"/")
        return std::nullopt;
    return proxy.host + L":" + std::to_wstring(proxy.port);
}

int transfer(ModelDownload& download)
{
    const auto url = saol::parseHttpUrl(download.url);
    if (url.host.empty())
        return invalidUrl;

    const auto proxy = artworkProxy();
    if (!proxy)
        return invalidProxy;
    const bool direct = proxy->empty();
    saol::HttpHandle session(WinHttpOpen(L"SAMP/0.3", direct ? WINHTTP_ACCESS_TYPE_NO_PROXY : WINHTTP_ACCESS_TYPE_NAMED_PROXY,
                                         direct ? WINHTTP_NO_PROXY_NAME : proxy->c_str(), WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session.get || !WinHttpSetTimeouts(session.get, 5000, 5000, 8000, 10000))
        return systemError(download, httpFailed);
    DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
    if (!WinHttpSetOption(session.get, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols))) {
        protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
        if (!WinHttpSetOption(session.get, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols)) && url.secure)
            return systemError(download, httpFailed);
    }

    saol::HttpHandle connection(WinHttpConnect(session.get, url.host.c_str(), url.port, 0));
    if (!connection.get)
        return systemError(download, httpFailed);
    saol::HttpHandle request(WinHttpOpenRequest(connection.get, L"GET", url.path.c_str(), nullptr,
                                              WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                              url.secure ? WINHTTP_FLAG_SECURE : 0));
    DWORD disabled = WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION;
    DWORD redirects = 5;
    DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    if (!request.get ||
        !WinHttpSetOption(request.get, WINHTTP_OPTION_DISABLE_FEATURE, &disabled, sizeof(disabled)) ||
        !WinHttpSetOption(request.get, WINHTTP_OPTION_MAX_HTTP_AUTOMATIC_REDIRECTS, &redirects, sizeof(redirects)) ||
        !WinHttpSetOption(request.get, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy)) ||
        !WinHttpSendRequest(request.get, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.get, nullptr))
        return systemError(download, httpFailed);

    DWORD status = 0, statusSize = sizeof(status);
    if (!WinHttpQueryHeaders(request.get, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX))
        return systemError(download, httpFailed);
    if (status != 200) {
        download.detail = status;
        return httpStatus;
    }

    File file{CreateFileA(download.path, GENERIC_WRITE, 0, nullptr, TRUNCATE_EXISTING,
                          FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr)};
    if (file.handle == INVALID_HANDLE_VALUE)
        return systemError(download, cacheFailed);
    std::array<char, 32768> buffer;
    DWORD received = 0;
    const auto deadline = GetTickCount64() + 120000;
    while (!download.cancelled.load()) {
        DWORD size = 0, written = 0;
        if (GetTickCount64() >= deadline) {
            download.detail = ERROR_TIMEOUT;
            return httpFailed;
        }
        if (!WinHttpReadData(request.get, buffer.data(), static_cast<DWORD>(buffer.size()), &size))
            return systemError(download, httpFailed);
        if (!size)
            return received == download.total ? 0 : wrongSize;
        if (size > download.total - received)
            return wrongSize;
        if (!WriteFile(file.handle, buffer.data(), size, &written, nullptr))
            return systemError(download, cacheFailed);
        if (written != size) {
            download.detail = ERROR_WRITE_FAULT;
            return cacheFailed;
        }
        received += written;
        download.crc = saol::dl::modelCrc(download.crc, std::string_view(buffer.data(), written));
        download.received.store(received);
    }
    return downloadCancelled;
}

DWORD WINAPI downloadModel(void* argument)
{
    std::unique_ptr<std::shared_ptr<ModelDownload>> job(static_cast<std::shared_ptr<ModelDownload>*>(argument));
    auto& download = **job;
    try {
        if (!download.cancelled.load())
            download.error = transfer(download);
    } catch (...) {
        download.error = httpFailed;
        download.detail = ERROR_NOT_ENOUGH_MEMORY;
    }
    download.done.store(true);
    return 0;
}

}

ModelDownload::~ModelDownload()
{
    if (path[0])
        DeleteFileA(path);
}

std::shared_ptr<ModelDownload> startModelDownload(const char* url, const char* cache, DWORD size)
{
    auto download = std::make_shared<ModelDownload>();
    download->total = size;
    wchar_t wide[256];
    int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, url, -1, wide, std::size(wide));
    if (!length)
        length = MultiByteToWideChar(CP_ACP, 0, url, -1, wide, std::size(wide));
    if (!length) {
        download->error = invalidUrl;
    } else {
        download->url.assign(wide, length - 1);
        if (!GetTempFileNameA(cache, "cmp", 0, download->path)) {
            download->detail = GetLastError();
            download->path[0] = 0;
            download->error = cacheFailed;
        } else {
            auto* job = new std::shared_ptr<ModelDownload>(download);
            if (QueueUserWorkItem(downloadModel, job, WT_EXECUTELONGFUNCTION))
                return download;
            download->detail = GetLastError();
            delete job;
            download->error = httpFailed;
        }
    }
    download->done.store(true);
    return download;
}

void logModelError(BYTE type, DWORD hash, int code, DWORD detail)
{
    wchar_t path[MAX_PATH];
    const DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", path, std::size(path));
    constexpr wchar_t name[] = L"\\CoreMP\\dl.log";
    if (!length || length + std::size(name) > std::size(path))
        return;
    std::memcpy(path + length, name, sizeof(name));
    File file{CreateFileW(path, FILE_APPEND_DATA | FILE_READ_ATTRIBUTES, FILE_SHARE_READ, nullptr,
                          OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr)};
    if (file.handle == INVALID_HANDLE_VALUE)
        return;
    LARGE_INTEGER size;
    if (!GetFileSizeEx(file.handle, &size) || size.QuadPart >= 64 * 1024)
        return;
    char line[96];
    const int bytes = std::snprintf(line, sizeof(line), "0x%08lX %s: model download error %d (%lu)\r\n",
                                    hash, type == 1 ? "DFF" : "TXD", code, detail);
    DWORD written;
    if (bytes > 0 && bytes < static_cast<int>(sizeof(line)))
        WriteFile(file.handle, line, bytes, &written, nullptr);
}

}
