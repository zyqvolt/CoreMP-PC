#ifdef _WIN32
#include <windows.h>
#endif

#include "launch.h"

#include <algorithm>
#include <stdexcept>

namespace saol {

bool legacyToken(std::string_view value, size_t maximum)
{
    return value.size() <= maximum && std::all_of(value.begin(), value.end(), [](unsigned char c) {
        return c > 0x20 && c != 0x7f && c != '-' && c != '/' && c != '"';
    });
}

std::string gameArguments(Address address, std::string_view nickname, std::string_view password)
{
    if (!address.port || nickname.empty() || !legacyToken(nickname, 24) || !legacyToken(password, 255))
        throw std::invalid_argument("Invalid SA-MP launch arguments.");
    std::string result = "gta_sa.exe -c -n ";
    result += nickname;
    result += " -h " + address.host() + " -p " + std::to_string(address.port);
    if (!password.empty()) {
        result += " -z ";
        result += password;
    }
    return result;
}

}

#ifdef _WIN32
#include "sha256.h"
#include "client-manifest.h"
#include <shlobj.h>

#include <filesystem>
#include <fstream>
#include <memory>
#include <type_traits>

#include "support-files.h"

namespace saol {
namespace {

namespace fs = std::filesystem;

class Handle {
public:
    explicit Handle(HANDLE handle) : handle_(handle) {}
    ~Handle() { if (valid()) CloseHandle(handle_); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    bool valid() const { return handle_ && handle_ != INVALID_HANDLE_VALUE; }
    HANDLE get() const { return handle_; }

private:
    HANDLE handle_;
};

class LaunchAttributes {
public:
    ~LaunchAttributes()
    {
        if (list_)
            DeleteProcThreadAttributeList(list_);
    }

    bool inheritLock(HANDLE& lock)
    {
        SIZE_T bytes = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
        if (!bytes)
            return false;
        buffer_.resize(bytes);
        auto* list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(buffer_.data());
        if (!InitializeProcThreadAttributeList(list, 1, 0, &bytes))
            return false;
        list_ = list;
        return UpdateProcThreadAttribute(list_, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, &lock,
                                         sizeof(lock), nullptr, nullptr) != FALSE;
    }

