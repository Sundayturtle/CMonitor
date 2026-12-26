#pragma once

#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace cmonitor {

struct AppConfig {
    std::wstring language = L"auto";
    bool residentMode = true;
    bool enableContextMenu = true;
    bool showTrayIcon = true;
    bool autostart = false;
    std::wstring trayIconPath;
    int switchSettleDelayMs = 150;
    int launcherGraceSeconds = 10;
    int launcherWaitSeconds = 2;
    bool enableLog = true;
    std::unordered_map<std::wstring, std::vector<std::wstring>> launcherRules;
};

class ConfigManager {
public:
    static AppConfig load(const std::filesystem::path& filePath);
    static AppConfig loadOrCreate(const std::filesystem::path& filePath);
    static bool save(const std::filesystem::path& filePath, const AppConfig& config);
};

} // namespace cmonitor
