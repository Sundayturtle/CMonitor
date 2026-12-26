#pragma once

#include "monitor/MonitorTypes.hpp"

#include <windows.h>

#include <filesystem>
#include <string>
#include <vector>

namespace cmonitor {

struct ShellOpResult {
    bool ok = false;
    LONG win32Error = ERROR_SUCCESS;
    std::wstring message;
};

struct ShellRegistryPaths {
    std::wstring classesSubKey = L"Software\\Classes";
    std::wstring runSubKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
    std::wstring menuStoreKeyName = L"CMonitor.Menu";
    std::wstring runValueName = L"CMonitor";
};

class ShellIntegration {
public:
    explicit ShellIntegration(ShellRegistryPaths paths = {});

    ShellOpResult install(const std::filesystem::path& exePath,
                          const std::vector<MonitorInfo>& monitors,
                          const std::wstring& lockedMonitorDevicePath = L"",
                          bool enableAutostart = false,
                          bool notifyShell = true) const;

    ShellOpResult refreshMenu(const std::filesystem::path& exePath,
                              const std::vector<MonitorInfo>& monitors,
                              const std::wstring& lockedMonitorDevicePath = L"") const;

    ShellOpResult setAutostart(const std::filesystem::path& exePath, bool enabled) const;

    ShellOpResult uninstall(bool notifyShell = true, bool removeAutostart = true) const;

    bool isInstalled() const;
    bool isAutostartEnabled() const;

    const ShellRegistryPaths& paths() const noexcept { return paths_; }

private:
    ShellRegistryPaths paths_;
};

} // namespace cmonitor
