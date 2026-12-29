#include "browser.h"
#include "runtime.h"
#include "webview-host.h"

#include <dwmapi.h>
#include <objbase.h>
#include <wincrypt.h>
#include <windowsx.h>

#ifdef COREMP_WITH_WEBVIEW
#include <webview.h>
#endif

#include <algorithm>
#include <utility>

namespace saol {
namespace {

constexpr wchar_t title[] = L"Core Multiplayer";
constexpr UINT webViewUnavailable = WM_APP + 1;

COLORREF surface(bool light) { return light ? RGB(250, 250, 250) : RGB(33, 33, 33); }

template<class Interface>
std::wstring readWebString(Interface* object, HRESULT (STDMETHODCALLTYPE Interface::*read)(LPWSTR*))
{
    wchar_t* raw = nullptr;
    if (FAILED((object->*read)(&raw)) || !raw)
        return {};
    const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> text(raw, CoTaskMemFree);
    return text.get();
}

}

std::wstring widen(std::string_view text, UINT codePage)
{
    if (text.empty())
        return {};
    const auto flags = codePage == CP_UTF8 ? MB_ERR_INVALID_CHARS : 0;
    const int n = MultiByteToWideChar(codePage, flags, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (!n)
        return {};
    std::wstring value(n, L'\0');
    MultiByteToWideChar(codePage, flags, text.data(), static_cast<int>(text.size()), value.data(), n);
    return value;
}

std::string utf8(std::wstring_view text)
{
    if (text.empty())
        return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    if (!n)
        return {};
    std::string value(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), value.data(), n, nullptr, nullptr);
    return value;
}

std::string resource(HINSTANCE instance, int id)
{
    const auto source = FindResourceW(instance, MAKEINTRESOURCEW(id), RT_RCDATA);
    const auto resource = source ? LoadResource(instance, source) : nullptr;
    const auto data = resource ? static_cast<const char*>(LockResource(resource)) : nullptr;
    return data ? std::string(data, SizeofResource(instance, source)) : std::string();
}

std::string dataUrl(std::string_view bytes, const char* mime)
{
    if (bytes.empty())
        return {};
    const auto input = reinterpret_cast<const BYTE*>(bytes.data());
    const DWORD size = static_cast<DWORD>(bytes.size()), flags = CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF;
    DWORD length = 0;
    if (!CryptBinaryToStringA(input, size, flags, nullptr, &length))
        return {};
    std::string encoded(length, '\0');
    if (!CryptBinaryToStringA(input, size, flags, encoded.data(), &length))
        return {};
    encoded.resize(length);
    return std::string("data:") + mime + ";base64," + encoded;
}

Browser::Browser(HINSTANCE instance, Message message, WindowEvent event)
    : instance_(instance), message_(std::move(message)), event_(std::move(event)) {}

Browser::~Browser()
{
    if (window_)
        DestroyWindow(window_);
}

bool Browser::open(int show, const std::wstring& profile, const std::wstring& fixed, const std::wstring& html)
{
    initialShow_ = show == SW_HIDE ? SW_SHOWNORMAL : show;
    WNDCLASSEXW type{};
    type.cbSize = sizeof(type);
    type.hInstance = instance_;
    type.lpszClassName = L"CoreMPWindow";
    type.lpfnWndProc = procedure;
    type.style = CS_DBLCLKS;
    type.hIcon = LoadIconW(instance_, MAKEINTRESOURCEW(1));
    type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    if (!RegisterClassExW(&type))
        return false;

    RECT available{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &available, 0);
    const auto dpi = scale(96);
    const int width = std::min<LONG>(MulDiv(1232, dpi, 96), available.right - available.left);
    const int height = std::min<LONG>(MulDiv(786, dpi, 96), available.bottom - available.top);
    window_ = CreateWindowExW(0, type.lpszClassName, title, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                              CW_USEDEFAULT, CW_USEDEFAULT, width, height, nullptr, nullptr, instance_, this);
    if (!window_)
        return false;
    const auto corners = DWMWCP_ROUND;
    nativeCorners_ = SUCCEEDED(DwmSetWindowAttribute(window_, DWMWA_WINDOW_CORNER_PREFERENCE, &corners, sizeof(corners)));
    const DWORD color = DWMWA_COLOR_NONE;
    DwmSetWindowAttribute(window_, DWMWA_BORDER_COLOR, &color, sizeof(color));
    SetWindowPos(window_, nullptr, 0, 0, 0, 0,
                 SWP_NOSIZE | SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    setLight(light_);
    resize();

#ifdef COREMP_WITH_WEBVIEW
    if (fixed.empty()) {
        pane_ = CreateWindowExW(0, L"STATIC", nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN,
                                0, 0, 0, 0, window_, nullptr, instance_, nullptr);
        if (pane_) {
            resize();
            SetEnvironmentVariableW(L"WEBVIEW2_USER_DATA_FOLDER", profile.c_str());
            SetEnvironmentVariableW(L"WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS", browserArguments);
            upstream_ = webview_create(0, pane_);
            if (upstream_) {
                const auto result = webview_bind(upstream_, "corempNative", [](const char* id, const char* arguments, void* data) {
                    const auto app = static_cast<Browser*>(data);
                    std::string_view input(arguments);
                    if (app->loaded_ && app->view_ &&
                        input.size() > 2 && input.size() <= 65536 && input.front() == '[' && input.back() == ']')
                        app->message_(std::string(input.substr(1, input.size() - 2)));
                    webview_return(app->upstream_, id, 0, "null");
                }, this);
                const auto controller = static_cast<ICoreWebView2Controller*>(
                    webview_get_native_handle(upstream_, WEBVIEW_NATIVE_HANDLE_KIND_BROWSER_CONTROLLER));
                if (result == WEBVIEW_ERROR_OK && controller) {
                    const auto status = connect(controller, html);
                    if (SUCCEEDED(status))
                        return true;
                    startupFailed(webViewError(L"webview (embedded interface)", status), false);
                    return true;
                }
                webview_destroy(upstream_);
                upstream_ = nullptr;
            }
            DestroyWindow(pane_);
            pane_ = nullptr;
        }
    }
#endif

    startWebView(window_, profile, fixed, alive_,
                 [this, html](ICoreWebView2Controller* controller) { return connect(controller, html); },
                 [this](std::wstring error, bool offerInstall) { startupFailed(std::move(error), offerInstall); });
    return true;
}

HRESULT Browser::connect(ICoreWebView2Controller* controller, const std::wstring& html)
{
    controller->AddRef();
    controller_ = controller;
    auto result = controller_->get_CoreWebView2(&view_);
    if (FAILED(result) || !view_)
        return FAILED(result) ? result : E_POINTER;

    ICoreWebView2Settings* settings = nullptr;
    result = view_->get_Settings(&settings);
    if (FAILED(result) || !settings)
        return FAILED(result) ? result : E_POINTER;
    const ComPtr<ICoreWebView2Settings> release(settings);
    settings->put_AreDefaultScriptDialogsEnabled(FALSE);
    settings->put_IsStatusBarEnabled(FALSE);
    settings->put_AreDevToolsEnabled(FALSE);
    settings->put_AreDefaultContextMenusEnabled(FALSE);
    settings->put_AreHostObjectsAllowed(FALSE);
    settings->put_IsZoomControlEnabled(FALSE);
    ICoreWebView2Settings3* accelerators = nullptr;
    if (SUCCEEDED(settings->QueryInterface(IID_ICoreWebView2Settings3, reinterpret_cast<void**>(&accelerators)))) {
        accelerators->put_AreBrowserAcceleratorKeysEnabled(FALSE);
        accelerators->Release();
    }
    ICoreWebView2Settings9* newer = nullptr;
    if (SUCCEEDED(settings->QueryInterface(IID_ICoreWebView2Settings9, reinterpret_cast<void**>(&newer)))) {
        dragRegions_ = SUCCEEDED(newer->put_IsNonClientRegionSupportEnabled(TRUE));
        newer->Release();
    }

    setLight(light_);
    resize();
    controller_->put_IsVisible(TRUE);

    const std::weak_ptr<int> alive = alive_;
    const auto navigation = webCallback<ICoreWebView2NavigationStartingEventHandler, ICoreWebView2*,
                                        ICoreWebView2NavigationStartingEventArgs*>(
        IID_ICoreWebView2NavigationStartingEventHandler, [this, alive](auto*, auto* args) {
            if (alive.expired() || loaded_)
                return args->put_Cancel(TRUE);
            const auto uri = readWebString(args, &ICoreWebView2NavigationStartingEventArgs::get_Uri);
            if (uri != L"about:blank" && uri.compare(0, 15, L"data:text/html;") != 0 &&
                uri.compare(0, 15, L"data:text/html,") != 0)
                return args->put_Cancel(TRUE);
            loaded_ = true;
            return S_OK;
        });
    EventRegistrationToken token{};
    result = view_->add_NavigationStarting(navigation.get(), &token);
    if (FAILED(result))
        return result;
    const auto completed = webCallback<ICoreWebView2NavigationCompletedEventHandler, ICoreWebView2*,
                                       ICoreWebView2NavigationCompletedEventArgs*>(
        IID_ICoreWebView2NavigationCompletedEventHandler, [this, alive](auto*, auto* args) {
            if (alive.expired() || IsWindowVisible(window_))
                return S_OK;
            BOOL success = FALSE;
            if (SUCCEEDED(args->get_IsSuccess(&success)) && success && loaded_)
                ShowWindow(window_, initialShow_);
            else
                startupFailed(L"WebView2 could not display the launcher interface.", false);
            return S_OK;
        });
    result = view_->add_NavigationCompleted(completed.get(), &token);
    if (FAILED(result))
        return result;
    const auto popup = webCallback<ICoreWebView2NewWindowRequestedEventHandler, ICoreWebView2*,
                                   ICoreWebView2NewWindowRequestedEventArgs*>(
        IID_ICoreWebView2NewWindowRequestedEventHandler, [](auto*, auto* args) { return args->put_Handled(TRUE); });
    result = view_->add_NewWindowRequested(popup.get(), &token);
    if (FAILED(result))
        return result;
    if (upstream_)
        return view_->NavigateToString(html.c_str());
    const auto messages = webCallback<ICoreWebView2WebMessageReceivedEventHandler, ICoreWebView2*,
                                      ICoreWebView2WebMessageReceivedEventArgs*>(
        IID_ICoreWebView2WebMessageReceivedEventHandler, [this, alive](auto*, auto* args) {
            if (!alive.expired() && loaded_) {
                auto request = readWebString(args, &ICoreWebView2WebMessageReceivedEventArgs::get_WebMessageAsJson);
                if (request.size() <= 65536)
                    message_(utf8(request));
            }
            return S_OK;
        });
    result = view_->add_WebMessageReceived(messages.get(), &token);
    return FAILED(result) ? result : view_->NavigateToString(html.c_str());
}

void Browser::publish(const std::string& json) const
{
    if (loaded_ && view_) {
        const auto text = widen(json);
        if (!text.empty())
            view_->PostWebMessageAsJson(text.c_str());
    }
}

void Browser::setLight(bool light)
{
    light_ = light;
    const BOOL dark = !light;
    if (window_) {
        if (FAILED(DwmSetWindowAttribute(window_, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark))))
            DwmSetWindowAttribute(window_, 19, &dark, sizeof(dark));
        InvalidateRect(window_, nullptr, FALSE);
    }
    ICoreWebView2Controller2* newer = nullptr;
    if (controller_ && SUCCEEDED(controller_->QueryInterface(IID_ICoreWebView2Controller2, reinterpret_cast<void**>(&newer)))) {
        const auto color = surface(light);
        newer->put_DefaultBackgroundColor({255, GetRValue(color), GetGValue(color), GetBValue(color)});
        newer->Release();
    }
}

void Browser::windowCommand(std::string_view command)
{
    if (command == "close")
        PostMessageW(window_, WM_CLOSE, 0, 0);
    else if (command == "minimize")
        ShowWindow(window_, SW_MINIMIZE);
    else if (command == "maximize")
        ShowWindow(window_, IsZoomed(window_) ? SW_RESTORE : SW_MAXIMIZE);
    else if (command == "drag" && !dragRegions_) {
        POINT cursor{};
        if (GetCursorPos(&cursor) && GetAsyncKeyState(VK_LBUTTON) < 0) {
            ReleaseCapture();
            PostMessageW(window_, WM_NCLBUTTONDOWN, HTCAPTION, MAKELPARAM(cursor.x, cursor.y));
        }
    }
}

int Browser::scale(int logical) const
{
    const auto user = GetModuleHandleW(L"user32.dll");
    using ForWindow = UINT (WINAPI*)(HWND);
    using ForSystem = UINT (WINAPI*)();
    static const auto windowDpi = exported<ForWindow>(user, "GetDpiForWindow");
    static const auto systemDpi = exported<ForSystem>(user, "GetDpiForSystem");
    UINT dpi = window_ && windowDpi ? windowDpi(window_) : systemDpi ? systemDpi() : 0;
    if (!dpi) {
        const auto dc = GetDC(nullptr);
        dpi = dc ? GetDeviceCaps(dc, LOGPIXELSX) : 96;
        if (dc)
            ReleaseDC(nullptr, dc);
    }
    return MulDiv(logical, dpi, 96);
}

void Browser::resize()
{
    const bool maximized = IsZoomed(window_);
    RECT area{};
    GetClientRect(window_, &area);
    if (!nativeCorners_) {
        const int width = maximized ? 0 : area.right, height = maximized ? 0 : area.bottom, radius = scale(16);
        if (width != regionWidth_ || height != regionHeight_ || radius != regionRadius_) {
            regionWidth_ = width;
            regionHeight_ = height;
            regionRadius_ = radius;
            const auto region = maximized ? nullptr : CreateRoundRectRgn(0, 0, width + 1, height + 1, radius, radius);
            if (!SetWindowRgn(window_, region, TRUE) && region)
                DeleteObject(region);
        }
    }
    if (!maximized)
        InflateRect(&area, -scale(5), -scale(5));
    if (pane_) {
        SetWindowPos(pane_, nullptr, area.left, area.top, area.right - area.left, area.bottom - area.top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        GetClientRect(pane_, &area);
    }
    if (controller_)
        controller_->put_Bounds(area);
}

void Browser::close()
{
    alive_.reset();
    loaded_ = false;
    if (controller_) {
        if (!upstream_)
            controller_->Close();
        controller_->Release();
        controller_ = nullptr;
    }
    if (view_) {
        view_->Release();
        view_ = nullptr;
    }
#ifdef COREMP_WITH_WEBVIEW
    if (upstream_) {
        webview_destroy(upstream_);
        upstream_ = nullptr;
    }
#endif
}

void Browser::setMinimized(bool minimized)
{
    if (minimized_ == minimized)
        return;
    minimized_ = minimized;
    if (controller_)
        controller_->put_IsVisible(!minimized);
    ICoreWebView2_19* memory = nullptr;
    if (view_ && SUCCEEDED(view_->QueryInterface(IID_ICoreWebView2_19, reinterpret_cast<void**>(&memory)))) {
        memory->put_MemoryUsageTargetLevel(minimized ? COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_LOW :
                                                       COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_NORMAL);
        memory->Release();
    }
}

void Browser::startupFailed(std::wstring error, bool offerInstall)
{
    startupError_ = std::move(error);
    offerInstall_ = offerInstall;
    PostMessageW(window_, webViewUnavailable, 0, 0);
}

void Browser::unavailable()
{
    const auto details = L"\n\n" + startupError_;
    if (offerInstall_) {
        const auto message = L"The Microsoft Edge WebView2 Runtime is missing. Download and run Microsoft's installer?" + details;
        if (MessageBoxW(window_, message.c_str(), title, MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES) {
            ShowWindow(window_, SW_HIDE);
            try {
                if (installEvergreen())
                    MessageBoxW(window_, L"WebView2 installation finished. Reopen Core Multiplayer.", title, MB_OK | MB_ICONINFORMATION);
            } catch (const std::exception& error) {
                MessageBoxW(window_, widen(error.what()).c_str(), title, MB_OK | MB_ICONERROR);
            }
        }
    } else {
        const auto message = L"Core Multiplayer could not start WebView2." + details;
        MessageBoxW(window_, message.c_str(), title, MB_OK | MB_ICONERROR);
    }
    PostMessageW(window_, WM_CLOSE, 0, 0);
}

LRESULT CALLBACK Browser::procedure(HWND window, UINT message, WPARAM w, LPARAM l)
{
    auto browser = reinterpret_cast<Browser*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        browser = static_cast<Browser*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        browser->window_ = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(browser));
    }
    if (!browser)
        return DefWindowProcW(window, message, w, l);
    switch (message) {
    case WM_NCCALCSIZE: {
        auto& client = w ? reinterpret_cast<NCCALCSIZE_PARAMS*>(l)->rgrc[0] : *reinterpret_cast<RECT*>(l);
        MONITORINFO monitor{sizeof(monitor), {}, {}, 0};
        if (IsZoomed(window) && GetMonitorInfoW(MonitorFromRect(&client, MONITOR_DEFAULTTONEAREST), &monitor))
            IntersectRect(&client, &client, &monitor.rcWork);
        return 0;
    }
    case WM_NCPAINT: return 0;
    case WM_NCACTIVATE: return DefWindowProcW(window, message, w, -1);
    case WM_NCRBUTTONUP:
    case WM_CONTEXTMENU: return 0;
    case WM_SYSCOMMAND:
        if ((w & 0xfff0) == SC_MOUSEMENU || (w & 0xfff0) == SC_KEYMENU)
            return 0;
        break;
    case WM_NCHITTEST: {
        POINT point{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        ScreenToClient(window, &point);
        RECT area{};
        GetClientRect(window, &area);
        if (!IsZoomed(window)) {
            const int edge = browser->scale(5);
            const bool left = point.x < edge, right = point.x >= area.right - edge;
            if (point.y < edge)
                return left ? HTTOPLEFT : right ? HTTOPRIGHT : HTTOP;
            if (point.y >= area.bottom - edge)
                return left ? HTBOTTOMLEFT : right ? HTBOTTOMRIGHT : HTBOTTOM;
            if (left || right)
                return left ? HTLEFT : HTRIGHT;
        }
        return HTCLIENT;
    }
    case WM_GETMINMAXINFO: {
        auto& info = *reinterpret_cast<MINMAXINFO*>(l);
        info.ptMinTrackSize = {browser->scale(540), browser->scale(480)};
        return 0;
    }
    case WM_DPICHANGED: {
        const auto& area = *reinterpret_cast<const RECT*>(l);
        SetWindowPos(window, nullptr, area.left, area.top, area.right - area.left,
                     area.bottom - area.top, SWP_NOZORDER | SWP_NOACTIVATE);
        browser->resize();
        return 0;
    }
    case WM_SIZE:
        browser->setMinimized(w == SIZE_MINIMIZED);
        if (w != SIZE_MINIMIZED)
            browser->resize();
        return 0;
    case WM_MOVE:
    case WM_MOVING:
        if (browser->controller_)
            browser->controller_->NotifyParentWindowPositionChanged();
        break;
    case WM_SETFOCUS:
        if (browser->controller_)
            browser->controller_->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
        break;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        const auto dc = BeginPaint(window, &paint);
        const auto brush = CreateSolidBrush(surface(browser->light_));
        FillRect(dc, &paint.rcPaint, brush);
        DeleteObject(brush);
        EndPaint(window, &paint);
        return 0;
    }
    case webViewUnavailable:
        browser->unavailable();
        return 0;
    case WM_CLOSE:
        if (browser->event_(message))
            return 0;
        browser->close();
        break;
    case WM_SETTINGCHANGE:
    case WM_THEMECHANGED:
    case WM_TIMER:
        browser->event_(message);
        break;
    case WM_DESTROY:
        browser->close();
        browser->window_ = nullptr;
        PostQuitMessage(browser->startupError_.empty() ? 0 : 1);
        return 0;
    }
    return DefWindowProcW(window, message, w, l);
}

}
