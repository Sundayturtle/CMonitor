#pragma once

#include "monitor/MonitorTypes.hpp"
#include "process/ProcessTypes.hpp"

#include <filesystem>
#include <vector>

namespace cmonitor {

struct RecoveryCheckpoint {
    DisplaySnapshot snapshot;
    ProcessIdentity daemonProcess{};
    std::vector<ProcessIdentity> trackedProcesses;
};

class RecoveryStore {
public:
    static bool save(const RecoveryCheckpoint& checkpoint,
                     const std::filesystem::path& recoveryIniPath,
                     const std::filesystem::path& snapshotBinPath);

    static bool load(const std::filesystem::path& recoveryIniPath,
                     const std::filesystem::path& snapshotBinPath,
                     RecoveryCheckpoint& outCheckpoint);

    static void remove(const std::filesystem::path& recoveryIniPath,
                       const std::filesystem::path& snapshotBinPath);
};

} // namespace cmonitor
