#include "shell/ShellIntegration.hpp"

#include "common/I18n.hpp"
#include "common/Logger.hpp"
#include "common/StringUtils.hpp"
#include "common/WinHandle.hpp"

#include <shlobj.h>

#include <array>
#include <cstdio>

namespace cmonitor {
namespace {

constexpr std::array<const wchar_t*, 4> kTargetProgIds = {
    L"exefile",
    L"batfile",
    L"cmdfile",
    L"lnkfile"
};

constexpr DWORD kEcfSeparatorBefore = 0x00000020u;

LONG setStringValue(HKEY key, const wchar_t* valueName, const std::wstring& data) {
    const DWORD bytes = static_cast<DWORD>((data.size() + 1) * sizeof(wchar_t));
    return RegSetValueExW(
        key,
        valueName,
        0,
        REG_SZ,
        reinterpret_cast<const BYTE*>(data.c_str()),
        bytes);
}

LONG setDwordValue(HKEY key, const wchar_t* valueName, DWORD data) {
    return RegSetValueExW(
        key,
        valueName,
        0,
        REG_DWORD,
        reinterpret_cast<const BYTE*>(&data),
        sizeof(data));
}

LONG createSubKey(const std::wstring& subKeyPath, UniqueRegKey& outKey) {
    HKEY raw = nullptr;
    const LONG st = RegCreateKeyExW(
        HKEY_CURRENT_USER,
        subKeyPath.c_str(),
        0,
        nullptr,
        REG_OPTION_NON_VOLATILE,
        KEY_WRITE | KEY_READ,
        nullptr,
        &raw,
        nullptr);
    if (st == ERROR_SUCCESS) {
        outKey.reset(raw);
    }
    return st;
}

LONG deleteTreeIgnoreMissing(const std::wstring& subKeyPath) {
    const LONG st = RegDeleteTreeW(HKEY_CURRENT_USER, subKeyPath.c_str());
    if (st == ERROR_FILE_NOT_FOUND || st == ERROR_PATH_NOT_FOUND) {
        return ERROR_SUCCESS;
    }
    return st;
}

std::wstring formatZeroPaddedIndex(size_t indexOneBased) {
    wchar_t buf[16]{};
    std::swprintf(buf, 16, L"%02zu_mon", indexOneBased);
    return buf;
}

LONG writeMenuCommandItem(const std::wstring& itemKeyPath,
                          const std::wstring& verbText,
                          const std::wstring& commandLine,
                          bool separatorBefore = false) {
    UniqueRegKey itemKey;
    LONG st = createSubKey(itemKeyPath, itemKey);
    if (st != ERROR_SUCCESS) {
        return st;
    }
    st = setStringValue(itemKey.get(), L"MUIVerb", verbText);
    if (st != ERROR_SUCCESS) {
        return st;
    }
    if (separatorBefore) {
        st = setDwordValue(itemKey.get(), L"CommandFlags", kEcfSeparatorBefore);
        if (st != ERROR_SUCCESS) {
            return st;
        }
    }
    UniqueRegKey cmdKey;
    st = createSubKey(itemKeyPath + L"\\command", cmdKey);
    if (st != ERROR_SUCCESS) {
        return st;
    }
    return setStringValue(cmdKey.get(), nullptr, commandLine);
}

std::wstring quotePath(const std::filesystem::path& path) {
    return L"\"" + path.wstring() + L"\"";
}

} // namespace

ShellIntegration::ShellIntegration(ShellRegistryPaths paths)
    : paths_(std::move(paths)) {}

ShellOpResult ShellIntegration::install(const std::filesystem::path& exePath,
                                        const std::vector<MonitorInfo>& monitors,
                                        const std::wstring& lockedMonitorDevicePath,
                                        bool enableAutostart,
                                        bool notifyShell) const {
    if (exePath.empty()) {
        return ShellOpResult{false, ERROR_INVALID_PARAMETER, L"Executable path is empty."};
    }

    for (const wchar_t* progId : kTargetProgIds) {
        const std::wstring entryPath =
            paths_.classesSubKey + L"\\" + progId + L"\\shell\\CMonitor";
        UniqueRegKey key;
        LONG st = createSubKey(entryPath, key);
        if (st != ERROR_SUCCESS) {
            Logger::instance().logWin32Error(L"ShellIntegration", L"RegCreateKeyExW(" + entryPath + L")",
                                             static_cast<DWORD>(st));
            return ShellOpResult{false, st, L"Failed to create Explorer shell key for " + std::wstring(progId)};
        }

        st = setStringValue(key.get(), L"MUIVerb", uiStrings().shellSubmenuTitle);
        if (st == ERROR_SUCCESS) {
            st = setStringValue(key.get(), L"ExtendedSubCommandsKey", paths_.menuStoreKeyName);
        }
        if (st == ERROR_SUCCESS) {
            st = setStringValue(key.get(), L"Icon", L"shell32.dll,-16");
        }
        if (st != ERROR_SUCCESS) {
            Logger::instance().logWin32Error(L"ShellIntegration", L"RegSetValueExW(" + entryPath + L")",
                                             static_cast<DWORD>(st));
            return ShellOpResult{false, st, L"Failed to configure Explorer menu entry for " + std::wstring(progId)};
        }
    }

    const auto menuRes = refreshMenu(exePath, monitors, lockedMonitorDevicePath);
    if (!menuRes.ok) {
        return menuRes;
    }

    if (enableAutostart) {
        const auto autoRes = setAutostart(exePath, true);
        if (!autoRes.ok) {
            return autoRes;
        }
    }

    if (notifyShell) {
        SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    }

    Logger::instance().log(LogLevel::Info, L"ShellIntegration",
        L"Explorer context menu installed for " + exePath.wstring());
    return ShellOpResult{true, ERROR_SUCCESS, uiStrings().shellInstalledMsg};
}

ShellOpResult ShellIntegration::refreshMenu(const std::filesystem::path& exePath,
                                            const std::vector<MonitorInfo>& monitors,
                                            const std::wstring& lockedMonitorDevicePath) const {
    if (exePath.empty()) {
        return ShellOpResult{false, ERROR_INVALID_PARAMETER, L"Executable path is empty."};
    }

    const std::wstring shellStorePath =
        paths_.classesSubKey + L"\\" + paths_.menuStoreKeyName + L"\\shell";

    LONG st = deleteTreeIgnoreMissing(shellStorePath);
    if (st != ERROR_SUCCESS) {
        Logger::instance().logWin32Error(L"ShellIntegration", L"RegDeleteTreeW(menu shell)",
                                         static_cast<DWORD>(st));
        return ShellOpResult{false, st, L"Failed to clear old menu entries."};
    }

    UniqueRegKey storeKey;
    st = createSubKey(shellStorePath, storeKey);
    if (st != ERROR_SUCCESS) {
        Logger::instance().logWin32Error(L"ShellIntegration", L"RegCreateKeyExW(menu shell)",
                                         static_cast<DWORD>(st));
        return ShellOpResult{false, st, L"Failed to create menu command store."};
    }

    const bool isLocked = !lockedMonitorDevicePath.empty();
    const std::wstring lockedLower = toLower(lockedMonitorDevicePath);
    const std::wstring quotedExe = quotePath(exePath);

    const UiStrings& s = uiStrings();
    size_t writtenItems = 0;
    for (const auto& m : monitors) {
        if (isLocked && toLower(m.devicePath) != lockedLower) {
            continue;
        }

        const std::wstring subKeyName = formatZeroPaddedIndex(static_cast<size_t>(m.index));
        std::wstring label = formatMonitorLabel(m);
        if (isLocked) {
            label = std::wstring(s.activeTag) + L" " + label;
        }

        const std::wstring cmdLine =
            quotedExe + L" --launch --monitor \"" + m.devicePath + L"\" --target \"%1\"";

        st = writeMenuCommandItem(shellStorePath + L"\\" + subKeyName, label, cmdLine, false);
        if (st != ERROR_SUCCESS) {
            Logger::instance().logWin32Error(L"ShellIntegration", L"writeMenuCommandItem(monitor)",
                                             static_cast<DWORD>(st));
            return ShellOpResult{false, st, L"Failed to write monitor menu item."};
        }
        ++writtenItems;
    }

    if (isLocked) {
        st = writeMenuCommandItem(
            shellStorePath + L"\\98_restore",
            s.shellRestoreItem,
            quotedExe + L" --restore",
            writtenItems > 0);
        if (st != ERROR_SUCCESS) {
            Logger::instance().logWin32Error(L"ShellIntegration", L"writeMenuCommandItem(restore)",
                                             static_cast<DWORD>(st));
            return ShellOpResult{false, st, L"Failed to write restore menu item."};
        }
    }

    st = writeMenuCommandItem(
        shellStorePath + L"\\99_refresh",
        s.shellRefreshItem,
        quotedExe + L" --refresh-menu",
        !isLocked && writtenItems > 0);
    if (st != ERROR_SUCCESS) {
        Logger::instance().logWin32Error(L"ShellIntegration", L"writeMenuCommandItem(refresh)",
                                         static_cast<DWORD>(st));
        return ShellOpResult{false, st, L"Failed to write refresh menu item."};
    }

    return ShellOpResult{true, ERROR_SUCCESS, s.shellMenuRefreshedMsg};
}

ShellOpResult ShellIntegration::setAutostart(const std::filesystem::path& exePath,
                                             bool enabled) const {
    if (enabled) {
        if (exePath.empty()) {
            return ShellOpResult{false, ERROR_INVALID_PARAMETER, L"Executable path is empty."};
        }
        UniqueRegKey runKey;
        LONG st = createSubKey(paths_.runSubKey, runKey);
        if (st != ERROR_SUCCESS) {
            Logger::instance().logWin32Error(L"ShellIntegration", L"RegCreateKeyExW(Run)",
                                             static_cast<DWORD>(st));
            return ShellOpResult{false, st, L"Failed to open autostart registry key."};
        }
        const std::wstring cmdLine = quotePath(exePath) + L" --daemon";
        st = setStringValue(runKey.get(), paths_.runValueName.c_str(), cmdLine);
        if (st != ERROR_SUCCESS) {
            Logger::instance().logWin32Error(L"ShellIntegration", L"RegSetValueExW(Run)",
                                             static_cast<DWORD>(st));
            return ShellOpResult{false, st, L"Failed to write autostart value."};
        }
        return ShellOpResult{true, ERROR_SUCCESS, uiStrings().shellAutostartOnMsg};
    }

    HKEY rawKey = nullptr;
    LONG st = RegOpenKeyExW(HKEY_CURRENT_USER, paths_.runSubKey.c_str(), 0, KEY_SET_VALUE, &rawKey);
    if (st == ERROR_FILE_NOT_FOUND || st == ERROR_PATH_NOT_FOUND) {
        return ShellOpResult{true, ERROR_SUCCESS, uiStrings().shellAutostartOffMsg};
    }
    if (st != ERROR_SUCCESS) {
        Logger::instance().logWin32Error(L"ShellIntegration", L"RegOpenKeyExW(Run)",
                                         static_cast<DWORD>(st));
        return ShellOpResult{false, st, L"Failed to open autostart registry key."};
    }
    UniqueRegKey runKey(rawKey);
    st = RegDeleteValueW(runKey.get(), paths_.runValueName.c_str());
    if (st == ERROR_FILE_NOT_FOUND) {
        return ShellOpResult{true, ERROR_SUCCESS, uiStrings().shellAutostartOffMsg};
    }
    if (st != ERROR_SUCCESS) {
        Logger::instance().logWin32Error(L"ShellIntegration", L"RegDeleteValueW(Run)",
                                         static_cast<DWORD>(st));
        return ShellOpResult{false, st, L"Failed to remove autostart value."};
    }
    return ShellOpResult{true, ERROR_SUCCESS, uiStrings().shellAutostartOffMsg};
}

ShellOpResult ShellIntegration::uninstall(bool notifyShell, bool removeAutostart) const {
    LONG firstErr = ERROR_SUCCESS;

    for (const wchar_t* progId : kTargetProgIds) {
        const std::wstring entryPath =
            paths_.classesSubKey + L"\\" + progId + L"\\shell\\CMonitor";
        const LONG st = deleteTreeIgnoreMissing(entryPath);
        if (st != ERROR_SUCCESS && firstErr == ERROR_SUCCESS) {
            firstErr = st;
            Logger::instance().logWin32Error(L"ShellIntegration", L"RegDeleteTreeW(" + entryPath + L")",
                                             static_cast<DWORD>(st));
        }
    }

    const std::wstring storePath = paths_.classesSubKey + L"\\" + paths_.menuStoreKeyName;
    const LONG storeErr = deleteTreeIgnoreMissing(storePath);
    if (storeErr != ERROR_SUCCESS && firstErr == ERROR_SUCCESS) {
        firstErr = storeErr;
        Logger::instance().logWin32Error(L"ShellIntegration", L"RegDeleteTreeW(" + storePath + L")",
                                         static_cast<DWORD>(storeErr));
    }

    if (removeAutostart) {
        const auto autoRes = setAutostart({}, false);
        if (!autoRes.ok && firstErr == ERROR_SUCCESS) {
            firstErr = autoRes.win32Error;
        }
    }

    if (notifyShell) {
        SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    }

    if (firstErr != ERROR_SUCCESS) {
        return ShellOpResult{false, firstErr, uiStrings().shellPartialUninstallErr};
    }

    Logger::instance().log(LogLevel::Info, L"ShellIntegration",
        L"Explorer context menu uninstalled.");
    return ShellOpResult{true, ERROR_SUCCESS, uiStrings().shellUninstalledMsg};
}

bool ShellIntegration::isInstalled() const {
    const std::wstring entryPath = paths_.classesSubKey + L"\\exefile\\shell\\CMonitor";
    HKEY rawKey = nullptr;
    const LONG st = RegOpenKeyExW(HKEY_CURRENT_USER, entryPath.c_str(), 0, KEY_READ, &rawKey);
    if (st == ERROR_SUCCESS) {
        UniqueRegKey guard(rawKey);
        return true;
    }
    return false;
}

bool ShellIntegration::isAutostartEnabled() const {
    HKEY rawKey = nullptr;
    const LONG st = RegOpenKeyExW(HKEY_CURRENT_USER, paths_.runSubKey.c_str(), 0, KEY_READ, &rawKey);
    if (st != ERROR_SUCCESS) {
        return false;
    }
    UniqueRegKey runKey(rawKey);
    DWORD type = 0;
    DWORD size = 0;
    const LONG qst = RegQueryValueExW(runKey.get(), paths_.runValueName.c_str(), nullptr,
                                      &type, nullptr, &size);
    return (qst == ERROR_SUCCESS && type == REG_SZ && size > sizeof(wchar_t));
}

} // namespace cmonitor
