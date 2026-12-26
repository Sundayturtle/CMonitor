#include "app/DisplayEventWindow.hpp"

#include "common/Logger.hpp"

namespace cmonitor {
namespace {

constexpr UINT_PTR kDebounceTimerId = 1;
constexpr UINT kWmAppQuit = WM_APP + 101;
constexpr UINT kWmAppCustomNotify = WM_APP + 103;

} // namespace

DisplayEventWindow::DisplayEventWindow(Callbacks callbacks, UINT debounceMs)
    : callbacks_(std::move(callbacks)),
      debounceMs_(debounceMs > 0 ? debounceMs : 50) {}

DisplayEventWindow::~DisplayEventWindow() {
    destroy();
}

bool DisplayEventWindow::create() {
    if (hwnd_.load() != nullptr) {
        return true;
    }

    sessionEndingFired_.store(false);
    taskbarCreatedMsg_ = RegisterWindowMessageW(L"TaskbarCreated");
    className_ = L"CMonitorHiddenEventWnd_" +
                 std::to_wstring(reinterpret_cast<uintptr_t>(this));

    HINSTANCE hInst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &DisplayEventWindow::wndProc;
    wc.hInstance = hInst;
    wc.lpszClassName = className_.c_str();

    if (RegisterClassExW(&wc) == 0) {
        const DWORD err = GetLastError();
        if (err != ERROR_CLASS_ALREADY_EXISTS) {
            Logger::instance().logWin32Error(L"DisplayEventWindow", L"RegisterClassExW", err);
            return false;
        }
    }

    // Use a hidden top-level tool window (NOT HWND_MESSAGE) so Windows delivers
    // broadcast WM_DISPLAYCHANGE, WM_QUERYENDSESSION, WM_ENDSESSION, and TaskbarCreated.
    HWND hwnd = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        className_.c_str(),
        L"CMonitorEventWindow",
        WS_OVERLAPPED,
        0, 0, 0, 0,
        nullptr,
        nullptr,
        hInst,
        this);

    if (!hwnd) {
        Logger::instance().logWin32Error(L"DisplayEventWindow", L"CreateWindowExW", GetLastError());
        UnregisterClassW(className_.c_str(), hInst);
        className_.clear();
        return false;
    }

    hwnd_.store(hwnd);
    return true;
}

void DisplayEventWindow::destroy() {
    HWND hwnd = hwnd_.exchange(nullptr);
    if (hwnd) {
        KillTimer(hwnd, kDebounceTimerId);
        DestroyWindow(hwnd);
    }
    if (!className_.empty()) {
        UnregisterClassW(className_.c_str(), GetModuleHandleW(nullptr));
        className_.clear();
    }
}

void DisplayEventWindow::requestQuit() {
    HWND hwnd = hwnd_.load();
    if (hwnd) {
        PostMessageW(hwnd, kWmAppQuit, 0, 0);
    }
}

void DisplayEventWindow::requestNotify() {
    HWND hwnd = hwnd_.load();
    if (hwnd) {
        PostMessageW(hwnd, kWmAppCustomNotify, 0, 0);
    }
}

void DisplayEventWindow::runMessageLoop() {
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

void DisplayEventWindow::fireSessionEndingOnce() {
    if (!sessionEndingFired_.exchange(true) && callbacks_.onSessionEnding) {
        callbacks_.onSessionEnding();
    }
}

LRESULT CALLBACK DisplayEventWindow::wndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    DisplayEventWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        self = static_cast<DisplayEventWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<DisplayEventWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }

    if (self) {
        return self->handleMessage(hwnd, msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT DisplayEventWindow::handleMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (taskbarCreatedMsg_ != 0 && msg == taskbarCreatedMsg_) {
        if (callbacks_.onTaskbarCreated) {
            callbacks_.onTaskbarCreated();
        }
        return 0;
    }

    switch (msg) {
        case WM_DISPLAYCHANGE:
            // Debounce rapid bursts of display-change notifications.
            SetTimer(hwnd, kDebounceTimerId, debounceMs_, nullptr);
            return 0;

        case WM_TIMER:
            if (wParam == kDebounceTimerId) {
                KillTimer(hwnd, kDebounceTimerId);
                if (callbacks_.onDisplayChange) {
                    callbacks_.onDisplayChange();
                }
                return 0;
            }
            break;

        case WM_QUERYENDSESSION:
            fireSessionEndingOnce();
            return TRUE;

        case WM_ENDSESSION:
            if (wParam == TRUE) {
                fireSessionEndingOnce();
                PostQuitMessage(0);
            }
            return 0;

        case kTrayCallbackMsg:
            if (callbacks_.onTrayMessage) {
                callbacks_.onTrayMessage(static_cast<UINT>(LOWORD(lParam)));
            }
            return 0;

        case kWmAppCustomNotify:
            if (callbacks_.onCustomNotify) {
                callbacks_.onCustomNotify();
            }
            return 0;

        case kWmAppQuit:
            PostQuitMessage(0);
            return 0;

        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace cmonitor
