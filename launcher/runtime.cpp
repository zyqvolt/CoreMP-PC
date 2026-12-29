#include "runtime.h"

#include "http.h"
#include "runtime-config.h"
#include "sha256.h"

#include <shlobj.h>
#include <softpub.h>
#include <wintrust.h>

#include <cstring>
#include <memory>

namespace saol {
namespace {

namespace fs = std::filesystem;
constexpr auto cabinet = L"/filestreamingservice/files/3ab721fa-3e93-4b4b-982e-ee81a8a0156f/"
                         L"Microsoft.WebView2.FixedVersionRuntime.109.0.1518.78.x86.cab";
constexpr auto browser = L"msedgewebview2.exe";
constexpr auto library = L"EBWebView\\x86\\EmbeddedBrowserWebView.dll";

struct CloseHandleOnExit {
    void operator()(void* handle) const { CloseHandle(handle); }
};

struct RemoveStage {
    fs::path path;
    ~RemoveStage()
    {
        std::error_code error;
        fs::remove_all(path, error);
    }
};

bool installed(const fs::path& directory)
{
    return fs::is_regular_file(directory / browser) && fs::is_regular_file(directory / library);
}

void expand(const fs::path& archive, const fs::path& destination)
{
    wchar_t system[MAX_PATH]{};
    const auto size = GetSystemDirectoryW(system, MAX_PATH);
    if (!size || size >= MAX_PATH)
        throw std::runtime_error("Could not find Windows Cabinet Expansion.");
    const auto executable = fs::path(system) / L"expand.exe";
    auto arguments = L"\"" + executable.wstring() + L"\" \"" + archive.wstring() + L"\" -F:* \"" +
                     destination.wstring() + L"\"";
    STARTUPINFOW start{};
    start.cb = sizeof(start);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(executable.c_str(), arguments.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                        nullptr, nullptr, &start, &process))
        throw std::runtime_error("Could not start Windows Cabinet Expansion.");
    const std::unique_ptr<void, CloseHandleOnExit> thread(process.hThread), running(process.hProcess);
    DWORD code = 0;
    if (WaitForSingleObject(running.get(), INFINITE) != WAIT_OBJECT_0 ||
        !GetExitCodeProcess(running.get(), &code) || code)
        throw std::runtime_error("Could not unpack the WebView2 cabinet.");
}

class Progress {
public:
    Progress(bool show, const wchar_t* message)
    {
        if (show && SUCCEEDED(CoCreateInstance(CLSID_ProgressDialog, nullptr, CLSCTX_INPROC_SERVER,
                                                IID_IProgressDialog, reinterpret_cast<void**>(&dialog_)))) {
            dialog_->SetTitle(L"Core Multiplayer");
            dialog_->SetLine(1, message, FALSE, nullptr);
            dialog_->StartProgressDialog(nullptr, nullptr, PROGDLG_MARQUEEPROGRESS, nullptr);
        }
    }

    ~Progress()
    {
        if (dialog_) {
            dialog_->StopProgressDialog();
            dialog_->Release();
        }
    }

    bool cancelled() const { return dialog_ && dialog_->HasUserCancelled(); }

