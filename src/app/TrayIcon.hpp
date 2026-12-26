#pragma once

#include "common/WinHandle.hpp"

#include <windows.h>
#include <shellapi.h>

#include <string>

namespace cmonitor {

class TrayIcon {
public:
    TrayIcon() = default;
    ~TrayIcon();

    TrayIcon(const TrayIcon&) = delete;
    TrayIcon& operator=(const TrayIcon&) = delete;

    bool show(HWND hwnd,
              UINT callbackMsg,
              const std::wstring& configuredIconPath,
              const std::wstring& tooltip);

    void updateTooltip(const std::wstring& tooltip);
    void reloadIcon(const std::wstring& configuredIconPath);
    void readdAfterTaskbarRestart();
    void hide();

    bool isVisible() const noexcept { return visible_; }

private:
    static UniqueIcon loadBestIcon(const std::wstring& configuredIconPath);
    static void copyTooltip(NOTIFYICONDATAW& nid, const std::wstring& tooltip);

    HWND hwnd_ = nullptr;
    UINT callbackMsg_ = 0;
    UINT iconId_ = 1;
    std::wstring lastTooltip_;
    UniqueIcon icon_;
    bool visible_ = false;
};

} // namespace cmonitor
