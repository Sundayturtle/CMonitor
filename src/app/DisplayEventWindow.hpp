#pragma once

#include <windows.h>

#include <atomic>
#include <functional>
#include <string>

namespace cmonitor {

class DisplayEventWindow {
public:
    static constexpr UINT kTrayCallbackMsg = WM_APP + 102;

    struct Callbacks {
        std::function<void()> onDisplayChange;
        std::function<void()> onSessionEnding;
        std::function<void(UINT trayEvent)> onTrayMessage;
        std::function<void()> onTaskbarCreated;
        std::function<void()> onCustomNotify;
    };

    explicit DisplayEventWindow(Callbacks callbacks, UINT debounceMs = 500);
    ~DisplayEventWindow();

    DisplayEventWindow(const DisplayEventWindow&) = delete;
    DisplayEventWindow& operator=(const DisplayEventWindow&) = delete;

    bool create();
    void destroy();
    void requestQuit();
    void requestNotify();
    void runMessageLoop();

    HWND hwnd() const noexcept { return hwnd_.load(); }

private:
    static LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT handleMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    void fireSessionEndingOnce();

    Callbacks callbacks_;
    UINT debounceMs_ = 500;
    UINT taskbarCreatedMsg_ = 0;
    std::wstring className_;
    std::atomic<HWND> hwnd_{nullptr};
    std::atomic<bool> sessionEndingFired_{false};
};

} // namespace cmonitor
