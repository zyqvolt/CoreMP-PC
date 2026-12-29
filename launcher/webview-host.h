#pragma once

#include <WebView2.h>

#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

namespace saol {

template<class Interface>
struct Release {
    void operator()(Interface* object) const { object->Release(); }
};

template<class Interface>
using ComPtr = std::unique_ptr<Interface, Release<Interface>>;

template<class Interface, class First, class Second>
class WebViewCallback final : public Interface {
public:
    using Function = std::function<HRESULT(First, Second)>;

    WebViewCallback(REFIID iid, Function invoke) : iid_(iid), invoke_(std::move(invoke)) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override
    {
        if (!object)
            return E_POINTER;
        *object = nullptr;
        if (iid != iid_ && iid != IID_IUnknown)
            return E_NOINTERFACE;
        *object = static_cast<Interface*>(this);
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

    HRESULT STDMETHODCALLTYPE Invoke(First first, Second second) override
    {
        try {
            return invoke_(first, second);
        } catch (...) {
            return E_FAIL;
        }
    }

private:
    IID iid_;
    Function invoke_;
    ULONG refs_ = 1;
};

template<class Interface, class First, class Second, class Function>
ComPtr<Interface> webCallback(REFIID iid, Function invoke)
{
    return ComPtr<Interface>(new WebViewCallback<Interface, First, Second>(iid, std::move(invoke)));
}

template<class Call>
Call exported(HMODULE library, const char* name)
{
    const auto symbol = GetProcAddress(library, name);
    Call call = nullptr;
    static_assert(sizeof(call) == sizeof(symbol));
    std::memcpy(&call, &symbol, sizeof(call));
    return call;
}

inline constexpr wchar_t browserArguments[] =
    L"--disable-background-networking --disable-features=msSmartScreenProtection "
    L"--host-resolver-rules=\"MAP * ~NOTFOUND\"";

using WebViewReady = std::function<HRESULT(ICoreWebView2Controller*)>;
using WebViewFailed = std::function<void(std::wstring, bool)>;

void startWebView(HWND window, std::wstring profile, const std::wstring& fixed, std::weak_ptr<int> alive,
                  WebViewReady ready, WebViewFailed failed);

std::wstring webViewError(std::wstring_view path, HRESULT error);

}
