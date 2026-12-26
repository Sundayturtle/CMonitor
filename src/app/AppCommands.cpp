#include "app/AppCommands.hpp"

#include "common/StringUtils.hpp"
#include "ipc/PipeClient.hpp"

#include <windows.h>

#include <vector>

namespace cmonitor {

std::filesystem::path getCurrentModuleExePath() {
    std::wstring buf(32768, L'\0');
    const DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    if (len == 0) {
        return {};
    }
    buf.resize(len);
    return std::filesystem::path(buf);
}

std::filesystem::path resolveGuiExePath() {
    const auto self = getCurrentModuleExePath();
    if (self.empty()) {
        return {};
    }
    const auto siblingGui = self.parent_path() / L"cmonitor.exe";
    std::error_code ec;
    if (std::filesystem::exists(siblingGui, ec)) {
        return siblingGui;
    }
    return self;
}

bool parseLaunchArgs(int argc,
                     wchar_t* argv[],
                     int startIdx,
                     ParsedLaunchArgs& out,
                     std::wstring& outError) {
    out = ParsedLaunchArgs{};
    outError.clear();

    if (startIdx >= argc) {
        outError = L"Missing monitor and target arguments.";
        return false;
    }

    const std::wstring first = argv[startIdx];
    const bool namedMode = (first == L"--monitor" || first == L"--target" || first == L"--args");

    if (namedMode) {
        for (int i = startIdx; i < argc; ++i) {
            const std::wstring token = argv[i];
            if (token == L"--monitor" && i + 1 < argc) {
                out.monitor = argv[++i];
            } else if (token == L"--target" && i + 1 < argc) {
                out.target = argv[++i];
            } else if (token == L"--args" && i + 1 < argc) {
                out.args = argv[++i];
            } else {
                outError = L"Invalid launch flag or missing value: " + token;
                return false;
            }
        }
    } else {
        if (startIdx + 1 >= argc) {
            outError = L"Usage: --launch <index|devicePath> <targetPath> [args...]";
            return false;
        }
        out.monitor = argv[startIdx];
        out.target = argv[startIdx + 1];
        for (int i = startIdx + 2; i < argc; ++i) {
            if (!out.args.empty()) {
                out.args.push_back(L' ');
            }
            const std::wstring arg = argv[i];
            if (arg.find(L' ') != std::wstring::npos && (arg.empty() || arg.front() != L'"')) {
                out.args += L"\"" + arg + L"\"";
            } else {
                out.args += arg;
            }
        }
    }

    out.monitor = trim(out.monitor);
    out.target = trim(out.target);
    if (out.monitor.empty() || out.target.empty()) {
        outError = L"Both monitor and target path must be specified.";
        return false;
    }
    return true;
}

ShellOpResult refreshShellMenuWithCurrentState(const std::filesystem::path& guiExePath,
                                               const ShellIntegration& shell,
                                               const MonitorManager& monitorMgr) {
    std::vector<MonitorInfo> monitors;
    const auto enumRes = monitorMgr.enumerateMonitors(monitors);
    if (!enumRes.ok) {
        return ShellOpResult{false, enumRes.win32Error, enumRes.message};
    }

    std::wstring lockedPath;
    PipeClient client;
    IpcMessage req;
    req.set("cmd", "status");
    IpcMessage resp;
    if (client.sendRequest(req, resp, 300) && resp.isOk()) {
        if (resp.get("state") == "locked") {
            lockedPath = resp.getWide("activeMonitor");
        }
    }

    return shell.refreshMenu(guiExePath, monitors, lockedPath);
}

bool shutdownRunningDaemon(DWORD waitMs) {
    PipeClient client;
    IpcMessage req;
    req.set("cmd", "shutdown");
    IpcMessage resp;
    if (!client.sendRequest(req, resp, 1500)) {
        return false; // Not running.
    }

    const DWORD start = GetTickCount();
    while ((GetTickCount() - start) < waitMs) {
        if (!client.isServerRunning(150)) {
            return true;
        }
        Sleep(50);
    }
    return false;
}

} // namespace cmonitor