    LPPROC_THREAD_ATTRIBUTE_LIST get() const { return list_; }

private:
    std::vector<BYTE> buffer_;
    LPPROC_THREAD_ATTRIBUTE_LIST list_ = nullptr;
};

std::wstring winError(std::wstring description, DWORD error = GetLastError())
{
    wchar_t* detail = nullptr;
    const DWORD length = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                                        FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, error, 0,
                                        reinterpret_cast<wchar_t*>(&detail), 0, nullptr);
    if (length) {
        std::wstring text(detail, length);
        LocalFree(detail);
        const auto end = text.find_last_not_of(L"\r\n ");
        if (end != std::wstring::npos)
            description += L"\n" + text.substr(0, end + 1);
    }
    return description + L" (Windows error " + std::to_wstring(error) + L")";
}

std::optional<std::string> ansi(std::wstring_view value)
{
    if (value.empty())
        return std::string();
    const UINT codePage = GetACP();
    const DWORD flags = codePage == CP_UTF8 ? WC_ERR_INVALID_CHARS : WC_NO_BEST_FIT_CHARS;
    BOOL substituted = FALSE;
    auto* usedDefault = codePage == CP_UTF8 ? nullptr : &substituted;
    const int length = WideCharToMultiByte(codePage, flags, value.data(), static_cast<int>(value.size()),
                                           nullptr, 0, nullptr, usedDefault);
    if (!length || substituted)
        return std::nullopt;
    std::string result(length, '\0');
    if (!WideCharToMultiByte(codePage, flags, value.data(), static_cast<int>(value.size()),
                             result.data(), length, nullptr, usedDefault) || substituted)
        return std::nullopt;
    return result;
}

std::optional<std::string> dllPath(const fs::path& path)
{
    auto value = ansi(path.native());
    if (value && value->size() < MAX_PATH)
        return value;
    const DWORD capacity = GetShortPathNameW(path.c_str(), nullptr, 0);
    if (!capacity)
        return std::nullopt;
    std::wstring shortPath(capacity, L'\0');
    const DWORD length = GetShortPathNameW(path.c_str(), shortPath.data(), capacity);
    if (!length || length >= capacity)
        return std::nullopt;
    shortPath.resize(length);
    value = ansi(shortPath);
    return value && value->size() < MAX_PATH ? value : std::nullopt;
}

bool readPe(const fs::path& file, IMAGE_NT_HEADERS32& pe)
{
    std::ifstream input(file, std::ios::binary);
    IMAGE_DOS_HEADER dos{};
    if (!input.read(reinterpret_cast<char*>(&dos), sizeof(dos)) || dos.e_magic != IMAGE_DOS_SIGNATURE ||
        dos.e_lfanew < static_cast<LONG>(sizeof(dos)))
        return false;
    input.seekg(dos.e_lfanew);
    return static_cast<bool>(input.read(reinterpret_cast<char*>(&pe), sizeof(pe))) &&
           pe.Signature == IMAGE_NT_SIGNATURE && pe.FileHeader.Machine == IMAGE_FILE_MACHINE_I386 &&
           pe.FileHeader.SizeOfOptionalHeader >= sizeof(IMAGE_OPTIONAL_HEADER32) &&
           pe.OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR32_MAGIC &&
           (pe.FileHeader.Characteristics & IMAGE_FILE_EXECUTABLE_IMAGE);
}

bool supportedGame(const fs::path& file)
{
    IMAGE_NT_HEADERS32 pe{};
    if (!readPe(file, pe) || (pe.FileHeader.Characteristics & IMAGE_FILE_DLL) ||
        pe.OptionalHeader.ImageBase != 0x400000)
        return false;
    const auto entry = pe.OptionalHeader.AddressOfEntryPoint;
    return entry == 0x424570 || entry == 0x42457c || entry == 0x4245b0 || entry == 0x4245bc;
}

bool validClient(const fs::path& file)
{
    IMAGE_NT_HEADERS32 pe{};
    return readPe(file, pe) && (pe.FileHeader.Characteristics & IMAGE_FILE_DLL);
}

bool sameFile(const fs::path& source, const fs::path& target)
{
    std::error_code error;
    const auto targetSize = fs::file_size(target, error);
    if (error || fs::file_size(source, error) != targetSize || error)
        return false;
    const auto hash = fileHash(source);
    return hash && hash == fileHash(target);
}

fs::path launcherFolder()
{
    std::wstring module(32768, L'\0');
    const auto length = GetModuleFileNameW(nullptr, module.data(), static_cast<DWORD>(module.size()));
    if (length && length < module.size()) {
        module.resize(length);
        return fs::path(module).parent_path();
    }
    return {};
}

fs::path installFolder()
{
    const auto parent = launcherFolder();
    if (CompareStringOrdinal(parent.filename().c_str(), -1, L"CoreMP", -1, TRUE) == CSTR_EQUAL &&
        fs::is_regular_file(parent / L"Uninstall.exe"))
        return parent;
    PWSTR local = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local)))
        return {};
    const auto path = fs::path(local) / L"CoreMP";
    CoTaskMemFree(local);
    return path;
}

fs::path backupFolder(const fs::path& installed, const fs::path& gta)
{
    const auto& path = gta.native();
    const auto length = static_cast<int>(path.size());
    const auto count = LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, path.data(), length, nullptr, 0,
                                     nullptr, nullptr, 0);
    std::wstring folded(count, L'\0');
    if (!count || !LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, path.data(), length, folded.data(), count,
                      nullptr, nullptr, 0))
        return {};
    Sha256 hash;
    if (!hash.add(folded.data(), static_cast<DWORD>(folded.size() * sizeof(wchar_t))))
        return {};
    const auto digest = hash.finish();
    return digest ? installed / L"backup" / hexDigest(*digest) : fs::path();
}

bool saveRecord(const fs::path& file, const void* bytes, size_t size)
{
    const auto staging = fs::path(file.wstring() + L".tmp");
    std::ofstream output(staging, std::ios::binary | std::ios::trunc);
    output.write(static_cast<const char*>(bytes), size);
    output.close();
    if (output && MoveFileExW(staging.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING))
        return true;
    DeleteFileW(staging.c_str());
    return false;
}

