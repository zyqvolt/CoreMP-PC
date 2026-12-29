#pragma once

#include "settings.h"

#ifdef _WIN32
#include <filesystem>
#include <functional>
#endif

namespace saol {

bool legacyToken(std::string_view value, size_t maximum);
std::string gameArguments(Address address, std::string_view nickname, std::string_view password);
#ifdef _WIN32
constexpr std::wstring_view gtaWriteAccess = L"Windows requires administrator rights to update this GTA folder.";
bool completeClient(const std::filesystem::path& directory, Version version = Version::R3);
bool clientInstalled(Version version);
std::wstring editInstalledClients(const std::function<void(const std::filesystem::path&)>& edit);
std::wstring clientStatus(std::wstring_view folder);
std::wstring switchGameClient(Version version, std::wstring_view folder);
std::wstring removeInstalledClient(std::wstring_view folder);
std::wstring launchGame(Address address, Version version, std::wstring_view folder,
                        std::wstring_view nickname, std::wstring_view password);
#endif

}
