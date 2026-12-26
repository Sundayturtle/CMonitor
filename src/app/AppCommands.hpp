#pragma once

#include "monitor/MonitorManager.hpp"
#include "shell/ShellIntegration.hpp"

#include <filesystem>
#include <string>

namespace cmonitor {

struct ParsedLaunchArgs {
    std::wstring monitor;
    std::wstring target;
    std::wstring args;
};

std::filesystem::path getCurrentModuleExePath();
std::filesystem::path resolveGuiExePath();

bool parseLaunchArgs(int argc,
                     wchar_t* argv[],
                     int startIdx,
                     ParsedLaunchArgs& out,
                     std::wstring& outError);

ShellOpResult refreshShellMenuWithCurrentState(const std::filesystem::path& guiExePath,
                                               const ShellIntegration& shell,
                                               const MonitorManager& monitorMgr);

bool shutdownRunningDaemon(DWORD waitMs = 3000);

} // namespace cmonitor