std::optional<Version> activeClient(const fs::path& installed, const fs::path& gta)
{
    const auto target = gta / L"samp.dll";
    for (auto version : {Version::R3, Version::R5}) {
        const auto source = installed / versionFolder(version) / L"samp.dll";
        if (sameFile(source, target) && validClient(source))
            return version;
    }
    return std::nullopt;
}

bool recordedClient(const fs::path& backup, const fs::path& target)
{
    Digest saved{};
    std::ifstream input(backup / L"samp.dll.sha256", std::ios::binary);
    return input.read(reinterpret_cast<char*>(saved.data()), saved.size()) && fileHash(target) == saved;
}

std::wstring fileError(const fs::path& target, std::wstring description, DWORD error)
{
    if (target.filename() == L"samp.dll") {
        if (error == ERROR_SHARING_VIOLATION || error == ERROR_LOCK_VIOLATION || error == ERROR_USER_MAPPED_FILE)
            return L"samp.dll in the GTA folder is in use. Close GTA San Andreas and try again.";
        if (error == ERROR_ACCESS_DENIED)
            description += L". Close GTA San Andreas if it is running and check write access.";
    }
    return winError(std::move(description), error);
}

std::wstring checkGtaWriteAccess(const fs::path& gta)
{
    wchar_t temporary[MAX_PATH];
    if (!GetTempFileNameW(gta.c_str(), L"CMP", 0, temporary)) {
        const auto error = GetLastError();
        if (error == ERROR_ACCESS_DENIED || error == ERROR_PRIVILEGE_NOT_HELD)
            return std::wstring(gtaWriteAccess);
        return winError(L"Could not write to the GTA folder.", error);
    }
    if (!DeleteFileW(temporary))
        return winError(L"Could not remove the GTA folder write check.");
    return {};
}

std::wstring checkDllWritable(const fs::path& target)
{
    Handle writable(CreateFileW(target.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                nullptr, OPEN_EXISTING, 0, nullptr));
    return writable.valid() ? std::wstring{} :
        fileError(target, L"Could not open " + target.wstring() + L" for updating", GetLastError());
}

DWORD copyFile(const fs::path& source, const fs::path& target, bool replace)
{
    fs::create_directories(target.parent_path());
    wchar_t temporary[MAX_PATH];
    if (!GetTempFileNameW(target.parent_path().c_str(), L"CMP", 0, temporary))
        return GetLastError();
    if (CopyFileW(source.c_str(), temporary, FALSE) &&
        MoveFileExW(temporary, target.c_str(), replace ? MOVEFILE_REPLACE_EXISTING : 0))
        return ERROR_SUCCESS;

    const auto error = GetLastError();
    SetFileAttributesW(temporary, FILE_ATTRIBUTE_NORMAL);
    DeleteFileW(temporary);
    return error;
}

fs::path createdMarker(fs::path backup)
{
    backup += L".created";
    return backup;
}

std::wstring syncFile(const fs::path& gta, const fs::path& savedFolder,
                      const fs::path& file, const fs::path& source, bool& canWrite)
{
    const auto target = gta / file;
    if (sameFile(source, target))
        return {};
    if (!canWrite) {
        if (const auto error = checkGtaWriteAccess(gta); !error.empty())
            return error;
        canWrite = true;
    }

    const auto backup = savedFolder / file;
    const bool dll = file == L"samp.dll";
    const auto marker = createdMarker(backup);
    const bool saved = fs::exists(backup) || (!dll && fs::exists(marker));
    if (fs::exists(target)) {
        if (dll) {
            if (const auto error = checkDllWritable(target); !error.empty())
                return error;
        }
        if (!saved && !(dll && recordedClient(savedFolder, target))) {
            if (const auto error = copyFile(target, backup, false))
                return fileError(target, L"Could not back up " + target.wstring(), error);
        }
    } else if (!dll && !saved) {
        fs::create_directories(marker.parent_path());
        Handle created(CreateFileW(marker.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, 0, nullptr));
        if (!created.valid())
            return winError(L"Could not record the new support file " + target.wstring());
    }
    if (const auto error = copyFile(source, target, true))
        return fileError(target, L"Could not update " + target.wstring(), error);
    return {};
}

