#include "config/ConfigManager.hpp"

#include "common/I18n.hpp"
#include "common/Logger.hpp"
#include "common/Paths.hpp"
#include "common/StringUtils.hpp"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace cmonitor {
namespace {

bool parseBool(std::wstring_view raw, bool& outValue) {
    const std::wstring lower = toLower(trim(raw));
    if (lower == L"true" || lower == L"1" || lower == L"yes" || lower == L"on") {
        outValue = true;
        return true;
    }
    if (lower == L"false" || lower == L"0" || lower == L"no" || lower == L"off") {
        outValue = false;
        return true;
    }
    return false;
}

bool parseClampedNonNegativeInt(std::wstring_view raw, int& outValue, bool& wasClamped) {
    wasClamped = false;
    const std::wstring s = trim(raw);
    if (s.empty()) {
        return false;
    }
    wchar_t* endPtr = nullptr;
    errno = 0;
    const long parsed = std::wcstol(s.c_str(), &endPtr, 10);
    if (errno == ERANGE || endPtr == s.c_str() || *endPtr != L'\0') {
        return false;
    }
    if (parsed < 0) {
        outValue = 0;
        wasClamped = true;
        return true;
    }
    if (parsed > 600000L) {
        outValue = 600000;
        wasClamped = true;
        return true;
    }
    outValue = static_cast<int>(parsed);
    return true;
}

void mergeRuleTargets(std::vector<std::wstring>& dst, const std::vector<std::wstring>& tokens) {
    for (const auto& token : tokens) {
        const std::wstring normalized = toLower(token);
        if (normalized.empty()) {
            continue;
        }
        if (std::find(dst.begin(), dst.end(), normalized) == dst.end()) {
            dst.push_back(normalized);
        }
    }
}

void stripUtf8Bom(std::string& text) {
    if (text.size() >= 3 &&
        static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB &&
        static_cast<unsigned char>(text[2]) == 0xBF) {
        text.erase(0, 3);
    }
}

void parseIntField(std::wstring_view keyName, std::wstring_view val, int& field) {
    int parsed = 0;
    bool clamped = false;
    if (parseClampedNonNegativeInt(val, parsed, clamped)) {
        field = parsed;
        if (clamped) {
            Logger::instance().log(LogLevel::Warning, L"ConfigManager",
                L"Clamped " + std::wstring(keyName) + L" to " + std::to_wstring(parsed));
        }
    } else {
        Logger::instance().log(LogLevel::Warning, L"ConfigManager",
            L"Invalid integer for " + std::wstring(keyName) + L": '" +
            std::wstring(val) + L"', using default.");
    }
}

void parseBoolField(std::wstring_view keyName, std::wstring_view val, bool& field) {
    bool parsed = false;
    if (parseBool(val, parsed)) {
        field = parsed;
    } else {
        Logger::instance().log(LogLevel::Warning, L"ConfigManager",
            L"Invalid boolean for " + std::wstring(keyName) + L": '" +
            std::wstring(val) + L"', using default.");
    }
}

} // namespace

AppConfig ConfigManager::load(const std::filesystem::path& filePath) {
    AppConfig config;
    std::ifstream file(filePath, std::ios::binary);
    if (!file.is_open()) {
        return config;
    }

    std::ostringstream buffer;
    buffer << file.rdbuf();
    std::string rawUtf8 = buffer.str();
    stripUtf8Bom(rawUtf8);

    const std::wstring wide = utf8ToWide(rawUtf8);
    std::wistringstream lines(wide);
    std::wstring line;
    std::wstring currentSection;

    while (std::getline(lines, line)) {
        const std::wstring trimmedLine = trim(line);
        if (trimmedLine.empty() || trimmedLine.front() == L';' || trimmedLine.front() == L'#') {
            continue;
        }

        if (trimmedLine.front() == L'[' && trimmedLine.back() == L']') {
            currentSection = toLower(trim(trimmedLine.substr(1, trimmedLine.size() - 2)));
            continue;
        }

        const size_t eq = trimmedLine.find(L'=');
        if (eq == std::wstring::npos) {
            continue;
        }

        const std::wstring key = toLower(trim(trimmedLine.substr(0, eq)));
        const std::wstring val = trim(trimmedLine.substr(eq + 1));
        if (key.empty()) {
            continue;
        }

        if (currentSection.empty() || currentSection == L"general") {
            if (key == L"language") {
                const std::wstring norm = normalizeLanguageSetting(val);
                if (!norm.empty()) {
                    config.language = norm;
                } else {
                    Logger::instance().log(LogLevel::Warning, L"ConfigManager",
                        L"Invalid language '" + val + L"', using 'auto'.");
                }
            } else if (key == L"residentmode") {
                parseBoolField(L"residentMode", val, config.residentMode);
            } else if (key == L"enablecontextmenu") {
                parseBoolField(L"enableContextMenu", val, config.enableContextMenu);
            } else if (key == L"showtrayicon") {
                parseBoolField(L"showTrayIcon", val, config.showTrayIcon);
            } else if (key == L"autostart") {
                parseBoolField(L"autostart", val, config.autostart);
            } else if (key == L"trayiconpath") {
                config.trayIconPath = stripQuotes(val);
            } else if (key == L"enablelog") {
                parseBoolField(L"enableLog", val, config.enableLog);
            } else if (key == L"switchsettledelayms") {
                parseIntField(L"switchSettleDelayMs", val, config.switchSettleDelayMs);
            } else if (key == L"launchergraceseconds") {
                parseIntField(L"launcherGraceSeconds", val, config.launcherGraceSeconds);
            } else if (key == L"launcherwaitseconds") {
                parseIntField(L"launcherWaitSeconds", val, config.launcherWaitSeconds);
            }
        } else if (currentSection == L"launcherrules") {
            const auto targets = splitCsv(val);
            if (!targets.empty()) {
                mergeRuleTargets(config.launcherRules[key], targets);
            }
        }
    }

    return config;
}

