#include "clients.h"

#include "browser.h"
#include "client-manifest.h"
#include "http.h"
#include "launch.h"
#include "sha256.h"
#include "support-files.h"

#include <fstream>

namespace saol {
namespace {

namespace fs = std::filesystem;

std::wstring manifestAddress(std::wstring url, Version version)
{
    if (const auto token = url.find(L"{version}"); token != std::wstring::npos)
        url.replace(token, 9, versionFolder(version));
    return url;
}

HttpUrl secureUrl(std::wstring_view address)
{
    const auto url = parseHttpUrl(address);
    if (!url.secure || url.host.empty())
        throw std::runtime_error("Use a valid HTTPS address for the client download.");
    return url;
}

fs::path setupFolder(const fs::path& root, Version version)
{
    return root / L"client-setup" / versionFolder(version);
}

void publishClient(const fs::path& stage, const fs::path& root, Version version)
{
    if (!completeClient(stage, version))
        throw std::runtime_error(version == Version::DL ? "0.3.DL requires the official SA-MP 0.3.7-R3-1 files."
                                                        : "The client files do not contain a complete 32-bit installation.");
    const auto target = root / versionFolder(version);
    const auto previous = setupFolder(root, version) / L"previous";
    if (fs::exists(target)) {
        fs::remove_all(previous);
        fs::rename(target, previous);
    }
    std::error_code error;
    fs::rename(stage, target, error);
    if (error) {
        if (fs::exists(previous) && !fs::exists(target)) {
            std::error_code restoreError;
            fs::rename(previous, target, restoreError);
        }
        throw std::runtime_error("Could not move the verified client into its installation folder.");
    }
    fs::remove_all(setupFolder(root, version), error);
}

fs::path supportSource(const fs::path& gta, const fs::path& file)
{
    const auto local = gta / file;
    if (file == L"d3dx9_25.dll" && !fs::is_regular_file(local)) {
        wchar_t system[MAX_PATH]{};
        const auto length = GetSystemDirectoryW(system, MAX_PATH);
        if (length && length < MAX_PATH)
            return fs::path(system) / file;
    }
    return local;
}

void importFile(const fs::path& source, const fs::path& target, const fs::path& relative)
{
    if (!fs::is_regular_file(source))
        throw std::runtime_error("Your SA-MP installation is missing " + utf8(relative.wstring()) + ".");
    fs::create_directories(target.parent_path());
    fs::copy_file(source, target, fs::copy_options::overwrite_existing);
    SetFileAttributesW(target.c_str(), FILE_ATTRIBUTE_NORMAL);
}

bool verified(const fs::path& path, const ClientFile& file)
{
    std::error_code error;
    if (fs::file_size(path, error) != file.size || error)
        return false;
    const auto hash = fileHash(path);
    return hash && hexDigest(*hash) == file.sha256;
}

bool downloadFile(const ClientFile& file, const fs::path& stage, const fs::path& partial,
                  const std::atomic_bool& cancel, const std::function<void(size_t)>& progress)
{
    const fs::path target = stage / file.path;
    if (verified(target, file))
        return true;
    const auto url = secureUrl(widen(file.url));
    fs::create_directories(target.parent_path());
    if (!file.size) {
        if (file.sha256 != "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855")
            throw std::runtime_error("SHA-256 verification failed for " + utf8(file.path) + ".");
        std::ofstream empty(target, std::ios::binary | std::ios::trunc);
        if (!empty)
            throw std::runtime_error("Could not save the client download.");
        return true;
    }
    const auto part = partial / (file.path + L"." + widen(file.sha256));
    auto offset = size_t{0};
    for (const auto& item : fs::directory_iterator(part.parent_path())) {
        const auto name = item.path().filename().wstring();
        const auto prefix = fs::path(file.path).filename().wstring() + L".";
        if (item.path() != part && name.compare(0, prefix.size(), prefix) == 0)
            fs::remove(item.path());
    }
    if (fs::exists(part)) {
        const auto size = fs::file_size(part);
        if (size < file.size) {
            offset = static_cast<size_t>(size);
        } else if (!verified(part, file)) {
            fs::remove(part);
        }
    }
    if (!verified(part, file)) {
        std::ofstream output(part, std::ios::binary | std::ios::app);
        if (!output)
            throw std::runtime_error("Could not open the partial client download.");
        const HttpRange range{offset, static_cast<size_t>(file.size), [&] {
            output.close();
            output.clear();
            output.open(part, std::ios::binary | std::ios::trunc);
            if (!output)
                throw std::runtime_error("Could not restart the client download.");
            offset = 0;
        }};
        progress(offset);
        const auto done = readHttps(url.host.c_str(), url.port, url.path.c_str(), static_cast<size_t>(file.size), 600000,
                                    [&] { return cancel.load(); }, [&](const char* data, DWORD size, size_t written) {
            if (!output.write(data, size))
                throw std::runtime_error("Could not save the client download.");
            progress(offset + written);
        }, &range);
        output.close();
        if (!output)
            throw std::runtime_error("Could not save the client download.");
        if (!done)
            return false;
        if (fs::file_size(part) != file.size)
            throw std::runtime_error("The client download stopped early. Retry to resume.");
        if (!verified(part, file)) {
            fs::remove(part);
            throw std::runtime_error("SHA-256 verification failed for " + utf8(file.path) + ".");
        }
    }
    if (!MoveFileExW(part.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING))
        throw std::runtime_error("Could not save the verified client file.");
    return true;
}

}

bool validManifestUrl(std::wstring_view url)
{
    const auto parsed = parseHttpUrl(manifestAddress(std::wstring(url), Version::R3));
    return url.empty() || (parsed.secure && !parsed.host.empty());
}

std::wstring importClient(std::wstring_view folder, const ClientProgressUpdate& update)
{
    const fs::path gta{folder};
    if (!gta.is_absolute() || !fs::is_regular_file(gta / L"gta_sa.exe"))
        return L"Choose your GTA San Andreas folder in Settings first.";
    return editInstalledClients([&](const fs::path& root) {
        const auto source = gta / L"samp.dll";
        if (!fs::is_regular_file(source))
            throw std::runtime_error("The GTA folder does not contain samp.dll.");
        const auto hash = fileHash(source);
        if (!hash)
            throw std::runtime_error("Could not read samp.dll from the GTA folder.");
        const auto digest = hexDigest(*hash);
        const auto version = officialClient(digest);
        if (const auto older = unsupportedClient(digest); !version && !older.empty())
            throw std::runtime_error("SA-MP " + std::string(older) + " is not supported. Install 0.3.7-R3-1 or 0.3.7-R5 first.");
        if (!version)
            throw std::runtime_error("This samp.dll is not an official 0.3.7-R3-1 or 0.3.7-R5 build.");
        if (completeClient(root / versionFolder(*version), *version == Version::R3 ? Version::DL : *version))
            throw std::runtime_error(utf8(versionLabel(*version)) + " is already installed in CoreMP.");
        const auto stage = setupFolder(root, *version) / L"import";
        fs::remove_all(stage);
        importFile(source, stage / L"samp.dll", L"samp.dll");
        for (size_t index = 0; index < std::size(supportFiles); ++index) {
            const fs::path file = supportFiles[index];
            update({L"Importing " + file.wstring(), static_cast<unsigned>(100 * (index + 1) / (std::size(supportFiles) + 1))});
            importFile(supportSource(gta, file), stage / file, file);
        }
        if (fileHash(stage / L"samp.dll") != hash)
            throw std::runtime_error("samp.dll changed during import. Close GTA and retry.");
        publishClient(stage, root, *version);
    });
}

std::wstring downloadClient(Version version, std::wstring url, const std::atomic_bool& cancel, const ClientProgressUpdate& update)
{
    if (url.empty())
        return L"Set a client manifest URL in Settings → Advanced first.";
    return editInstalledClients([&](const fs::path& root) {
        if (completeClient(root / versionFolder(version), version))
            throw std::runtime_error(utf8(versionLabel(version)) + " is already installed in CoreMP.");
        const auto address = secureUrl(manifestAddress(std::move(url), version));
        update({L"Reading the client manifest…", 0});
        const auto body = getHttps(address.host.c_str(), address.port, address.path.c_str(), 256 * 1024, cancel);
        if (cancel.load())
            return;
        const auto files = parseClientManifest(body, versionFiles(version));
        const auto directory = setupFolder(root, version);
        const auto stage = directory / L"download";
        const auto partial = directory / L"partial";
        uint64_t total = 0, saved = 0;
        for (const auto& file : files) {
            secureUrl(widen(file.url));
            total += file.size;
        }
        for (const auto& file : files) {
            if (cancel.load())
                return;
            fs::create_directories((partial / file.path).parent_path());
            const auto message = L"Downloading " + file.path;
            const auto progress = [&](size_t size) {
                update({message, static_cast<unsigned>((saved + size) * 100 / total)});
            };
            if (!downloadFile(file, stage, partial, cancel, progress))
                return;
            saved += file.size;
            progress(static_cast<size_t>(file.size));
        }
        if (cancel.load())
            return;
        update({L"Installing " + std::wstring(versionLabel(version)) + L"…", 100});
        publishClient(stage, root, version);
    });
}

}