std::wstring syncClient(const fs::path& installed, const fs::path& version, const fs::path& gta)
{
    const auto dll = version / L"samp.dll";
    if (!validClient(dll))
        return L"The selected client is missing a valid 32-bit samp.dll. Reinstall that client.";
    for (const wchar_t* file : supportFiles) {
        if (!fs::is_regular_file(version / file))
            return L"The selected client is missing " + (version / file).wstring() + L".";
    }
    const auto targetDll = gta / L"samp.dll";
    bool canWrite = false;
    const bool replaceDll = !sameFile(dll, targetDll);
    if (replaceDll) {
        if (const auto error = checkGtaWriteAccess(gta); !error.empty())
            return error;
        canWrite = true;
        if (fs::exists(targetDll)) {
            if (const auto error = checkDllWritable(targetDll); !error.empty())
                return error;
        }
    }

    const auto backup = backupFolder(installed, gta);
    if (backup.empty())
        return L"Could not identify the GTA folder for backup.";
    fs::create_directories(backup);
    const auto path = gta.native();
    if (!saveRecord(backup / L"gta-path", path.data(), path.size() * sizeof(wchar_t)))
        return L"Could not save the GTA folder in the backup record.";

    for (const wchar_t* file : supportFiles) {
        const auto target = gta / file;
        const auto name = target.filename().wstring();
        if ((name == L"custom.img" || name == L"CUSTOM.ide") && fs::is_regular_file(target))
            continue;
        if (const auto error = syncFile(gta, backup, file, version / file, canWrite); !error.empty())
            return error;
    }
    if (replaceDll) {
        if (const auto error = syncFile(gta, backup, L"samp.dll", dll, canWrite); !error.empty())
            return error;
    }
    if (!replaceDll && !fs::exists(backup / L"samp.dll") && !recordedClient(backup, targetDll))
        return {};
    const auto hash = fileHash(dll);
    if (!hash || !saveRecord(backup / L"samp.dll.sha256", hash->data(), hash->size()))
        return L"Could not record the active client for uninstall.";
    return {};
}

HANDLE openClientLock(const fs::path& installed, SECURITY_ATTRIBUTES* attributes = nullptr)
{
    return CreateFileW((installed / L"launch.lock").c_str(), GENERIC_WRITE, 0, attributes,
                       OPEN_ALWAYS, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
}

std::wstring lockError(DWORD error)
{
    if (error == ERROR_SHARING_VIOLATION || error == ERROR_LOCK_VIOLATION)
        return L"The GTA client files are in use. Close GTA San Andreas or finish CoreMP Setup and try again.";
    return winError(L"Could not lock the CoreMP installation. Close GTA or CoreMP Setup and check folder write access.", error);
}

std::wstring restoreFile(const fs::path& gta, const fs::path& backup, const fs::path& file)
{
    const auto original = backup / file;
    const auto target = gta / file;
    if (!fs::exists(original))
        return {};

    if (!sameFile(original, target)) {
        if (const auto error = copyFile(original, target, true))
            return fileError(target, L"Could not restore " + target.wstring(), error);
    }
    const auto attributes = GetFileAttributesW(original.c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_READONLY))
        SetFileAttributesW(original.c_str(), attributes & ~FILE_ATTRIBUTE_READONLY);
    fs::remove(original);
    return {};
}

std::wstring restoreClient(const fs::path& gta, const fs::path& backup)
{
    if (const auto error = checkGtaWriteAccess(gta); !error.empty())
        return error;
    const auto target = gta / L"samp.dll";
    if (fs::exists(backup / L"samp.dll")) {
        if (const auto error = restoreFile(gta, backup, L"samp.dll"); !error.empty())
            return error;
    } else if (fs::exists(target)) {
        {
            Handle readable(CreateFileW(target.c_str(), GENERIC_READ,
                                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                        nullptr, OPEN_EXISTING, 0, nullptr));
            if (!readable.valid())
                return fileError(target, L"Could not open " + target.wstring(), GetLastError());
        }
        if (recordedClient(backup, target) && !DeleteFileW(target.c_str()))
            return fileError(target, L"Could not remove " + target.wstring(), GetLastError());
    }
    for (const wchar_t* file : supportFiles) {
        if (const auto error = restoreFile(gta, backup, file); !error.empty())
            return error;
        fs::remove(createdMarker(backup / file));
    }
    fs::remove(backup / L"SAMP");
    fs::remove(backup / L"samp.dll.sha256");
    fs::remove(backup / L"gta-path");
    fs::remove(backup);
    return {};
}

