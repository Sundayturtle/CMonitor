#include "app/AppCommands.hpp"
#include "common/I18n.hpp"
#include "common/Logger.hpp"
#include "common/Paths.hpp"
#include "common/StringUtils.hpp"
#include "config/ConfigManager.hpp"
#include "ipc/Coordinator.hpp"
#include "ipc/PipeClient.hpp"
#include "ipc/RecoveryStore.hpp"
#include "monitor/MonitorManager.hpp"
#include "shell/ShellIntegration.hpp"

#include <windows.h>

#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

namespace {

cmonitor::Coordinator* g_activeCoordinator = nullptr;

BOOL WINAPI consoleCtrlHandler(DWORD ctrlType) {
    if (ctrlType == CTRL_C_EVENT || ctrlType == CTRL_BREAK_EVENT ||
        ctrlType == CTRL_CLOSE_EVENT || ctrlType == CTRL_LOGOFF_EVENT ||
        ctrlType == CTRL_SHUTDOWN_EVENT) {
        if (g_activeCoordinator) {
            g_activeCoordinator->stop();
        }
        return TRUE;
    }
    return FALSE;
}

void printLine(const std::wstring& text) {
    std::cout << cmonitor::wideToUtf8(text) << "\n";
}

bool hasFlag(int argc, wchar_t* argv[], const wchar_t* flag) {
    for (int i = 1; i < argc; ++i) {
        if (_wcsicmp(argv[i], flag) == 0) {
            return true;
        }
    }
    return false;
}

void printUsage() {
    printLine(L"CMonitor CLI (Stage 4)");
    printLine(L"Usage:");
    printLine(L"  cmonitor-cli --list");
    printLine(L"  cmonitor-cli --launch <index|devicePath> <targetPath> [args...]");
    printLine(L"  cmonitor-cli --launch --monitor <index|devicePath> --target <targetPath> [--args <args>]");
    printLine(L"  cmonitor-cli --status");
    printLine(L"  cmonitor-cli --install [--autostart]");
    printLine(L"  cmonitor-cli --uninstall");
    printLine(L"  cmonitor-cli --refresh-menu");
    printLine(L"  cmonitor-cli --autostart <on|off>");
    printLine(L"  cmonitor-cli --set-primary <index|devicePath>");
    printLine(L"  cmonitor-cli --restore");
    printLine(L"  cmonitor-cli --reload-config");
    printLine(L"  cmonitor-cli --shutdown");
    printLine(L"  cmonitor-cli --test-switch <index|devicePath> [seconds]");
    printLine(L"  cmonitor-cli --daemon");
    printLine(L"  cmonitor-cli --help");
}

int cmdList(const cmonitor::MonitorManager& mgr) {
    std::vector<cmonitor::MonitorInfo> monitors;
    const auto res = mgr.enumerateMonitors(monitors);
    if (!res.ok) {
        printLine(L"Error: " + res.message);
        return 1;
    }
    printLine(L"Detected monitors: " + std::to_wstring(monitors.size()));
    for (const auto& m : monitors) {
        printLine(L"  " + cmonitor::formatMonitorLabel(m));
        printLine(L"    GDI:      " + m.gdiDeviceName);
        printLine(L"    Position: (" + std::to_wstring(m.posX) + L", " + std::to_wstring(m.posY) + L")");
        printLine(L"    Path:     " + m.devicePath);
    }
    return 0;
}

int cmdDaemon() {
    cmonitor::Coordinator coordinator;
    g_activeCoordinator = &coordinator;
    SetConsoleCtrlHandler(consoleCtrlHandler, TRUE);

    if (!coordinator.start()) {
        g_activeCoordinator = nullptr;
        printLine(L"Error: failed to start coordinator.");
        return 1;
    }

    coordinator.waitUntilStopped();
    g_activeCoordinator = nullptr;
    return 0;
}

int cmdLaunch(int argc, wchar_t* argv[]) {
    cmonitor::ParsedLaunchArgs parsed;
    std::wstring parseErr;
    if (!cmonitor::parseLaunchArgs(argc, argv, 2, parsed, parseErr)) {
        printLine(L"Error: " + parseErr);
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
        printLine(L"Error: " + resp.getWide("message", L"Failed to communicate with coordinator."));
        return 1;
    }
    if (!resp.isOk()) {
        printLine(L"Error (" + std::to_wstring(static_cast<int>(resp.errorCode())) + L"): " +
                  resp.getWide("message", L"Launch failed."));
        return 1;
    }

    printLine(L"OK: launched PID=" + resp.getWide("pid") +
              L", sessionId=" + resp.getWide("sessionId") +
              L", monitor=" + resp.getWide("monitor"));
    return 0;
}

int cmdStatus() {
    cmonitor::ShellIntegration shell;
    cmonitor::PipeClient client;
    cmonitor::IpcMessage req;
    req.set("cmd", "status");
    cmonitor::IpcMessage resp;

    if (client.sendRequest(req, resp, 1500) && resp.isOk()) {
        printLine(L"Coordinator: RUNNING (PID=" + resp.getWide("daemonPid") + L")");
        printLine(L"State:       " + resp.getWide("state"));
        printLine(L"Resident:    " + std::wstring(resp.get("residentMode") == "1" ? L"true" : L"false"));
        printLine(L"Sessions:    " + resp.getWide("sessionCount"));
        const std::wstring activeMon = resp.getWide("activeMonitor");
        if (!activeMon.empty()) {
            printLine(L"Active Mon:  " + activeMon);
        }
        const std::wstring pids = resp.getWide("pids");
        if (!pids.empty()) {
            printLine(L"Tracked PID: " + pids);
        }
    } else {
        printLine(L"Coordinator: STOPPED");
        cmonitor::RecoveryCheckpoint cp;
        if (cmonitor::RecoveryStore::load(
                cmonitor::getDefaultRecoveryIniPath(),
                cmonitor::getDefaultSnapshotBinPath(), cp)) {
            printLine(L"Recovery:    PENDING (originalPrimary=" + cp.snapshot.originalPrimaryDevicePath + L")");
            printLine(L"Hint:        run 'cmonitor-cli --restore' to recover display configuration.");
        } else {
            printLine(L"Recovery:    clean");
        }
    }

    printLine(L"Shell menu:  " + std::wstring(shell.isInstalled() ? L"installed" : L"not installed"));
    printLine(L"Autostart:   " + std::wstring(shell.isAutostartEnabled() ? L"enabled" : L"disabled"));
    return 0;
}

int cmdInstall(int argc, wchar_t* argv[], const cmonitor::MonitorManager& mgr) {
    const bool autostart = hasFlag(argc, argv, L"--autostart");
    std::vector<cmonitor::MonitorInfo> monitors;
    const auto enumRes = mgr.enumerateMonitors(monitors);
    if (!enumRes.ok) {
        printLine(L"Error: " + enumRes.message);
        return 1;
    }

    cmonitor::ShellIntegration shell;
    const auto guiExe = cmonitor::resolveGuiExePath();
    const auto res = shell.install(guiExe, monitors, L"", autostart, true);
    if (!res.ok) {
        printLine(L"Error: " + res.message);
        return 1;
    }
    {
        const auto cfgPath = cmonitor::getDefaultConfigPath();
        auto cfg = cmonitor::ConfigManager::loadOrCreate(cfgPath);
        cfg.enableContextMenu = true;
        if (autostart) {
            cfg.autostart = true;
        }
        cmonitor::ConfigManager::save(cfgPath, cfg);
    }
    printLine(L"OK: " + res.message);
    printLine(L"Executable: " + guiExe.wstring());
    if (autostart) {
        printLine(L"Autostart:  enabled");
    }
    return 0;
}

int cmdUninstall(const cmonitor::MonitorManager& mgr) {
    cmonitor::shutdownRunningDaemon(3000);

    const auto recoveryIni = cmonitor::getDefaultRecoveryIniPath();
    const auto snapshotBin = cmonitor::getDefaultSnapshotBinPath();
    cmonitor::RecoveryCheckpoint cp;
    if (cmonitor::RecoveryStore::load(recoveryIni, snapshotBin, cp)) {
        if (mgr.restoreSnapshot(cp.snapshot).ok) {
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
    if (!res.ok) {
        printLine(L"Error: " + res.message);
        return 1;
    }
    printLine(L"OK: " + res.message);
    return 0;
}

int cmdRefreshMenu(const cmonitor::MonitorManager& mgr) {
    cmonitor::ShellIntegration shell;
    const auto res = cmonitor::refreshShellMenuWithCurrentState(
        cmonitor::resolveGuiExePath(), shell, mgr);
    if (!res.ok) {
        printLine(L"Error: " + res.message);
        return 1;
    }
    printLine(L"OK: " + res.message);
    return 0;
}

int cmdAutostart(int argc, wchar_t* argv[]) {
    if (argc < 3) {
        printLine(L"Error: --autostart requires <on|off>.");
        return 1;
    }
    const std::wstring val = cmonitor::toLower(argv[2]);
    bool enable = false;
    if (val == L"on" || val == L"enable" || val == L"1" || val == L"true") {
        enable = true;
    } else if (val == L"off" || val == L"disable" || val == L"0" || val == L"false") {
        enable = false;
    } else {
        printLine(L"Error: expected 'on' or 'off'.");
        return 1;
    }

    cmonitor::ShellIntegration shell;
    const auto res = shell.setAutostart(cmonitor::resolveGuiExePath(), enable);
    if (!res.ok) {
        printLine(L"Error: " + res.message);
        return 1;
    }
    const auto cfgPath = cmonitor::getDefaultConfigPath();
    auto cfg = cmonitor::ConfigManager::loadOrCreate(cfgPath);
    cfg.autostart = enable;
    cmonitor::ConfigManager::save(cfgPath, cfg);
    cmonitor::PipeClient client;
    if (client.isServerRunning(300)) {
        cmonitor::IpcMessage reloadReq;
        reloadReq.set("cmd", "reload-config");
        cmonitor::IpcMessage resp;
        client.sendRequest(reloadReq, resp, 1000);
    }
    printLine(L"OK: " + res.message);
    return 0;
}

int cmdSetPrimary(const cmonitor::MonitorManager& mgr,
                  const cmonitor::AppConfig& cfg,
                  const std::wstring& selector) {
    cmonitor::PipeClient client;
    if (client.isServerRunning(500)) {
        cmonitor::IpcMessage req;
        req.set("cmd", "set-primary");
        req.setWide("monitor", selector);
        cmonitor::IpcMessage resp;
        if (!client.sendRequest(req, resp, 10000) || !resp.isOk()) {
            printLine(L"Error: " + resp.getWide("message", L"Failed to set primary monitor."));
            return 1;
        }
        printLine(L"OK: " + resp.getWide("message"));
        return 0;
    }

    const auto recoveryIni = cmonitor::getDefaultRecoveryIniPath();
    const auto snapshotBin = cmonitor::getDefaultSnapshotBinPath();
    const bool hasExistingSnapshot = std::filesystem::exists(recoveryIni);

    cmonitor::DisplaySnapshot snapshot;
    const auto res = mgr.setPrimaryMonitor(selector, hasExistingSnapshot ? nullptr : &snapshot);
    if (!res.ok) {
        printLine(L"Error: " + res.message);
        return 1;
    }

    if (!hasExistingSnapshot && !snapshot.originalPrimaryDevicePath.empty()) {
        if (!cmonitor::MonitorManager::saveSnapshotFiles(snapshot, recoveryIni, snapshotBin)) {
            printLine(L"Warning: primary switched, but failed to save recovery snapshot.");
        }
    }

    if (cfg.switchSettleDelayMs > 0) {
        Sleep(static_cast<DWORD>(cfg.switchSettleDelayMs));
    }

    printLine(L"OK: " + res.message);
    return 0;
}

int cmdRestore(const cmonitor::MonitorManager& mgr) {
    cmonitor::PipeClient client;
    if (client.isServerRunning(500)) {
        cmonitor::IpcMessage req;
        req.set("cmd", "restore");
        cmonitor::IpcMessage resp;
        if (!client.sendRequest(req, resp, 10000) || !resp.isOk()) {
            printLine(L"Error: " + resp.getWide("message", L"Restore failed."));
            return 1;
        }
        printLine(L"OK: " + resp.getWide("message"));
        return 0;
    }

    const auto recoveryIni = cmonitor::getDefaultRecoveryIniPath();
    const auto snapshotBin = cmonitor::getDefaultSnapshotBinPath();

    cmonitor::DisplaySnapshot snapshot;
    if (!cmonitor::MonitorManager::loadSnapshotFiles(recoveryIni, snapshotBin, snapshot)) {
        printLine(L"No valid recovery snapshot found at: " + recoveryIni.wstring());
        return 1;
    }

    const auto res = mgr.restoreSnapshot(snapshot);
    if (!res.ok) {
        printLine(L"Error: " + res.message);
        return 1;
    }

    cmonitor::MonitorManager::removeSnapshotFiles(recoveryIni, snapshotBin);
    cmonitor::ShellIntegration shell;
    if (shell.isInstalled()) {
        cmonitor::refreshShellMenuWithCurrentState(cmonitor::resolveGuiExePath(), shell, mgr);
    }
    printLine((res.warning ? L"Warning: " : L"OK: ") + res.message);
    return 0;
}

int cmdSimpleIpc(const char* cmdName) {
    cmonitor::PipeClient client;
    cmonitor::IpcMessage req;
    req.set("cmd", cmdName);
    cmonitor::IpcMessage resp;
    if (!client.sendRequest(req, resp, 5000)) {
        printLine(L"Coordinator is not running.");
        return 1;
    }
    if (!resp.isOk()) {
        printLine(L"Error: " + resp.getWide("message"));
        return 1;
    }
    printLine(L"OK: " + resp.getWide("message"));
    return 0;
}

int cmdTestSwitch(const cmonitor::MonitorManager& mgr,
                  const std::wstring& selector,
                  int seconds) {
    if (seconds < 1) {
        seconds = 1;
    }
    const auto recoveryIni = cmonitor::getDefaultRecoveryIniPath();
    const auto snapshotBin = cmonitor::getDefaultSnapshotBinPath();

    printLine(L"[1/3] Capturing current display snapshot and switching primary...");
    cmonitor::DisplaySnapshot snapshot;
    const auto switchRes = mgr.setPrimaryMonitor(selector, &snapshot);
    if (!switchRes.ok) {
        printLine(L"Error: " + switchRes.message);
        return 1;
    }

    cmonitor::MonitorManager::saveSnapshotFiles(snapshot, recoveryIni, snapshotBin);
    printLine(L"[2/3] Waiting " + std::to_wstring(seconds) + L" second(s)...");
    Sleep(static_cast<DWORD>(seconds) * 1000);

    printLine(L"[3/3] Restoring original display configuration...");
    const auto restoreRes = mgr.restoreSnapshot(snapshot);
    if (!restoreRes.ok) {
        printLine(L"Error during restore: " + restoreRes.message);
        printLine(L"Recovery files kept at: " + recoveryIni.wstring());
        return 1;
    }

    cmonitor::MonitorManager::removeSnapshotFiles(recoveryIni, snapshotBin);
    printLine((restoreRes.warning ? L"Warning: " : L"OK: ") + restoreRes.message);
    return 0;
}

} // namespace

int wmain(int argc, wchar_t* argv[]) {
    SetConsoleOutputCP(CP_UTF8);

    const auto config = cmonitor::ConfigManager::load(cmonitor::getDefaultConfigPath());
    cmonitor::setActiveLanguage(cmonitor::resolveLanguage(config.language));
    cmonitor::Logger::instance().initialize(
        cmonitor::getDefaultLogPath(),
        config.enableLog,
        cmonitor::LogLevel::Info);

    cmonitor::MonitorManager manager;

    if (argc < 2) {
        printUsage();
        return 1;
    }

    const std::wstring cmd = argv[1];
    if (cmd == L"--help" || cmd == L"-h" || cmd == L"/?") {
        printUsage();
        return 0;
    }
    if (cmd == L"--list" || cmd == L"--list-monitors") {
        return cmdList(manager);
    }
    if (cmd == L"--daemon") {
        return cmdDaemon();
    }
    if (cmd == L"--launch") {
        return cmdLaunch(argc, argv);
    }
    if (cmd == L"--status") {
        return cmdStatus();
    }
    if (cmd == L"--install") {
        return cmdInstall(argc, argv, manager);
    }
    if (cmd == L"--uninstall") {
        return cmdUninstall(manager);
    }
    if (cmd == L"--refresh-menu") {
        return cmdRefreshMenu(manager);
    }
    if (cmd == L"--autostart") {
        return cmdAutostart(argc, argv);
    }
    if (cmd == L"--set-primary") {
        if (argc < 3) {
            printLine(L"Error: --set-primary requires <index|devicePath>.");
            return 1;
        }
        return cmdSetPrimary(manager, config, argv[2]);
    }
    if (cmd == L"--restore") {
        return cmdRestore(manager);
    }
    if (cmd == L"--reload-config") {
        return cmdSimpleIpc("reload-config");
    }
    if (cmd == L"--shutdown") {
        return cmdSimpleIpc("shutdown");
    }
    if (cmd == L"--test-switch") {
        if (argc < 3) {
            printLine(L"Error: --test-switch requires <index|devicePath> [seconds].");
            return 1;
        }
        int seconds = 3;
        if (argc >= 4) {
            try {
                seconds = std::stoi(argv[3]);
            } catch (...) {
                printLine(L"Error: invalid seconds value.");
                return 1;
            }
        }
        return cmdTestSwitch(manager, argv[2], seconds);
    }

    printLine(L"Error: unknown command '" + cmd + L"'.");
    printUsage();
    return 1;
}