    void update(const wchar_t* message) const
    {
        if (dialog_)
            dialog_->SetLine(1, message, FALSE, nullptr);
    }

private:
    IProgressDialog* dialog_ = nullptr;
};

bool signedByMicrosoft(const fs::path& path, HANDLE file)
{
    WINTRUST_FILE_INFO source{};
    source.cbStruct = sizeof(source);
    source.pcwszFilePath = path.c_str();
    source.hFile = file;

    WINTRUST_DATA trust{};
    trust.cbStruct = sizeof(trust);
    trust.dwUIChoice = WTD_UI_NONE;
    trust.fdwRevocationChecks = WTD_REVOKE_WHOLECHAIN;
    trust.dwUnionChoice = WTD_CHOICE_FILE;
    trust.pFile = &source;
    trust.dwStateAction = WTD_STATEACTION_VERIFY;
    trust.dwProvFlags = WTD_REVOCATION_CHECK_CHAIN_EXCLUDE_ROOT;

    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    const auto noWindow = reinterpret_cast<HWND>(INVALID_HANDLE_VALUE);
    bool microsoft = false;
    if (WinVerifyTrust(noWindow, &action, &trust) == ERROR_SUCCESS) {
        const auto data = WTHelperProvDataFromStateData(trust.hWVTStateData);
        const auto signer = data ? WTHelperGetProvSignerFromChain(data, 0, FALSE, 0) : nullptr;
        const auto cert = signer ? WTHelperGetProvCertFromChain(signer, 0) : nullptr;
        wchar_t publisher[128]{};
        if (cert && cert->pCert &&
            CertGetNameStringW(cert->pCert, CERT_NAME_ATTR_TYPE, 0, const_cast<char*>(szOID_ORGANIZATION_NAME),
                                       publisher, std::size(publisher)) > 1)
            microsoft = std::wstring_view(publisher) == L"Microsoft Corporation";
    }
    trust.dwStateAction = WTD_STATEACTION_CLOSE;
    WinVerifyTrust(noWindow, &action, &trust);
    return microsoft;
}

}

std::filesystem::path appFolder()
{
    wchar_t* path = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_DEFAULT, nullptr, &path)))
        throw std::runtime_error("Could not find the local app data folder.");
    const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> root(path, CoTaskMemFree);
    return fs::path(path) / L"CoreMP";
}

bool needsFixedRuntime()
{
    OSVERSIONINFOW version{};
    version.dwOSVersionInfoSize = sizeof(version);
    const auto proc = GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion");
    using GetVersion = LONG (WINAPI*)(OSVERSIONINFOW*);
    GetVersion getVersion = nullptr;
    static_assert(sizeof(proc) == sizeof(getVersion));
    std::memcpy(&getVersion, &proc, sizeof(proc));
    return getVersion && getVersion(&version) >= 0 && version.dwMajorVersion == 6 &&
           version.dwMinorVersion >= 1 && version.dwMinorVersion <= 3;
}

std::filesystem::path fixedRuntime(const std::filesystem::path& app, bool progress)
{
    if (!needsFixedRuntime())
        return {};
    const auto target = app / L"webview2-109";
    if (installed(target))
        return target;
    constexpr std::string_view expected = COREMP_WEBVIEW109_SHA256;
    if (expected.size() != 64)
        throw std::runtime_error("This build is missing the verified WebView2 109 cabinet checksum.");

    const std::unique_ptr<void, CloseHandleOnExit> mutex(CreateMutexW(nullptr, FALSE, L"Local\\CoreMPWebView109"));
    if (!mutex)
        throw std::runtime_error("Could not lock the WebView2 installation.");
    const DWORD wait = WaitForSingleObject(mutex.get(), 300000);
    if (wait != WAIT_OBJECT_0 && wait != WAIT_ABANDONED)
        throw std::runtime_error("Another Core Multiplayer window is installing WebView2.");

    struct Unlock { HANDLE mutex; ~Unlock() { ReleaseMutex(mutex); } } unlock{mutex.get()};
    if (installed(target))
        return target;

    fs::create_directories(app);
    RemoveStage stage{app / L"webview2-109.download"};
    fs::remove_all(stage.path);
    fs::create_directory(stage.path);
    const auto unpacked = stage.path / L"unpacked";
    const auto archive = stage.path / L"runtime.cab";
    Progress status(progress, L"Downloading Microsoft WebView2 109…");
    Sha256 hash;
    {
        std::ofstream output(archive, std::ios::binary);
        if (!output)
            throw std::runtime_error("Could not create the WebView2 cabinet file.");
        if (!readHttps(L"msedge.sf.dl.delivery.mp.microsoft.com", INTERNET_DEFAULT_HTTPS_PORT, cabinet,
                       400u * 1024 * 1024, 240000, [&] { return status.cancelled(); },
                       [&](const char* data, DWORD size, size_t) {
            if (!output.write(data, size) || !hash.add(data, size))
                throw std::runtime_error("Could not write or hash the WebView2 cabinet.");
        }))
            throw std::runtime_error("WebView2 installation was canceled.");
        output.close();
        if (!output)
            throw std::runtime_error("Could not save the WebView2 cabinet.");
    }
    const auto digest = hash.finish();
    if (!digest || hexDigest(*digest) != expected)
        throw std::runtime_error("The WebView2 cabinet failed SHA-256 verification.");
    status.update(L"Verifying and unpacking Microsoft WebView2 109…");
    fs::create_directory(unpacked);
    expand(archive, unpacked);
    fs::path candidate = unpacked;
    if (!installed(candidate)) {
        for (const auto& directory : fs::directory_iterator(unpacked)) {
            if (directory.is_directory() && installed(directory.path())) {
                candidate = directory.path();
                break;
            }
        }
    }
    if (!installed(candidate))
        throw std::runtime_error("The verified cabinet did not contain the complete x86 WebView2 runtime.");
    if (fs::exists(target))
        throw std::runtime_error("An incomplete WebView2 runtime already exists in the local CoreMP folder.");
    fs::rename(candidate, target);
    return target;
}

