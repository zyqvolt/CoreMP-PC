#pragma once

#include "settings.h"

#include <atomic>
#include <functional>

namespace saol {

struct ClientProgress {
    std::wstring message;
    unsigned percent = 0;
};

using ClientProgressUpdate = std::function<void(ClientProgress)>;

bool validManifestUrl(std::wstring_view url);
std::wstring importClient(std::wstring_view folder, const ClientProgressUpdate& update);
std::wstring downloadClient(Version version, std::wstring url, const std::atomic_bool& cancel, const ClientProgressUpdate& update);

}