AppConfig ConfigManager::loadOrCreate(const std::filesystem::path& filePath) {
    std::error_code ec;
    if (!std::filesystem::exists(filePath, ec)) {
        AppConfig defaults;
        save(filePath, defaults);
        return defaults;
    }
    return load(filePath);
}

bool ConfigManager::save(const std::filesystem::path& filePath, const AppConfig& config) {
    std::wstring out;
    out += L"# CMonitor Configuration\r\n";
    out += L"#\r\n";
    out += L"# Quick commands (run with cmonitor.exe or cmonitor-cli.exe):\r\n";
    out += L"#   --install [--autostart]   Register Explorer context menu (optional autostart)\r\n";
    out += L"#   --uninstall               Stop daemon, restore display, remove registry entries\r\n";
    out += L"#   --autostart <on|off>      Toggle Windows logon autostart\r\n";
    out += L"#   --refresh-menu            Rebuild monitor list in Explorer context menu\r\n";
    out += L"#   --restore                 Force restore original primary monitor\r\n";
    out += L"#   --reload-config           Apply changes from this file to the running daemon\r\n";
    out += L"#   --shutdown                Stop the running daemon\r\n";
    out += L"\r\n";
    out += L"[General]\r\n";
    out += L"# UI language for the tray menu, dialogs, and Explorer context menu.\r\n";
    out += L"# Supported values: auto (follow Windows UI language), en, ru\r\n";
    out += L"language = " + (config.language.empty() ? std::wstring(L"auto") : config.language) + L"\r\n\r\n";
    out += L"# Keep the coordinator running in the background for instant launches and auto menu refresh.\r\n";
    out += L"residentMode = " + std::wstring(config.residentMode ? L"true" : L"false") + L"\r\n\r\n";
    out += L"# Register the Explorer context menu submenu for .exe, .bat, .cmd, and .lnk files (HKCU, no admin).\r\n";
    out += L"enableContextMenu = " + std::wstring(config.enableContextMenu ? L"true" : L"false") + L"\r\n\r\n";
    out += L"# Show a lightweight status icon in the Windows notification area (system tray).\r\n";
    out += L"showTrayIcon = " + std::wstring(config.showTrayIcon ? L"true" : L"false") + L"\r\n\r\n";
    out += L"# Launch the background coordinator automatically when you sign in to Windows.\r\n";
    out += L"# Synced with HKCU\\Software\\Microsoft\\Windows\\CurrentVersion\\Run\\CMonitor.\r\n";
    out += L"autostart = " + std::wstring(config.autostart ? L"true" : L"false") + L"\r\n\r\n";
    out += L"# Optional path to a custom .ico file for the tray icon.\r\n";
    out += L"# Leave empty to auto-load cmonitor.ico (next to exe or AppData) or use the system icon.\r\n";
    out += L"trayIconPath = " + config.trayIconPath + L"\r\n\r\n";
    out += L"# Delay (milliseconds) after switching the primary monitor before launching the app.\r\n";
    out += L"switchSettleDelayMs = " + std::to_wstring(std::max(0, config.switchSettleDelayMs)) + L"\r\n\r\n";
    out += L"# Bounded launcher-detection window (seconds). Set to 0 to disable.\r\n";
    out += L"launcherGraceSeconds = " + std::to_wstring(std::max(0, config.launcherGraceSeconds)) + L"\r\n\r\n";
    out += L"# Delay (seconds) after a fast launcher exit before scanning for spawned game processes.\r\n";
    out += L"launcherWaitSeconds = " + std::to_wstring(std::max(0, config.launcherWaitSeconds)) + L"\r\n\r\n";
    out += L"# Enable diagnostic logging to %LOCALAPPDATA%\\CMonitor\\cmonitor.log (1 MB rotation).\r\n";
    out += L"enableLog = " + std::wstring(config.enableLog ? L"true" : L"false") + L"\r\n";

    out += L"\r\n[LauncherRules]\r\n";
    out += L"# Optional one-to-many launcher mappings (case-insensitive executable names):\r\n";
    out += L"# launcher.exe = game.exe, game-win64-shipping.exe\r\n";
    if (!config.launcherRules.empty()) {
        std::vector<std::wstring> keys;
        keys.reserve(config.launcherRules.size());
        for (const auto& [k, _] : config.launcherRules) {
            keys.push_back(k);
        }
        std::sort(keys.begin(), keys.end());
        for (const auto& k : keys) {
            const auto& targets = config.launcherRules.at(k);
            if (targets.empty()) {
                continue;
            }
            out += toLower(k) + L" = ";
            for (size_t i = 0; i < targets.size(); ++i) {
                if (i > 0) {
                    out += L", ";
                }
                out += toLower(targets[i]);
            }
            out += L"\r\n";
        }
    }

    const std::string utf8 = wideToUtf8(out);
    DWORD err = ERROR_SUCCESS;
    if (!atomicWriteFile(filePath, utf8.data(), utf8.size(), &err)) {
        Logger::instance().logWin32Error(L"ConfigManager", L"atomicWriteFile", err);
        return false;
    }
    return true;
}

} // namespace cmonitor