std::wstring runGameThread(HANDLE process, FARPROC entry, void* argument, std::wstring_view name, DWORD& result)
{
    if (!entry)
        return winError(L"Could not find the loader for " + std::wstring(name) + L".");
    const auto start = reinterpret_cast<LPTHREAD_START_ROUTINE>(reinterpret_cast<uintptr_t>(entry));
    Handle thread(CreateRemoteThread(process, nullptr, 0, start, argument, 0, nullptr));
    if (!thread.valid())
        return winError(L"Could not start the loader for " + std::wstring(name) + L".");
    const auto waited = WaitForSingleObject(thread.get(), 10000);
    if (waited == WAIT_TIMEOUT)
        return L"Loading " + std::wstring(name) + L" in GTA timed out.";
    if (waited != WAIT_OBJECT_0 || !GetExitCodeThread(thread.get(), &result))
        return winError(L"Could not check whether " + std::wstring(name) + L" loaded.");
    return {};
}

std::wstring loadGameLibrary(HANDLE process, const void* path, size_t size, const char* loader,
                             std::wstring_view name, DWORD& module)
{
    auto* remote = VirtualAllocEx(process, nullptr, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote)
        return winError(L"Could not prepare the path for " + std::wstring(name) + L".");
    SIZE_T written = 0;
    if (!WriteProcessMemory(process, remote, path, size, &written) || written != size)
        return winError(L"Could not pass the path for " + std::wstring(name) + L" to GTA.");
    const auto entry = GetProcAddress(GetModuleHandleW(L"kernel32.dll"), loader);
    if (const auto error = runGameThread(process, entry, remote, name, module); !error.empty())
        return error;
    VirtualFreeEx(process, remote, 0, MEM_RELEASE);
    return {};
}

std::wstring loadGameHook(HANDLE process, DWORD client, bool dl)
{
    const std::wstring unavailable = dl ? L"The 0.3.DL game module is missing or outdated. Reinstall Core Multiplayer." : L"";
    const auto folder = launcherFolder();
    if (folder.empty())
        return unavailable;
    const auto path = folder / L"coremp-hook.dll";
    auto local = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!local && GetLastError() == ERROR_INVALID_PARAMETER)
        local = LoadLibraryExW(path.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!local)
        return unavailable;
    const std::unique_ptr<std::remove_pointer_t<HMODULE>, decltype(&FreeLibrary)> library(local, FreeLibrary);
    const auto initialize = GetProcAddress(local, dl ? "CoreMPInitializeDL" : "CoreMPInitialize");
    if (!initialize)
        return unavailable;

    DWORD remote = 0;
    const auto& name = path.native();
    if (const auto error = loadGameLibrary(process, name.c_str(), (name.size() + 1) * sizeof(wchar_t),
                                           "LoadLibraryW", L"the CoreMP game module", remote); !error.empty())
        return error;
    if (!remote || (remote & 0xffff))
        return unavailable;
    const auto entry = remote + reinterpret_cast<DWORD>(initialize) - reinterpret_cast<DWORD>(local);
    DWORD result = 0;
    if (const auto error = runGameThread(process, reinterpret_cast<FARPROC>(entry), reinterpret_cast<void*>(client),
                                         L"the CoreMP game module", result); !error.empty())
        return error;
    return dl && !result ? L"CoreMP could not enable 0.3.DL on this copy of SA-MP. Check that it is official R3-1." : L"";
}

}