bool installEvergreen()
{
    GUID id{};
    wchar_t name[40]{};
    if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, name, std::size(name)))
        throw std::runtime_error("Could not prepare the WebView2 installer download.");
    const auto root = appFolder();
    fs::create_directories(root);
    const auto stage = root / (std::wstring(L"webview-download-") + name);
    if (!fs::create_directory(stage))
        throw std::runtime_error("Could not create the WebView2 installer download folder.");
    const RemoveStage cleanup{stage};
    const auto installer = stage / L"MicrosoftEdgeWebview2Setup.exe";
    {
        std::ofstream output(installer, std::ios::binary);
        if (!output)
            throw std::runtime_error("Could not create the WebView2 installer file.");
        Progress status(true, L"Downloading the Microsoft WebView2 installer…");
        if (!readHttps(L"go.microsoft.com", INTERNET_DEFAULT_HTTPS_PORT, L"/fwlink/p/?LinkId=2124703",
                       16u * 1024 * 1024, 30000, [&] { return status.cancelled(); },
                       [&](const char* data, DWORD size, size_t) {
            if (!output.write(data, size))
                throw std::runtime_error("Could not write the WebView2 installer.");
        }))
            return false;
        output.close();
        if (!output)
            throw std::runtime_error("Could not save the WebView2 installer.");
    }

    const auto handle = CreateFileW(installer.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        throw std::runtime_error("Could not open the downloaded WebView2 installer.");
    const std::unique_ptr<void, CloseHandleOnExit> file(handle);
    if (!signedByMicrosoft(installer, file.get()))
        throw std::runtime_error("Could not verify Microsoft's signature on the downloaded WebView2 installer.");

    auto arguments = L"\"" + installer.wstring() + L"\" /install";
    STARTUPINFOW start{};
    start.cb = sizeof(start);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(installer.c_str(), arguments.data(), nullptr, nullptr, FALSE, 0,
                        nullptr, stage.c_str(), &start, &process))
        throw std::runtime_error("Could not start the WebView2 installer (Windows error " +
                                 std::to_string(GetLastError()) + ").");
    const std::unique_ptr<void, CloseHandleOnExit> thread(process.hThread), running(process.hProcess);
    DWORD code = 0;
    if (WaitForSingleObject(running.get(), INFINITE) != WAIT_OBJECT_0 || !GetExitCodeProcess(running.get(), &code))
        throw std::runtime_error("Could not get the WebView2 installer result.");
    if (code)
        throw std::runtime_error("The WebView2 installer exited with code " + std::to_string(code) + ".");
    return true;
}

}
