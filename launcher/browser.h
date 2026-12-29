#pragma once

#include <windows.h>

#include <functional>
#include <memory>
#include <string>

struct ICoreWebView2Controller;
struct ICoreWebView2;

namespace saol {

std::wstring widen(std::string_view text, UINT codePage = CP_UTF8);
std::string utf8(std::wstring_view text);
std::string resource(HINSTANCE instance, int id);
std::string dataUrl(std::string_view bytes, const char* mime);

class Browser {
public:
    using Message = std::function<void(std::string)>;
    using WindowEvent = std::function<bool(UINT)>;

    Browser(HINSTANCE instance, Message message, WindowEvent event);
    ~Browser();

    bool open(int show, const std::wstring& profile, const std::wstring& fixed, const std::wstring& html);
    void publish(const std::string& json) const;
    void setLight(bool light);
    void windowCommand(std::string_view command);
    HWND window() const { return window_; }
    bool draggable() const { return dragRegions_; }

private:
    HINSTANCE instance_;
    HWND window_ = nullptr, pane_ = nullptr;
    void* upstream_ = nullptr;
    Message message_;
    WindowEvent event_;
    ICoreWebView2Controller* controller_ = nullptr;
    ICoreWebView2* view_ = nullptr;
    std::shared_ptr<int> alive_ = std::make_shared<int>(0);
    bool dragRegions_ = false, nativeCorners_ = true, light_ = false, loaded_ = false;
    bool minimized_ = false;
    int initialShow_ = SW_SHOWNORMAL;
    std::wstring startupError_;
    bool offerInstall_ = false;
    int regionWidth_ = 0, regionHeight_ = 0, regionRadius_ = 0;

    static LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM w, LPARAM l);
    int scale(int logical) const;
    void resize();
    void setMinimized(bool minimized);
    HRESULT connect(ICoreWebView2Controller* controller, const std::wstring& html);
    void close();
    void startupFailed(std::wstring error, bool offerInstall);
    void unavailable();
};

}
