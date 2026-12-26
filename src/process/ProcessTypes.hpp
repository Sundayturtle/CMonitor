#pragma once

#include <windows.h>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace cmonitor {

struct ProcessIdentity {
    DWORD pid = 0;
    uint64_t creationTime = 0;

    bool operator==(const ProcessIdentity& other) const noexcept {
        return pid == other.pid && creationTime == other.creationTime;
    }
};

struct ResolvedTarget {
    std::filesystem::path targetPath;
    std::wstring arguments;
    std::filesystem::path workingDirectory;
};

struct LaunchRequest {
    std::filesystem::path targetPath;
    std::wstring arguments;
    std::filesystem::path workingDirectory;
    int launcherGraceSeconds = 10;
    int launcherWaitSeconds = 2;
    std::unordered_map<std::wstring, std::vector<std::wstring>> launcherRules;
};

struct LaunchResult {
    bool ok = false;
    DWORD win32Error = ERROR_SUCCESS;
    uint64_t sessionId = 0;
    ProcessIdentity rootProcess{};
    bool elevated = false;
    std::wstring message;
};

uint64_t currentFileTimeUint64() noexcept;
bool getProcessCreationTime(DWORD pid, uint64_t& outCreationTime) noexcept;
bool isProcessAlive(const ProcessIdentity& id) noexcept;
std::optional<std::filesystem::path> getProcessImagePath(DWORD pid);
bool matchesLauncherCandidate(const std::filesystem::path& candidateExe,
                              const std::filesystem::path& targetDir,
                              const std::vector<std::wstring>& ruleTargets);

} // namespace cmonitor
