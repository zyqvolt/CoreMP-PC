#pragma once

#include "chat-settings.h"
#include "query.h"

namespace saol {

enum class Version { R3, R5, DL };
enum class Theme { Dark, Light, System };

constexpr Version versionFiles(Version version) { return version == Version::DL ? Version::R3 : version; }
constexpr std::string_view versionId(Version version)
{
    switch (version) {
    case Version::R5: return "R5";
    case Version::DL: return "DL";
    default: return "R3";
    }
}
constexpr const wchar_t* versionFolder(Version version) { return versionFiles(version) == Version::R5 ? L"R5" : L"R3"; }
constexpr const wchar_t* versionLabel(Version version)
{
    switch (version) {
    case Version::R5: return L"0.3.7-R5";
    case Version::DL: return L"0.3.DL (CoreMP)";
    default: return L"0.3.7-R3";
    }
}
constexpr Version serverVersion(bool dl, std::optional<Version> preferred, Version fallback)
{
    return dl ? Version::DL : preferred.value_or(fallback);
}

struct Settings {
    std::wstring nickname;
    std::wstring gtaFolder;
    std::wstring manifestUrl;
    Version version = Version::R3;
    Theme theme = Theme::Dark;
    bool splashBranding = true;
    ChatSettings chat;
    std::vector<Address> favorites, recent;
};

struct ServerSettings {
    std::optional<Version> version;
    std::wstring password;
};

Settings loadSettings();
bool saveSettings(const Settings& settings);
bool saveManifestUrl(const std::wstring& url);
bool saveTheme(Theme theme);
bool saveSplashBranding(bool enabled);
bool saveChatSettings(ChatSettings chat);
bool windowsUsesLightTheme();
bool saveFavorites(const std::vector<Address>& favorites);
bool saveRecent(const std::vector<Address>& recent);
ServerSettings loadServerSettings(Address address);
bool saveServerSettings(Address address, const ServerSettings& settings);

}
