#pragma once

#include <string>
#include <string_view>

namespace cmonitor {

enum class Language {
    En = 0,
    Ru = 1
};

struct UiStrings {
    // Monitor labels
    const wchar_t* hzUnit;
    const wchar_t* primaryTag;
    const wchar_t* activeTag;

    // Explorer context menu
    const wchar_t* shellSubmenuTitle;
    const wchar_t* shellRestoreItem;
    const wchar_t* shellRefreshItem;
    const wchar_t* shellInstalledMsg;
    const wchar_t* shellUninstalledMsg;
    const wchar_t* shellMenuRefreshedMsg;
    const wchar_t* shellAutostartOnMsg;
    const wchar_t* shellAutostartOffMsg;
    const wchar_t* shellPartialUninstallErr;

    // Coordinator messages
    const wchar_t* lockedOtherPrefix;
    const wchar_t* lockedOtherSuffix;

    // Tray tooltip & menu
    const wchar_t* tooltipIdle;
    const wchar_t* tooltipActivePrefix;
    const wchar_t* tooltipSessionsPrefix;
    const wchar_t* menuStateIdle;
    const wchar_t* menuStateActivePrefix;
    const wchar_t* menuRestore;
    const wchar_t* menuRefreshMonitors;
    const wchar_t* menuExplorerContext;
    const wchar_t* menuAutostart;
    const wchar_t* menuResidentMode;
    const wchar_t* menuLanguage;
    const wchar_t* menuLangAuto;
    const wchar_t* menuLangEn;
    const wchar_t* menuLangRu;
    const wchar_t* menuOpenConfig;
    const wchar_t* menuReloadConfig;
    const wchar_t* menuOpenLog;
    const wchar_t* menuExit;

    // GUI dialogs
    const wchar_t* titleStatus;
    const wchar_t* titleLaunchError;
    const wchar_t* titleConnectionError;
    const wchar_t* titleLocked;
    const wchar_t* titleInstall;
    const wchar_t* titleInstallError;
    const wchar_t* titleUninstall;
    const wchar_t* titleUninstallError;
    const wchar_t* titleRefresh;
    const wchar_t* titleRestore;
    const wchar_t* titleAutostart;
    const wchar_t* titleShellMenu;
    const wchar_t* msgInstallHintWin11;
    const wchar_t* msgAutostartEnabledNote;
    const wchar_t* msgEnumMonitorsFailed;
    const wchar_t* msgCommFailed;
    const wchar_t* msgLaunchFailed;
    const wchar_t* msgRestoreFailed;
    const wchar_t* msgUnknownCommand;
    const wchar_t* statusDaemonRunning;
    const wchar_t* statusDaemonStopped;
    const wchar_t* statusStateLabel;
    const wchar_t* statusStateLocked;
    const wchar_t* statusStateIdle;
    const wchar_t* statusSessionsLabel;
    const wchar_t* statusActiveMonLabel;
    const wchar_t* statusMenuLabel;
    const wchar_t* statusInstalled;
    const wchar_t* statusNotInstalled;
    const wchar_t* statusAutostartLabel;
    const wchar_t* statusEnabled;
    const wchar_t* statusDisabled;
    const wchar_t* statusConfigLabel;
};

Language detectSystemLanguage() noexcept;
Language resolveLanguage(std::wstring_view configValue,
                         Language systemFallback = detectSystemLanguage()) noexcept;
std::wstring normalizeLanguageSetting(std::wstring_view raw);

void setActiveLanguage(Language lang) noexcept;
Language getActiveLanguage() noexcept;

const UiStrings& uiStrings(Language lang) noexcept;
const UiStrings& uiStrings() noexcept;

} // namespace cmonitor
