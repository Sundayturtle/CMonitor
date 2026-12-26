#include "app/TrayIcon.hpp"

#include "common/Logger.hpp"
#include "common/Paths.hpp"
#include "common/StringUtils.hpp"

#include <shellapi.h>

#include <cwchar>

namespace cmonitor {

TrayIcon::~TrayIcon() {
    hide();
}

UniqueIcon TrayIcon::loadBestIcon(const std::wstring& configuredIconPath) {
    const int iconW = GetSystemMetrics(SM_CXSMICON);
    const int iconH = GetSystemMetrics(SM_CYSMICON);

    const std::wstring cleanedConfigured = stripQuotes(configuredIconPath);
    const auto customPath = resolveCustomTrayIconPath(
        cleanedConfigured, getExecutableDir(), getAppDataDir());
    if (!customPath.empty()) {
        HANDLE raw = LoadImageW(
            nullptr,
            customPath.c_str(),
            IMAGE_ICON,
            iconW > 0 ? iconW : 16,
            iconH > 0 ? iconH : 16,
            LR_LOADFROMFILE);
        if (raw) {
            Logger::instance().log(LogLevel::Info, L"TrayIcon",
                L"Loaded custom tray icon: " + customPath.wstring());
            return UniqueIcon(static_cast<HICON>(raw));
        }
        Logger::instance().logWin32Error(L"TrayIcon",
            L"LoadImageW(" + customPath.wstring() + L")", GetLastError());
    } else if (!cleanedConfigured.empty()) {
        Logger::instance().log(LogLevel::Warning, L"TrayIcon",
            L"Configured trayIconPath not found: " + cleanedConfigured + L"; using default icon.");
    }

    // Fallback: built-in Windows monitor stock icon (sharp at every DPI).
    SHSTOCKICONINFO sii{};
    sii.cbSize = sizeof(sii);
    if (SUCCEEDED(SHGetStockIconInfo(SIID_DESKTOPPC, SHGSI_ICON | SHGSI_SMALLICON, &sii)) &&
        sii.hIcon != nullptr) {
        return UniqueIcon(sii.hIcon);
    }

    // Ultimate fallback: copy the generic application icon so UniqueIcon owns it safely.
    HICON generic = LoadIconW(nullptr, IDI_APPLICATION);
    return UniqueIcon(generic ? CopyIcon(generic) : nullptr);
}

void TrayIcon::copyTooltip(NOTIFYICONDATAW& nid, const std::wstring& tooltip) {
    std::wcsncpy(nid.szTip, tooltip.c_str(), std::size(nid.szTip) - 1);
    nid.szTip[std::size(nid.szTip) - 1] = L'\0';
}

bool TrayIcon::show(HWND hwnd,
                    UINT callbackMsg,
                    const std::wstring& configuredIconPath,
                    const std::wstring& tooltip) {
    if (!hwnd) {
        return false;
    }

    hwnd_ = hwnd;
    callbackMsg_ = callbackMsg;
    lastTooltip_ = tooltip;
    icon_ = loadBestIcon(configuredIconPath);

    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = iconId_;
    nid.uFlags = NIF_MESSAGE | NIF_TIP | (icon_ ? NIF_ICON : 0);
    nid.uCallbackMessage = callbackMsg_;
    nid.hIcon = icon_.get();
    copyTooltip(nid, lastTooltip_);

    const DWORD msg = visible_ ? NIM_MODIFY : NIM_ADD;
    if (!Shell_NotifyIconW(msg, &nid)) {
        // Retry with NIM_ADD if NIM_MODIFY failed (e.g., taskbar restarted).
        if (visible_ && Shell_NotifyIconW(NIM_ADD, &nid)) {
            visible_ = true;
            return true;
        }
        Logger::instance().logWin32Error(L"TrayIcon", L"Shell_NotifyIconW", GetLastError());
        return false;
    }

    visible_ = true;
    return true;
}

void TrayIcon::updateTooltip(const std::wstring& tooltip) {
    lastTooltip_ = tooltip;
    if (!visible_ || !hwnd_) {
        return;
    }
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = iconId_;
    nid.uFlags = NIF_TIP;
    copyTooltip(nid, lastTooltip_);
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void TrayIcon::reloadIcon(const std::wstring& configuredIconPath) {
    if (!visible_ || !hwnd_) {
        return;
    }
    icon_ = loadBestIcon(configuredIconPath);
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = iconId_;
    nid.uFlags = NIF_ICON;
    nid.hIcon = icon_.get();
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void TrayIcon::readdAfterTaskbarRestart() {
    if (!hwnd_ || !visible_) {
        return;
    }
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = iconId_;
    nid.uFlags = NIF_MESSAGE | NIF_TIP | (icon_ ? NIF_ICON : 0);
    nid.uCallbackMessage = callbackMsg_;
    nid.hIcon = icon_.get();
    copyTooltip(nid, lastTooltip_);
    if (Shell_NotifyIconW(NIM_ADD, &nid) || Shell_NotifyIconW(NIM_MODIFY, &nid)) {
        visible_ = true;
    } else {
        visible_ = false;
        Logger::instance().logWin32Error(L"TrayIcon", L"Shell_NotifyIconW(readd)", GetLastError());
    }
}

void TrayIcon::hide() {
    if (!visible_ || !hwnd_) {
        return;
    }
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = iconId_;
    Shell_NotifyIconW(NIM_DELETE, &nid);
    visible_ = false;
}

} // namespace cmonitor
