#include <windows.h>
#include <wincrypt.h>

#include "settings.h"
#include "runtime-config.h"

#include <algorithm>
#include <cstring>
#include <filesystem>

namespace saol {
namespace {

constexpr auto appKey = L"Software\\CoreMP";
constexpr auto formerKey = L"Software\\SA-OL";
constexpr auto officialKey = L"Software\\SAMP";
constexpr auto personalizeKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";
constexpr const wchar_t* themeNames[]{L"Dark", L"Light", L"System"};

std::wstring widenAscii(std::string_view value)
{
    return {value.begin(), value.end()};
}

std::wstring serverKey(Address address, const wchar_t* root = appKey)
{
    return std::wstring(root) + L"\\Servers\\" + widenAscii(address.str());
}

std::optional<std::vector<BYTE>> readValue(const wchar_t* key, const wchar_t* name, DWORD type,
                                           const wchar_t* fallback = nullptr)
{
    DWORD size = 0;
    auto status = RegGetValueW(HKEY_CURRENT_USER, key, name, type, nullptr, nullptr, &size);
    if ((status == ERROR_FILE_NOT_FOUND || status == ERROR_PATH_NOT_FOUND) && fallback) {
        key = fallback;
        status = RegGetValueW(HKEY_CURRENT_USER, key, name, type, nullptr, nullptr, &size);
    }
    if (status != ERROR_SUCCESS || size > 256 * 1024)
        return std::nullopt;
    std::vector<BYTE> bytes(size);
    if (RegGetValueW(HKEY_CURRENT_USER, key, name, type, nullptr, bytes.data(), &size) != ERROR_SUCCESS)
        return std::nullopt;
    bytes.resize(size);
    return bytes;
}

bool writeValue(const wchar_t* path, const wchar_t* name, DWORD type, const void* data, DWORD size)
{
    return RegSetKeyValueW(HKEY_CURRENT_USER, path, name, type, data, size) == ERROR_SUCCESS;
}

std::optional<std::wstring> readString(const wchar_t* key, const wchar_t* name, const wchar_t* fallback = nullptr)
{
    const auto value = readValue(key, name, RRF_RT_REG_SZ, fallback);
    if (!value || value->size() < sizeof(wchar_t) || value->size() % sizeof(wchar_t))
        return std::nullopt;
    std::wstring result(value->size() / sizeof(wchar_t), L'\0');
    std::memcpy(result.data(), value->data(), value->size());
    if (const auto end = result.find(L'\0'); end != std::wstring::npos)
        result.resize(end);
    return result;
}

bool writeString(const wchar_t* key, const wchar_t* name, const std::wstring& text)
{
    return writeValue(key, name, REG_SZ, text.c_str(),
                      static_cast<DWORD>((text.size() + 1) * sizeof(wchar_t)));
}

std::optional<Version> readVersion(const wchar_t* key, const wchar_t* fallback)
{
    const auto version = readString(key, L"Version", fallback);
    if (version == L"R3")
        return Version::R3;
    if (version == L"R5")
        return Version::R5;
    if (version == L"DL")
        return Version::DL;
    return std::nullopt;
}

std::vector<Address> readList(const wchar_t* name)
{
    const auto value = readValue(appKey, name, RRF_RT_REG_MULTI_SZ, formerKey);
    if (!value || value->size() % sizeof(wchar_t))
        return {};
    std::wstring list(value->size() / sizeof(wchar_t), L'\0');
    if (!list.empty())
        std::memcpy(list.data(), value->data(), value->size());
    std::vector<Address> result;
    for (size_t start = 0; start < list.size();) {
        const size_t end = list.find(L'\0', start);
        if (end == std::wstring::npos || end == start)
            break;
        const auto entry = list.substr(start, end - start);
        if (std::all_of(entry.begin(), entry.end(), [](wchar_t c) { return c < 128; })) {
            if (auto address = parseAddress(std::string(entry.begin(), entry.end()));
                address && std::find(result.begin(), result.end(), *address) == result.end())
                result.push_back(*address);
        }
        start = end + 1;
    }
    return result;
}

bool writeList(const wchar_t* name, const std::vector<Address>& addresses)
{
    std::wstring entries;
    for (const auto address : addresses) {
        entries += widenAscii(address.str());
        entries += L'\0';
    }
    if (entries.empty())
        entries += L'\0';
    return writeValue(appKey, name, REG_MULTI_SZ, entries.c_str(),
                      static_cast<DWORD>((entries.size() + 1) * sizeof(wchar_t)));
}

std::wstring readPassword(const wchar_t* key, const wchar_t* fallback)
{
    auto encrypted = readValue(key, L"Password", RRF_RT_REG_BINARY, fallback);
    if (!encrypted || encrypted->empty())
        return {};
    DATA_BLOB input{static_cast<DWORD>(encrypted->size()), encrypted->data()}, output{};
    if (!CryptUnprotectData(&input, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output))
        return {};
    std::wstring password;
    if (output.cbData % sizeof(wchar_t) == 0) {
        password.resize(output.cbData / sizeof(wchar_t));
        if (!password.empty())
            std::memcpy(password.data(), output.pbData, output.cbData);
    }
    SecureZeroMemory(output.pbData, output.cbData);
    LocalFree(output.pbData);
    return password;
}

bool writePassword(const wchar_t* key, const std::wstring& password)
{
    if (password.empty())
        return writeValue(key, L"Password", REG_BINARY, nullptr, 0);
    DATA_BLOB input{static_cast<DWORD>(password.size() * sizeof(wchar_t)),
                    reinterpret_cast<BYTE*>(const_cast<wchar_t*>(password.data()))};
    DATA_BLOB output{};
    if (!CryptProtectData(&input, L"Core Multiplayer server password", nullptr, nullptr, nullptr,
                          CRYPTPROTECT_UI_FORBIDDEN, &output))
        return false;
    const bool saved = writeValue(key, L"Password", REG_BINARY, output.pbData, output.cbData);
    LocalFree(output.pbData);
    return saved;
}

}

Settings loadSettings()
{
    Settings settings;
    const auto ownName = readString(appKey, L"PlayerName", formerKey);
    settings.nickname = ownName ? *ownName : readString(officialKey, L"PlayerName").value_or(L"Player");
    const auto ownPath = readString(appKey, L"gta_sa_exe", formerKey);
    const auto executable = ownPath ? *ownPath : readString(officialKey, L"gta_sa_exe").value_or(L"");
    settings.gtaFolder = std::filesystem::path(executable).parent_path().wstring();
    settings.manifestUrl = readString(appKey, L"ClientManifestUrl").value_or(COREMP_CLIENT_MANIFEST_URL);
    settings.version = readVersion(appKey, formerKey).value_or(settings.version);
    DWORD splash = 1, size = sizeof(splash);
    if (RegGetValueW(HKEY_CURRENT_USER, appKey, L"SplashBranding", RRF_RT_REG_DWORD,
                     nullptr, &splash, &size) == ERROR_SUCCESS)
        settings.splashBranding = splash != 0;
    DWORD chat = 0;
    size = sizeof(chat);
    if (RegGetValueW(HKEY_CURRENT_USER, appKey, L"ChatSettings", RRF_RT_REG_DWORD,
                     nullptr, &chat, &size) == ERROR_SUCCESS)
        settings.chat = ChatSettings::unpack(chat);
    if (const auto theme = readString(appKey, L"Theme")) {
        if (*theme == themeNames[0])
            settings.theme = Theme::Dark;
        else if (*theme == themeNames[1])
            settings.theme = Theme::Light;
        else if (*theme == themeNames[2])
            settings.theme = Theme::System;
    }
    settings.favorites = readList(L"Favorites");
    settings.recent = readList(L"Recent");
    return settings;
}

bool saveSettings(const Settings& settings)
{
    const auto executable = settings.gtaFolder.empty() ? L"" :
        (std::filesystem::path(settings.gtaFolder) / L"gta_sa.exe").wstring();
    bool saved = writeString(appKey, L"PlayerName", settings.nickname);
    saved &= writeString(officialKey, L"PlayerName", settings.nickname);
    saved &= writeString(appKey, L"gta_sa_exe", executable);
    saved &= writeString(officialKey, L"gta_sa_exe", executable);
    saved &= writeString(appKey, L"Version", widenAscii(versionId(settings.version)));
    return saved;
}

bool saveFavorites(const std::vector<Address>& favorites) { return writeList(L"Favorites", favorites); }
bool saveRecent(const std::vector<Address>& recent) { return writeList(L"Recent", recent); }

bool saveManifestUrl(const std::wstring& url) { return writeString(appKey, L"ClientManifestUrl", url); }

bool saveTheme(Theme theme) { return writeString(appKey, L"Theme", themeNames[static_cast<int>(theme)]); }

bool saveSplashBranding(bool enabled)
{
    const DWORD value = enabled ? 1 : 0;
    return writeValue(appKey, L"SplashBranding", REG_DWORD, &value, sizeof(value));
}

bool saveChatSettings(ChatSettings chat)
{
    const DWORD value = chat.packed();
    return writeValue(appKey, L"ChatSettings", REG_DWORD, &value, sizeof(value));
}

bool windowsUsesLightTheme()
{
    DWORD value = 0, size = sizeof(value);
    return RegGetValueW(HKEY_CURRENT_USER, personalizeKey, L"AppsUseLightTheme", RRF_RT_REG_DWORD,
                        nullptr, &value, &size) == ERROR_SUCCESS && value != 0;
}

ServerSettings loadServerSettings(Address address)
{
    const auto key = serverKey(address);
    const auto former = serverKey(address, formerKey);
    return {readVersion(key.c_str(), former.c_str()), readPassword(key.c_str(), former.c_str())};
}

bool saveServerSettings(Address address, const ServerSettings& settings)
{
    const auto key = serverKey(address);
    if (!writePassword(key.c_str(), settings.password))
        return false;
    return writeString(key.c_str(), L"Version", settings.version ? widenAscii(versionId(*settings.version)) : L"");
}

}
