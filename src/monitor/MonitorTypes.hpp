#pragma once

#include "common/I18n.hpp"

#include <windows.h>

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace cmonitor {

struct MonitorInfo {
    int index = 0; // 1-based display index
    std::wstring devicePath;
    std::wstring friendlyName;
    std::wstring gdiDeviceName;
    UINT32 width = 0;
    UINT32 height = 0;
    double refreshRateHz = 0.0;
    LONG posX = 0;
    LONG posY = 0;
    bool isPrimary = false;
    LUID adapterId{};
    UINT32 sourceId = 0;
    UINT32 targetId = 0;
};

struct SavedSourcePosition {
    std::wstring devicePath;
    LONG posX = 0;
    LONG posY = 0;
};

struct DisplaySnapshot {
    std::wstring originalPrimaryDevicePath;
    std::wstring activeMonitorDevicePath;
    std::vector<SavedSourcePosition> originalPositions;
    std::vector<DISPLAYCONFIG_PATH_INFO> paths;
    std::vector<DISPLAYCONFIG_MODE_INFO> modes;
};

struct MonitorOpResult {
    bool ok = false;
    LONG win32Error = ERROR_SUCCESS;
    bool warning = false;
    std::wstring message;
};

inline std::wstring formatRefreshRate(double hz) {
    if (hz <= 0.0 || !std::isfinite(hz)) {
        return L"?";
    }
    const double rounded = std::round(hz);
    wchar_t buf[32]{};
    if (std::fabs(hz - rounded) < 0.05) {
        std::swprintf(buf, 32, L"%.0f", rounded);
    } else {
        std::swprintf(buf, 32, L"%.2f", hz);
    }
    return buf;
}

inline std::wstring formatMonitorLabel(const MonitorInfo& m, Language lang) {
    const UiStrings& s = uiStrings(lang);
    std::wstring label = L"Monitor " + std::to_wstring(m.index) + L" \u2014 ";
    label += m.friendlyName.empty() ? m.gdiDeviceName : m.friendlyName;
    label += L" (" + std::to_wstring(m.width) + L"x" + std::to_wstring(m.height);
    label += L" @ " + formatRefreshRate(m.refreshRateHz) + L" " + s.hzUnit + L")";
    if (m.isPrimary) {
        label += L" ";
        label += s.primaryTag;
    }
    return label;
}

inline std::wstring formatMonitorLabel(const MonitorInfo& m) {
    return formatMonitorLabel(m, getActiveLanguage());
}

} // namespace cmonitor
