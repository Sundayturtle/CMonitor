#include "app/AppCommands.hpp"
#include "app/DisplayEventWindow.hpp"
#include "app/TrayIcon.hpp"
#include "common/I18n.hpp"
#include "common/Logger.hpp"
#include "common/Paths.hpp"
#include "common/StringUtils.hpp"
#include "common/WinHandle.hpp"
#include "config/ConfigManager.hpp"
#include "ipc/Coordinator.hpp"
#include "ipc/PipeClient.hpp"
#include "ipc/RecoveryStore.hpp"
#include "monitor/MonitorManager.hpp"
#include "shell/ShellIntegration.hpp"

#include <windows.h>
#include <shellapi.h>

#include <filesystem>
#include <string>
#include <vector>

namespace {

enum TrayMenuId : UINT {
    kMenuStatus = 1001,
    kMenuRestore = 1002,
    kMenuRefreshMonitors = 1003,
    kMenuToggleShell = 1004,
    kMenuToggleAutostart = 1005,
    kMenuToggleResident = 1006,
    kMenuOpenConfig = 1007,
    kMenuReloadConfig = 1008,
    kMenuOpenLog = 1009,
    kMenuExit = 1010
};

void showInfoBox(const std::wstring& title, const std::wstring& text) {
    MessageBoxW(nullptr, text.c_str(), title.c_str(), MB_OK | MB_ICONINFORMATION);
}

void showWarningBox(const std::wstring& title, const std::wstring& text) {
    MessageBoxW(nullptr, text.c_str(), title.c_str(), MB_OK | MB_ICONWARNING);
}

void showErrorBox(const std::wstring& title, const std::wstring& text) {
    MessageBoxW(nullptr, text.c_str(), title.c_str(), MB_OK | MB_ICONERROR);
}

bool hasFlag(int argc, wchar_t* argv[], const wchar_t* flag) {
    for (int i = 1; i < argc; ++i) {
        if (_wcsicmp(argv[i], flag) == 0) {
            return true;
        }
    }
    return false;
}

std::wstring friendlyMonitorLabelForPath(const cmonitor::MonitorManager& monitorMgr,
                                         const std::wstring& devicePath) {
    if (devicePath.empty()) {
        return {};
    }
    std::vector<cmonitor::MonitorInfo> monitors;
    if (monitorMgr.enumerateMonitors(monitors).ok) {
        const std::wstring targetLower = cmonitor::toLower(devicePath);
        for (const auto& m : monitors) {
            if (cmonitor::toLower(m.devicePath) == targetLower) {
                return L"Monitor " + std::to_wstring(m.index) + L" \u2014 " + m.friendlyName;
            }
        }
    }
    return devicePath;
}

void openWithShell(const std::filesystem::path& path) {
    ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

int runDaemon() {
    cmonitor::PipeClient client;
    if (client.isServerRunning(300)) {
        return 0; // Already running.
    }

    const auto guiExe = cmonitor::getCurrentModuleExePath();
    const auto configPath = cmonitor::getDefaultConfigPath();
    const auto logPath = cmonitor::getDefaultLogPath();

    // Ensure config.ini exists on first launch with English comments.
    cmonitor::AppConfig initialCfg = cmonitor::ConfigManager::loadOrCreate(configPath);
    cmonitor::setActiveLanguage(cmonitor::resolveLanguage(initialCfg.language));
    cmonitor::Logger::instance().setEnabled(initialCfg.enableLog);

    cmonitor::ShellIntegration shell;
    cmonitor::MonitorManager monitorMgr;
    cmonitor::Coordinator coordinator;
    cmonitor::TrayIcon tray;

    // Auto-repair autostart registry entry to point at the current executable location.
    shell.setAutostart(guiExe, initialCfg.autostart);

    std::wstring lastIconPath = initialCfg.trayIconPath;
    cmonitor::Language lastResolvedLang = cmonitor::getActiveLanguage();

    auto buildTooltip = [&]() -> std::wstring {
        const auto& s = cmonitor::uiStrings();
        if (coordinator.state() == cmonitor::CoordinatorState::Locked) {
            const auto monLabel = friendlyMonitorLabelForPath(
                monitorMgr, coordinator.activeMonitorDevicePath());
            return std::wstring(s.tooltipActivePrefix) + monLabel +
                   s.tooltipSessionsPrefix + std::to_wstring(coordinator.activeSessionCount()) + L")";
        }
        return s.tooltipIdle;
    };

    auto refreshMenuSafe = [&](const std::wstring& lockedPath) {
        if (!shell.isInstalled()) {
            return;
        }
        std::vector<cmonitor::MonitorInfo> monitors;
        if (monitorMgr.enumerateMonitors(monitors).ok) {
            shell.refreshMenu(guiExe, monitors, lockedPath);
        }
    };

    auto syncTrayWithConfig = [&](const cmonitor::AppConfig& cfg, HWND hwnd) {
        const cmonitor::Language resolvedLang = cmonitor::resolveLanguage(cfg.language);
        const bool langChanged = (resolvedLang != lastResolvedLang);
        cmonitor::setActiveLanguage(resolvedLang);
        lastResolvedLang = resolvedLang;

        if (cfg.showTrayIcon) {
            if (!tray.isVisible()) {
                tray.show(hwnd, cmonitor::DisplayEventWindow::kTrayCallbackMsg,
                          cfg.trayIconPath, buildTooltip());
                lastIconPath = cfg.trayIconPath;
            } else {
                if (cfg.trayIconPath != lastIconPath) {
                    tray.reloadIcon(cfg.trayIconPath);
                    lastIconPath = cfg.trayIconPath;
                }
                tray.updateTooltip(buildTooltip());
            }
        } else if (tray.isVisible()) {
            tray.hide();
            lastIconPath = cfg.trayIconPath;
        }

        shell.setAutostart(guiExe, cfg.autostart);

        if (cfg.enableContextMenu) {
            if (!shell.isInstalled() || langChanged) {
                std::vector<cmonitor::MonitorInfo> monitors;
                if (monitorMgr.enumerateMonitors(monitors).ok) {
                    shell.install(guiExe, monitors, coordinator.activeMonitorDevicePath(),
                                  false, !shell.isInstalled());
                }
            }
        } else if (shell.isInstalled()) {
            // Preserve autostart when only toggling the Explorer context menu off.
            shell.uninstall(true, false);
        }
    };

    auto showTrayMenu = [&](HWND hwnd) {
        const auto& s = cmonitor::uiStrings();
        cmonitor::UniqueMenu menu(CreatePopupMenu());
        if (!menu) {
            return;
        }

        const bool isLocked = (coordinator.state() == cmonitor::CoordinatorState::Locked);
        const bool hasRecovery = std::filesystem::exists(cmonitor::getDefaultRecoveryIniPath());
        const auto cfg = coordinator.currentConfig();

        std::wstring statusText;
        if (isLocked) {
            const auto monLabel = friendlyMonitorLabelForPath(
                monitorMgr, coordinator.activeMonitorDevicePath());
            statusText = std::wstring(s.menuStateActivePrefix) + monLabel +
                         s.tooltipSessionsPrefix + std::to_wstring(coordinator.activeSessionCount()) + L")";
        } else {
            statusText = s.menuStateIdle;
        }

        AppendMenuW(menu.get(), MF_STRING | MF_GRAYED | MF_DISABLED, kMenuStatus, statusText.c_str());
        AppendMenuW(menu.get(), MF_STRING | ((isLocked || hasRecovery) ? 0 : MF_GRAYED),
                    kMenuRestore, s.menuRestore);
        AppendMenuW(menu.get(), MF_STRING, kMenuRefreshMonitors, s.menuRefreshMonitors);
        AppendMenuW(menu.get(), MF_SEPARATOR, 0, nullptr);

        AppendMenuW(menu.get(), MF_STRING | (shell.isInstalled() ? MF_CHECKED : 0),
                    kMenuToggleShell, s.menuExplorerContext);
        AppendMenuW(menu.get(), MF_STRING | (shell.isAutostartEnabled() ? MF_CHECKED : 0),
                    kMenuToggleAutostart, s.menuAutostart);
        AppendMenuW(menu.get(), MF_STRING | (cfg.residentMode ? MF_CHECKED : 0),
                    kMenuToggleResident, s.menuResidentMode);

        AppendMenuW(menu.get(), MF_STRING, kMenuOpenConfig, s.menuOpenConfig);
        AppendMenuW(menu.get(), MF_STRING, kMenuReloadConfig, s.menuReloadConfig);
        AppendMenuW(menu.get(), MF_STRING, kMenuOpenLog, s.menuOpenLog);
        AppendMenuW(menu.get(), MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu.get(), MF_STRING, kMenuExit, s.menuExit);

        POINT pt{};
        GetCursorPos(&pt);
        SetForegroundWindow(hwnd);
        const UINT cmd = TrackPopupMenu(
            menu.get(),
            TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY,
            pt.x, pt.y, 0, hwnd, nullptr);
        PostMessageW(hwnd, WM_NULL, 0, 0);

        switch (cmd) {
            case kMenuRestore: {
                cmonitor::IpcMessage req;
                req.set("cmd", "restore");
                const auto resp = coordinator.handleRequest(req);
                if (!resp.isOk()) {
                    showErrorBox(s.titleRestore, resp.getWide("message"));
                }
                break;
            }
            case kMenuRefreshMonitors:
                refreshMenuSafe(coordinator.activeMonitorDevicePath());
                tray.updateTooltip(buildTooltip());
                break;
            case kMenuToggleShell: {
                auto updated = coordinator.currentConfig();
                if (shell.isInstalled()) {
                    const auto res = shell.uninstall(true, false);
                    if (!res.ok) {
                        showErrorBox(s.titleShellMenu, res.message);
                    } else {
                        updated.enableContextMenu = false;
                        cmonitor::ConfigManager::save(configPath, updated);
                        cmonitor::IpcMessage reloadReq;
                        reloadReq.set("cmd", "reload-config");
                        coordinator.handleRequest(reloadReq);
                    }
                } else {
                    std::vector<cmonitor::MonitorInfo> monitors;
                    const auto enumRes = monitorMgr.enumerateMonitors(monitors);
                    if (!enumRes.ok) {
                        showErrorBox(s.titleShellMenu, enumRes.message);
                    } else {
                        const auto res = shell.install(
                            guiExe, monitors, coordinator.activeMonitorDevicePath(), false, true);
                        if (!res.ok) {
                            showErrorBox(s.titleShellMenu, res.message);
                        } else {
                            updated.enableContextMenu = true;
                            cmonitor::ConfigManager::save(configPath, updated);
                            cmonitor::IpcMessage reloadReq;
                            reloadReq.set("cmd", "reload-config");
                            coordinator.handleRequest(reloadReq);
                        }
                    }
                }
                break;
            }
            case kMenuToggleAutostart: {
                auto updated = coordinator.currentConfig();
                updated.autostart = !shell.isAutostartEnabled();
                const auto autoRes = shell.setAutostart(guiExe, updated.autostart);
                if (!autoRes.ok) {
                    showErrorBox(s.titleAutostart, autoRes.message);
                } else {
                    cmonitor::ConfigManager::save(configPath, updated);
                    cmonitor::IpcMessage reloadReq;
                    reloadReq.set("cmd", "reload-config");
                    coordinator.handleRequest(reloadReq);
                }
                break;
            }
            case kMenuToggleResident: {
                auto updated = coordinator.currentConfig();
                updated.residentMode = !updated.residentMode;
                cmonitor::ConfigManager::save(configPath, updated);
                cmonitor::IpcMessage reloadReq;
                reloadReq.set("cmd", "reload-config");
                coordinator.handleRequest(reloadReq);
                break;
            }
            case kMenuOpenConfig:
                cmonitor::ConfigManager::loadOrCreate(configPath);
                openWithShell(configPath);
                break;
            case kMenuReloadConfig: {
                cmonitor::IpcMessage reloadReq;
                reloadReq.set("cmd", "reload-config");
                coordinator.handleRequest(reloadReq);
                break;
            }
            case kMenuOpenLog:
                if (std::filesystem::exists(logPath)) {
                    openWithShell(logPath);
                } else {
                    openWithShell(logPath.parent_path());
                }
                break;
            case kMenuExit: {
                cmonitor::IpcMessage shutdownReq;
                shutdownReq.set("cmd", "shutdown");
                coordinator.handleRequest(shutdownReq);
                break;
            }
            default:
                break;
        }
    };

    cmonitor::DisplayEventWindow* activeWin = nullptr;
    cmonitor::DisplayEventWindow::Callbacks callbacks;
    callbacks.onDisplayChange = [&]() {
        cmonitor::Logger::instance().log(cmonitor::LogLevel::Info, L"Daemon",
            L"WM_DISPLAYCHANGE received (debounced); refreshing Explorer menu.");
        refreshMenuSafe(coordinator.activeMonitorDevicePath());
        tray.updateTooltip(buildTooltip());
    };
    callbacks.onSessionEnding = [&]() {
        cmonitor::Logger::instance().log(cmonitor::LogLevel::Info, L"Daemon",
            L"Windows session ending; stopping coordinator and restoring displays.");
        tray.hide();
        coordinator.stop();
    };
    callbacks.onTaskbarCreated = [&]() {
        if (coordinator.currentConfig().showTrayIcon) {
            tray.readdAfterTaskbarRestart();
        }
    };
    callbacks.onCustomNotify = [&]() {
        if (activeWin) {
            syncTrayWithConfig(coordinator.currentConfig(), activeWin->hwnd());
        }
    };
    callbacks.onTrayMessage = [&](UINT trayEvent) {
        if (activeWin &&
            (trayEvent == WM_RBUTTONUP || trayEvent == WM_LBUTTONUP || trayEvent == WM_CONTEXTMENU)) {
            showTrayMenu(activeWin->hwnd());
        }
    };

    cmonitor::DisplayEventWindow win(callbacks, 500);
    activeWin = &win;
    if (!win.create()) {
        cmonitor::Logger::instance().log(cmonitor::LogLevel::Error, L"Daemon",
            L"Failed to create hidden DisplayEventWindow.");
        return 1;
    }

    coordinator.setMenuRefreshCallback(refreshMenuSafe);
    coordinator.setStopCallback([&]() {
        win.requestQuit();
    });
    coordinator.setStateChangedCallback([&]() {
        win.requestNotify();
    });
    coordinator.setConfigReloadedCallback([&](const cmonitor::AppConfig&) {
        win.requestNotify();
    });

    if (!coordinator.start()) {
        win.destroy();
        cmonitor::Logger::instance().log(cmonitor::LogLevel::Error, L"Daemon",
            L"Failed to start coordinator.");
        return 1;
    }

    // Install or refresh Explorer context menu according to config.ini (default: true).
    if (initialCfg.enableContextMenu) {
        if (!shell.isInstalled()) {
            std::vector<cmonitor::MonitorInfo> monitors;
            if (monitorMgr.enumerateMonitors(monitors).ok) {
                shell.install(guiExe, monitors, coordinator.activeMonitorDevicePath(), false, true);
            }
        } else {
            refreshMenuSafe(coordinator.activeMonitorDevicePath());
        }
    } else if (shell.isInstalled()) {
        shell.uninstall(true, false);
    }

    if (initialCfg.showTrayIcon) {
        tray.show(win.hwnd(), cmonitor::DisplayEventWindow::kTrayCallbackMsg,
                  initialCfg.trayIconPath, buildTooltip());
    }

    win.runMessageLoop();
    tray.hide();
    coordinator.stop();
    win.destroy();
    return 0;
}

int runLaunch(int argc, wchar_t* argv[]) {
    const auto& s = cmonitor::uiStrings();
    cmonitor::ParsedLaunchArgs parsed;
    std::wstring parseErr;
    if (!cmonitor::parseLaunchArgs(argc, argv, 2, parsed, parseErr)) {
        showErrorBox(s.titleLaunchError, parseErr);
        return 1;
    }

    cmonitor::IpcMessage req;
    req.set("cmd", "launch");
    req.setWide("monitor", parsed.monitor);
    req.setWide("target", parsed.target);
    if (!parsed.args.empty()) {
        req.setWide("args", parsed.args);
    }

    cmonitor::PipeClient client;
    cmonitor::IpcMessage resp;
    if (!client.ensureDaemonAndSend(cmonitor::resolveGuiExePath(), req, resp)) {
        showErrorBox(s.titleConnectionError, resp.getWide("message", s.msgCommFailed));
        return 1;
    }

    if (!resp.isOk()) {
        const auto msg = resp.getWide("message", s.msgLaunchFailed);
        if (resp.errorCode() == cmonitor::IpcErrorCode::LockedToOtherMonitor) {
            showWarningBox(s.titleLocked, msg);
        } else {
            showErrorBox(s.titleLaunchError, msg);
        }
        return 1;
    }

    return 0;
}

int runInstall(int argc, wchar_t* argv[]) {
    const auto& s = cmonitor::uiStrings();
    const bool autostart = hasFlag(argc, argv, L"--autostart");
    const bool quiet = hasFlag(argc, argv, L"--quiet");

    cmonitor::MonitorManager monitorMgr;
    std::vector<cmonitor::MonitorInfo> monitors;
    const auto enumRes = monitorMgr.enumerateMonitors(monitors);
    if (!enumRes.ok) {
        if (!quiet) {
            showErrorBox(s.titleInstall, std::wstring(s.msgEnumMonitorsFailed) + enumRes.message);
        }
        return 1;
    }

    cmonitor::ShellIntegration shell;
    const auto res = shell.install(cmonitor::resolveGuiExePath(), monitors, L"", autostart, true);
    if (res.ok) {
        const auto cfgPath = cmonitor::getDefaultConfigPath();
        auto cfg = cmonitor::ConfigManager::loadOrCreate(cfgPath);
        cfg.enableContextMenu = true;
        if (autostart) {
            cfg.autostart = true;
        }
        cmonitor::ConfigManager::save(cfgPath, cfg);
    }

    if (!quiet) {
        if (res.ok) {
            std::wstring text = res.message + s.msgInstallHintWin11;
            if (autostart) {
                text += s.msgAutostartEnabledNote;
            }
            showInfoBox(s.titleInstall, text);
        } else {
            showErrorBox(s.titleInstallError, res.message);
        }
    }
    return res.ok ? 0 : 1;
}

int runUninstall(int argc, wchar_t* argv[]) {
    const auto& s = cmonitor::uiStrings();
    const bool quiet = hasFlag(argc, argv, L"--quiet");

    // Stop running daemon first so displays are restored cleanly before removing Registry entries.
    cmonitor::shutdownRunningDaemon(3000);

    const auto recoveryIni = cmonitor::getDefaultRecoveryIniPath();
    const auto snapshotBin = cmonitor::getDefaultSnapshotBinPath();
    cmonitor::RecoveryCheckpoint cp;
    if (cmonitor::RecoveryStore::load(recoveryIni, snapshotBin, cp)) {
        cmonitor::MonitorManager monitorMgr;
        if (monitorMgr.restoreSnapshot(cp.snapshot).ok) {
            cmonitor::RecoveryStore::remove(recoveryIni, snapshotBin);
        }
    }

    cmonitor::ShellIntegration shell;
    const auto res = shell.uninstall(true, true);

    const auto cfgPath = cmonitor::getDefaultConfigPath();
    if (std::filesystem::exists(cfgPath)) {
        auto cfg = cmonitor::ConfigManager::load(cfgPath);
        cfg.enableContextMenu = false;
        cfg.autostart = false;
        cmonitor::ConfigManager::save(cfgPath, cfg);
    }

    if (!quiet) {
        if (res.ok) {
            showInfoBox(s.titleUninstall, res.message);
        } else {
            showErrorBox(s.titleUninstallError, res.message);
        }
    }
    return res.ok ? 0 : 1;
}

int runRefreshMenu() {
    cmonitor::ShellIntegration shell;
    if (!shell.isInstalled()) {
        return 0;
    }
    cmonitor::MonitorManager monitorMgr;
    const auto res = cmonitor::refreshShellMenuWithCurrentState(
        cmonitor::resolveGuiExePath(), shell, monitorMgr);
    if (!res.ok) {
        showErrorBox(cmonitor::uiStrings().titleRefresh, res.message);
        return 1;
    }
    return 0;
}

int runRestore() {
    const auto& s = cmonitor::uiStrings();
    cmonitor::PipeClient client;
    if (client.isServerRunning(500)) {
        cmonitor::IpcMessage req;
        req.set("cmd", "restore");
        cmonitor::IpcMessage resp;
        if (!client.sendRequest(req, resp, 10000) || !resp.isOk()) {
            showErrorBox(s.titleRestore, resp.getWide("message", s.msgRestoreFailed));
            return 1;
        }
        return 0;
    }

    const auto recoveryIni = cmonitor::getDefaultRecoveryIniPath();
    const auto snapshotBin = cmonitor::getDefaultSnapshotBinPath();
    cmonitor::DisplaySnapshot snapshot;
    if (!cmonitor::MonitorManager::loadSnapshotFiles(recoveryIni, snapshotBin, snapshot)) {
        return 0;
    }

    cmonitor::MonitorManager monitorMgr;
    const auto res = monitorMgr.restoreSnapshot(snapshot);
    if (!res.ok) {
        showErrorBox(s.titleRestore, res.message);
        return 1;
    }
    cmonitor::MonitorManager::removeSnapshotFiles(recoveryIni, snapshotBin);

    cmonitor::ShellIntegration shell;
    if (shell.isInstalled()) {
        cmonitor::refreshShellMenuWithCurrentState(cmonitor::resolveGuiExePath(), shell, monitorMgr);
    }
    return 0;
}

int runStatusDialog() {
    const auto& s = cmonitor::uiStrings();
    cmonitor::ShellIntegration shell;
    std::wstring summary;

    cmonitor::PipeClient client;
    cmonitor::IpcMessage req;
    req.set("cmd", "status");
    cmonitor::IpcMessage resp;
    if (client.sendRequest(req, resp, 800) && resp.isOk()) {
        summary += std::wstring(s.statusDaemonRunning) + resp.getWide("daemonPid") + L")\n";
        summary += std::wstring(s.statusStateLabel) +
                   (resp.get("state") == "locked" ? s.statusStateLocked : s.statusStateIdle) + L"\n";
        summary += std::wstring(s.statusSessionsLabel) + resp.getWide("sessionCount") + L"\n";
        if (!resp.getWide("activeMonitor").empty()) {
            summary += std::wstring(s.statusActiveMonLabel) + resp.getWide("activeMonitor") + L"\n";
        }
    } else {
        summary += s.statusDaemonStopped;
    }

    summary += std::wstring(s.statusMenuLabel) +
               (shell.isInstalled() ? s.statusInstalled : s.statusNotInstalled) + L"\n";
    summary += std::wstring(s.statusAutostartLabel) +
               (shell.isAutostartEnabled() ? s.statusEnabled : s.statusDisabled) + L"\n";
    summary += std::wstring(s.statusConfigLabel) + cmonitor::getDefaultConfigPath().wstring();
    showInfoBox(s.titleStatus, summary);
    return 0;
}

int runSimpleIpc(const char* cmd) {
    cmonitor::PipeClient client;
    cmonitor::IpcMessage req;
    req.set("cmd", cmd);
    cmonitor::IpcMessage resp;
    if (!client.sendRequest(req, resp, 3000) || !resp.isOk()) {
        return 1;
    }
    return 0;
}

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    const auto config = cmonitor::ConfigManager::loadOrCreate(cmonitor::getDefaultConfigPath());
    cmonitor::setActiveLanguage(cmonitor::resolveLanguage(config.language));
    cmonitor::Logger::instance().initialize(
        cmonitor::getDefaultLogPath(),
        config.enableLog,
        cmonitor::LogLevel::Info);

    int argc = 0;
    LPWSTR* rawArgv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!rawArgv) {
        return 1;
    }
    cmonitor::UniqueLocalPtr<LPWSTR> argvGuard(rawArgv);

    // Double-clicking cmonitor.exe starts the background daemon with tray icon
    // if it isn't running yet, or displays the status summary if it already is.
    if (argc < 2) {
        cmonitor::PipeClient client;
        if (!client.isServerRunning(300)) {
            return runDaemon();
        }
        return runStatusDialog();
    }

    const std::wstring cmd = rawArgv[1];
    if (cmd == L"--daemon") {
        return runDaemon();
    }
    if (cmd == L"--launch") {
        return runLaunch(argc, rawArgv);
    }
    if (cmd == L"--install") {
        return runInstall(argc, rawArgv);
    }
    if (cmd == L"--uninstall") {
        return runUninstall(argc, rawArgv);
    }
    if (cmd == L"--refresh-menu") {
        return runRefreshMenu();
    }
    if (cmd == L"--restore") {
        return runRestore();
    }
    if (cmd == L"--status") {
        return runStatusDialog();
    }
    if (cmd == L"--reload-config") {
        return runSimpleIpc("reload-config");
    }
    if (cmd == L"--shutdown") {
        return runSimpleIpc("shutdown");
    }

    showErrorBox(L"CMonitor", std::wstring(cmonitor::uiStrings().msgUnknownCommand) + cmd);
    return 1;
}
