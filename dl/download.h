#pragma once

#include <windows.h>

#include <atomic>
#include <memory>
#include <string>

namespace coremp {

enum ModelDownloadError {
    wrongSize = 100,
    wrongChecksum = 101,
    invalidModel = 102,
    invalidTexture = 103,
    refused = 6001,
    replyTimedOut = 7001,
    invalidUrl = 7002,
    httpFailed = 7003,
    cacheFailed = 7004,
    httpStatus = 7005,
    downloadCancelled = 7006,
    modelChanged = 7007,
    invalidProxy = 7008
};

struct ModelDownload {
    std::wstring url;
    char path[MAX_PATH]{};
    DWORD total = 0;
    DWORD crc = 0;
    std::atomic<DWORD> received{0};
    std::atomic<bool> cancelled{false};
    std::atomic<bool> done{false};
    int error = 0;
    DWORD detail = 0;

    ~ModelDownload();
};

std::shared_ptr<ModelDownload> startModelDownload(const char* url, const char* cache, DWORD size);
void logModelError(BYTE type, DWORD hash, int code, DWORD detail = 0);

}