bool completeClient(const fs::path& directory, Version version)
{
    const auto dll = directory / L"samp.dll";
    if (!validClient(dll))
        return false;
    if (version == Version::DL) {
        const auto hash = fileHash(dll);
        if (!hash || officialClient(hexDigest(*hash)) != Version::R3)
            return false;
    }
    return std::all_of(std::begin(supportFiles), std::end(supportFiles), [&](const wchar_t* file) {
        std::error_code error;
        return fs::is_regular_file(directory / file, error);
    });
}

bool clientInstalled(Version version)
{
    const auto root = installFolder();
    return !root.empty() && completeClient(root / versionFolder(version), version);
}

std::wstring editInstalledClients(const std::function<void(const fs::path&)>& edit)
{
    const auto root = installFolder();
    if (root.empty())
        return L"Could not find the local CoreMP folder.";
    fs::create_directories(root);
    Handle lock(openClientLock(root));
    if (!lock.valid())
        return lockError(GetLastError());
    edit(root);
    return {};
}

std::wstring clientStatus(std::wstring_view folder)
{
    const fs::path gta{folder};
    const auto label = L"samp.dll in GTA folder: ";
    if (!gta.is_absolute())
        return std::wstring(label) + L"choose a GTA folder";
    if (const auto installed = installFolder(); !installed.empty()) {
        if (const auto version = activeClient(installed, gta))
            return std::wstring(label) + versionLabel(*version);
    }
    std::error_code error;
    const bool present = fs::exists(gta / L"samp.dll", error);
    return std::wstring(label) + (error ? L"unavailable" : present ? L"unknown version" : L"missing");
}

std::wstring switchGameClient(Version version, std::wstring_view folder)
{
    const fs::path configuredFolder{folder};
    if (!configuredFolder.is_absolute())
        return L"Choose the GTA San Andreas installation folder in Settings.";
    const auto gta = fs::weakly_canonical(configuredFolder);
    if (!fs::is_regular_file(gta / L"gta_sa.exe"))
        return L"gta_sa.exe was not found in " + gta.wstring() + L".";
    const auto installed = installFolder();
    const auto client = installed / versionFolder(version);
    if (installed.empty() || !fs::is_directory(client))
        return std::wstring(versionLabel(version)) + L" is missing. Run CoreMP Setup to install that client.";
    Handle lock(openClientLock(installed));
    if (!lock.valid())
        return lockError(GetLastError());
    if (version == Version::DL && !completeClient(client, version))
        return L"0.3.DL requires the official SA-MP 0.3.7-R3-1 client files. Open Settings → Clients to set them up.";
    return syncClient(installed, client, gta);
}

std::wstring removeInstalledClient(std::wstring_view folder)
{
    const auto installed = fs::weakly_canonical(fs::path{folder});
    const auto backups = installed / L"backup";
    if (!fs::exists(backups))
        return {};
    std::vector<fs::path> records;
    for (const auto& item : fs::directory_iterator(backups)) {
        if (item.is_directory() && fs::is_regular_file(item.path() / L"gta-path"))
            records.push_back(item.path());
    }
    for (const auto& backup : records) {
        const auto record = backup / L"gta-path";
        const auto size = fs::file_size(record);
        if (!size || size > 32767 * sizeof(wchar_t) || size % sizeof(wchar_t))
            return L"Could not read a GTA folder backup record.";
        std::wstring path(size / sizeof(wchar_t), L'\0');
        std::ifstream input(record, std::ios::binary);
        if (!input.read(reinterpret_cast<char*>(path.data()), size) || path.find(L'\0') != std::wstring::npos)
            return L"Could not read a GTA folder backup record.";
        input.close();
        const fs::path gta{path};
        if (!gta.is_absolute() || backupFolder(installed, gta) != backup)
            return L"The GTA folder backup record is invalid.";
        if (!fs::is_directory(gta))
            return L"The original GTA folder could not be found. Its backup is still in the CoreMP folder.";
        if (const auto error = restoreClient(gta, backup); !error.empty())
            return error;
    }
    return {};
}

