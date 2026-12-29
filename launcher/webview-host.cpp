#include "webview-host.h"

#include <shlobj.h>

#include <algorithm>
#include <array>
#include <filesystem>
#include <vector>

namespace saol {
namespace {

namespace fs = std::filesystem;

constexpr auto runtimeKey = L"Software\\Microsoft\\EdgeUpdate\\Clients\\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}";
constexpr auto engine = L"EBWebView\\x86\\EmbeddedBrowserWebView.dll";
constexpr auto notFound = HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);

class Options final : public ICoreWebView2EnvironmentOptions, public ICoreWebView2EnvironmentOptions7 {
public:
    explicit Options(COREWEBVIEW2_RELEASE_CHANNELS channels) : channels_(channels) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** value) override
    {
        if (!value)
            return E_POINTER;
        *value = nullptr;
        if (iid == IID_IUnknown || iid == IID_ICoreWebView2EnvironmentOptions)
            *value = static_cast<ICoreWebView2EnvironmentOptions*>(this);
        else if (iid == IID_ICoreWebView2EnvironmentOptions7)
            *value = static_cast<ICoreWebView2EnvironmentOptions7*>(this);
        else
            return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }

    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }

    ULONG STDMETHODCALLTYPE Release() override
    {
        const auto refs = --refs_;
        if (!refs)
            delete this;
        return refs;
    }

    HRESULT STDMETHODCALLTYPE get_AdditionalBrowserArguments(LPWSTR* value) override { return copy(browserArguments, value); }
    HRESULT STDMETHODCALLTYPE put_AdditionalBrowserArguments(LPCWSTR) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE get_Language(LPWSTR* value) override { return copy(L"", value); }
    HRESULT STDMETHODCALLTYPE put_Language(LPCWSTR) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE get_TargetCompatibleBrowserVersion(LPWSTR* value) override { return copy(L"109.0.1518.0", value); }
    HRESULT STDMETHODCALLTYPE put_TargetCompatibleBrowserVersion(LPCWSTR) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE get_AllowSingleSignOnUsingOSPrimaryAccount(BOOL* value) override
    {
        if (!value)
            return E_POINTER;
        *value = FALSE;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE put_AllowSingleSignOnUsingOSPrimaryAccount(BOOL) override { return E_NOTIMPL; }

    HRESULT STDMETHODCALLTYPE get_ChannelSearchKind(COREWEBVIEW2_CHANNEL_SEARCH_KIND* value) override
    {
        if (!value)
            return E_POINTER;
        *value = COREWEBVIEW2_CHANNEL_SEARCH_KIND_MOST_STABLE;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE put_ChannelSearchKind(COREWEBVIEW2_CHANNEL_SEARCH_KIND) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE get_ReleaseChannels(COREWEBVIEW2_RELEASE_CHANNELS* value) override
    {
        if (!value)
            return E_POINTER;
        *value = channels_;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE put_ReleaseChannels(COREWEBVIEW2_RELEASE_CHANNELS) override { return E_NOTIMPL; }

private:
    COREWEBVIEW2_RELEASE_CHANNELS channels_;
    ULONG refs_ = 1;

    static HRESULT copy(std::wstring_view source, LPWSTR* value)
    {
        if (!value)
            return E_POINTER;
        const auto bytes = source.size() * sizeof(wchar_t);
        *value = static_cast<wchar_t*>(CoTaskMemAlloc(bytes + sizeof(wchar_t)));
        if (!*value)
            return E_OUTOFMEMORY;
        std::memcpy(*value, source.data(), bytes);
        (*value)[source.size()] = 0;
        return S_OK;
    }
};

struct Candidate {
    enum Method { Runtime, Fixed, Legacy, EdgePreview };

    std::wstring label;
    fs::path directory;
    Method method;
    HRESULT discovery = S_OK;
};

HRESULT readVersion(HKEY root, PCWSTR key, std::wstring& version)
{
    std::array<wchar_t, 48> value{};
    DWORD bytes = sizeof(value);
    const auto status = RegGetValueW(root, key, L"pv",
        RRF_RT_REG_SZ | (root == HKEY_LOCAL_MACHINE ? RRF_SUBKEY_WOW6432KEY : 0), nullptr, value.data(), &bytes);
    if (status != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(status);
    version = value.data();
    if (version.empty() || version == L"0.0.0.0")
        return notFound;
    if (version.find_first_not_of(L"0123456789.") != std::wstring::npos ||
        std::count(version.begin(), version.end(), L'.') != 3 ||
        version.front() == L'.' || version.back() == L'.' || version.find(L"..") != std::wstring::npos)
        return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    return S_OK;
}

fs::path knownFolder(REFKNOWNFOLDERID folder)
{
    wchar_t* raw = nullptr;
    if (FAILED(SHGetKnownFolderPath(folder, KF_FLAG_DONT_VERIFY, nullptr, &raw)))
        return {};
    const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> path(raw, CoTaskMemFree);
    return fs::path(path.get());
}

std::vector<Candidate> candidates(const fs::path& fixed)
{
    if (!fixed.empty())
        return {{L"WebView2Loader.dll (fixed runtime) " + fixed.wstring(), fixed, Candidate::Fixed},
                {L"WebView2 109 engine " + (fixed / engine).wstring(), fixed, Candidate::Legacy}};

    auto machine = knownFolder(FOLDERID_ProgramFilesX86);
    if (machine.empty())
        machine = knownFolder(FOLDERID_ProgramFiles);
    const auto user = knownFolder(FOLDERID_LocalAppData);

    std::vector<Candidate> result{{L"WebView2Loader.dll (Evergreen Runtime)", {}, Candidate::Runtime}};
    for (const auto root : {HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER}) {
        const bool allUsers = root == HKEY_LOCAL_MACHINE;
        const auto& base = allUsers ? machine : user;
        auto label = std::wstring(allUsers ? L"HKLM" : L"HKCU") + L" EdgeUpdate WebView2 Runtime (pv)";
        std::wstring version;
        auto status = readVersion(root, runtimeKey, version);
        fs::path directory;
        if (SUCCEEDED(status)) {
            if (base.is_absolute()) {
                directory = base / L"Microsoft\\EdgeWebView\\Application" / version;
                label = directory.wstring();
            } else {
                status = HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND);
            }
        }
        result.push_back({std::move(label), std::move(directory), Candidate::Runtime, status});
    }
    result.push_back({L"WebView2Loader.dll (Microsoft Edge Beta, Dev or Canary)", {}, Candidate::EdgePreview});
    return result;
}

bool missingFile(HRESULT error)
{
    return error == notFound || error == HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND);
}

fs::path loaderPath()
{
    std::wstring module(32768, L'\0');
    const auto length = GetModuleFileNameW(nullptr, module.data(), static_cast<DWORD>(module.size()));
    if (!length || length >= module.size())
        return L"WebView2Loader.dll";
    module.resize(length);
    return fs::path(module).parent_path() / L"WebView2Loader.dll";
}

HMODULE loadLoader(const fs::path& path)
{
    auto module = LoadLibraryExW(L"WebView2Loader.dll", nullptr,
                                 LOAD_LIBRARY_SEARCH_APPLICATION_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!module && GetLastError() == ERROR_INVALID_PARAMETER && path.is_absolute())
        module = LoadLibraryExW(path.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    return module;
}

HMODULE loadLegacyEngine(const fs::path& path)
{
    auto module = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!module && GetLastError() == ERROR_INVALID_PARAMETER)
        module = LoadLibraryExW(path.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    return module;
}

class Startup : public std::enable_shared_from_this<Startup> {
public:
    Startup(HWND window, std::wstring profile, const fs::path& fixed, std::weak_ptr<int> alive,
            WebViewReady ready, WebViewFailed failed)
        : window_(window), profile_(std::move(profile)), alive_(std::move(alive)), ready_(std::move(ready)),
          failed_(std::move(failed)), candidates_(candidates(fixed)), legacy_(!fixed.empty()) {}

    void next()
    {
        while (index_ < candidates_.size() && !alive_.expired()) {
            const auto& candidate = candidates_[index_++];
            const auto completed = webCallback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler,
                                               HRESULT, ICoreWebView2Environment*>(
                IID_ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler,
                [self = shared_from_this(), label = candidate.label](HRESULT result, ICoreWebView2Environment* environment) {
                    if (!self->alive_.expired())
                        self->environmentReady(label, result, environment);
                    return S_OK;
                });
            const auto status = create(candidate, completed.get());
            if (SUCCEEDED(status))
                return;
            record(candidate.label, status);
        }
        if (alive_.expired())
            return;
        if (checkedLoader_ && !loader_)
            errors_ = webViewError(L"WebView2Loader.dll was not loaded from " + loaderPath().wstring(), loaderError_) +
                      L"\nKeep WebView2Loader.dll next to coremp.exe (extract the whole zip or reinstall).\n\n" + errors_;
        failed_(std::move(errors_), !legacy_ && loader_ && onlyMissing_);
    }

private:
    HWND window_;
    std::wstring profile_;
    std::weak_ptr<int> alive_;
    WebViewReady ready_;
    WebViewFailed failed_;
    std::vector<Candidate> candidates_;
    size_t index_ = 0;
    bool legacy_;
    bool onlyMissing_ = true;
    bool checkedLoader_ = false;
    HRESULT loaderError_ = S_OK;
    decltype(&CreateCoreWebView2EnvironmentWithOptions) loader_ = nullptr;
    std::wstring errors_;

    void record(const std::wstring& label, HRESULT status)
    {
        onlyMissing_ = onlyMissing_ && missingFile(status);
        if (!errors_.empty())
            errors_ += L"\n";
        errors_ += webViewError(label, status);
    }

    void environmentReady(const std::wstring& label, HRESULT status, ICoreWebView2Environment* environment)
    {
        if (FAILED(status) || !environment) {
            record(label, FAILED(status) ? status : E_POINTER);
            next();
            return;
        }

        const auto completed = webCallback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler,
                                           HRESULT, ICoreWebView2Controller*>(
            IID_ICoreWebView2CreateCoreWebView2ControllerCompletedHandler,
            [self = shared_from_this(), label](HRESULT result, ICoreWebView2Controller* controller) {
                if (self->alive_.expired())
                    return S_OK;
                if (FAILED(result) || !controller) {
                    self->stop(label + L" (controller)", FAILED(result) ? result : E_POINTER);
                } else if (const auto connected = self->ready_(controller); FAILED(connected)) {
                    self->stop(label + L" (embedded interface)", connected);
                }
                return S_OK;
            });
        status = environment->CreateCoreWebView2Controller(window_, completed.get());
        if (FAILED(status))
            stop(label + L" (controller)", status);
    }

    void stop(const std::wstring& label, HRESULT status)
    {
        record(label, status);
        failed_(std::move(errors_), false);
    }

    HRESULT create(const Candidate& candidate, ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler* completed)
    {
        if (FAILED(candidate.discovery))
            return candidate.discovery;

        constexpr auto previews = static_cast<COREWEBVIEW2_RELEASE_CHANNELS>(
            COREWEBVIEW2_RELEASE_CHANNELS_BETA | COREWEBVIEW2_RELEASE_CHANNELS_DEV | COREWEBVIEW2_RELEASE_CHANNELS_CANARY);
        const ComPtr<ICoreWebView2EnvironmentOptions> options(
            new Options(candidate.method == Candidate::EdgePreview ? previews : COREWEBVIEW2_RELEASE_CHANNELS_STABLE));

        if (candidate.method != Candidate::Legacy) {
            if (!candidate.directory.empty()) {
                const auto file = candidate.directory / L"msedgewebview2.exe";
                if (GetFileAttributesW(file.c_str()) == INVALID_FILE_ATTRIBUTES)
                    return HRESULT_FROM_WIN32(GetLastError());
            }
            if (!checkedLoader_) {
                checkedLoader_ = true;
                const auto module = loadLoader(loaderPath());
                if (module) {
                    loader_ = exported<decltype(loader_)>(module, "CreateCoreWebView2EnvironmentWithOptions");
                    if (!loader_) {
                        loaderError_ = HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
                        FreeLibrary(module);
                    }
                } else {
                    loaderError_ = HRESULT_FROM_WIN32(GetLastError());
                }
            }
            return loader_ ? loader_(candidate.directory.empty() ? nullptr : candidate.directory.c_str(),
                                     profile_.c_str(), options.get(), completed) : loaderError_;
        }

        const auto path = candidate.directory / engine;
        if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES)
            return HRESULT_FROM_WIN32(GetLastError());
        const auto module = loadLegacyEngine(path);
        if (!module)
            return HRESULT_FROM_WIN32(GetLastError());

        using Create = HRESULT(STDMETHODCALLTYPE*)(bool, int, PCWSTR, ICoreWebView2EnvironmentOptions*,
                                                   ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler*);
        const auto createEngine = exported<Create>(module, "CreateWebViewEnvironmentWithOptionsInternal");
        const auto result = createEngine ? createEngine(true, 1, profile_.c_str(), options.get(), completed)
            : HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
        if (FAILED(result))
            FreeLibrary(module);
        return result;
    }
};

}

std::wstring webViewError(std::wstring_view path, HRESULT error)
{
    wchar_t code[16]{};
    std::swprintf(code, std::size(code), L"0x%08lX", static_cast<unsigned long>(static_cast<DWORD>(error)));
    return std::wstring(path) + L" (" + code + L")";
}

void startWebView(HWND window, std::wstring profile, const std::wstring& fixed, std::weak_ptr<int> alive,
                  WebViewReady ready, WebViewFailed failed)
{
    std::make_shared<Startup>(window, std::move(profile), fixed, std::move(alive), std::move(ready),
                              std::move(failed))->next();
}

}
