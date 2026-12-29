#pragma once

#include "settings.h"

namespace saol {

struct ClientFile {
    std::wstring path;
    std::string url, sha256;
    uint64_t size;
};

std::vector<ClientFile> parseClientManifest(std::string_view input, Version version);
std::optional<Version> officialClient(std::string_view sha256);
std::string_view unsupportedClient(std::string_view sha256);

}