std::wstring launchGame(Address address, Version version, std::wstring_view folder,
                        std::wstring_view nickname, std::wstring_view password)
{
    const auto name = ansi(nickname);
    if (!name || name->empty() || !legacyToken(*name, 24))
        return L"Enter a nickname of 1–24 bytes in the Windows code page, without spaces, hyphens, slashes or quotes.";
    const auto secret = ansi(password);
    if (!secret || !legacyToken(*secret, 255))
        return L"The server password must fit the Windows code page and contain no spaces, hyphens, slashes or quotes.";
    if (folder.empty())
        return L"Choose the GTA San Andreas installation folder.";
    const fs::path configuredFolder{folder};
    if (!configuredFolder.is_absolute())
        return L"Choose an absolute path to the GTA San Andreas installation.";

    try {
        const auto gta = fs::weakly_canonical(configuredFolder);
        const auto exe = gta / L"gta_sa.exe";
        if (!fs::is_regular_file(exe))
            return L"gta_sa.exe was not found in " + gta.wstring() + L".";
        if (!supportedGame(exe))
            return L"Unsupported gta_sa.exe. Select a 32-bit GTA San Andreas 1.0 US or EU installation.";

        const auto installed = installFolder();
        const auto client = installed / versionFolder(version);
        if (installed.empty() || !fs::is_directory(client))
            return std::wstring(versionLabel(version)) + L" is missing. Run CoreMP Setup to install that client.";
        SECURITY_ATTRIBUTES inheritable{sizeof(inheritable), nullptr, TRUE};
        Handle launchLock(openClientLock(installed, &inheritable));
        if (!launchLock.valid())
            return lockError(GetLastError());

        if (version == Version::DL && !completeClient(client, version))
            return L"0.3.DL requires the official SA-MP 0.3.7-R3-1 client files. Open Settings → Clients to set them up.";
        const auto command = gameArguments(address, *name, *secret);
        const int size = MultiByteToWideChar(CP_ACP, 0, command.data(), static_cast<int>(command.size()), nullptr, 0);
        if (!size)
            return winError(L"Could not encode the GTA command line.");
        std::wstring commandLine(size, L'\0');
        if (!MultiByteToWideChar(CP_ACP, 0, command.data(), static_cast<int>(command.size()), commandLine.data(), size))
            return winError(L"Could not encode the GTA command line.");

        HANDLE inheritedLock = launchLock.get();
        LaunchAttributes attributes;
        if (!attributes.inheritLock(inheritedLock))
            return winError(L"Could not prepare the GTA folder lock for launch.");
        if (const auto error = syncClient(installed, client, gta); !error.empty())
            return error;
        const auto clientPath = dllPath(gta / L"samp.dll");
        if (!clientPath)
            return L"The legacy loader cannot use this DLL path. Choose a shorter GTA folder supported by the Windows code page.";
        STARTUPINFOEXW startup{};
        startup.StartupInfo.cb = sizeof(startup);
        startup.lpAttributeList = attributes.get();
        PROCESS_INFORMATION created{};
        if (!CreateProcessW(exe.c_str(), commandLine.data(), nullptr, nullptr, TRUE,
                            CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT, nullptr, gta.c_str(),
                            &startup.StartupInfo, &created))
            return winError(L"Could not start gta_sa.exe.");
        Handle process(created.hProcess), mainThread(created.hThread);
        struct SuspendedGame {
            HANDLE process;
            bool running = false;
            ~SuspendedGame() { if (!running) TerminateProcess(process, 1); }
        } game{process.get()};

        DWORD module = 0;
        if (const auto error = loadGameLibrary(process.get(), clientPath->c_str(), clientPath->size() + 1,
                                               "LoadLibraryA", L"samp.dll", module); !error.empty())
            return error;
        if (!module || (module & 0xffff) != 0)
            return L"GTA could not load samp.dll. Check that the correct client and its support files are installed.";
        if (const auto error = loadGameHook(process.get(), module, version == Version::DL); !error.empty())
            return error;
        if (ResumeThread(mainThread.get()) != 1)
            return winError(L"Could not resume gta_sa.exe.");
        game.running = true;
        return {};
    } catch (const fs::filesystem_error& error) {
        const auto path = error.path1().empty() ? std::wstring(folder) : error.path1().wstring();
        return winError(L"Could not access " + path, static_cast<DWORD>(error.code().value()));
    }
}

}
#endif
