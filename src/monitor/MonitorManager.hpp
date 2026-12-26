#pragma once

#include "monitor/DisplayBackend.hpp"
#include "monitor/MonitorTypes.hpp"

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace cmonitor {

class MonitorManager {
public:
    explicit MonitorManager(std::shared_ptr<IDisplayBackend> backend = nullptr);

    MonitorOpResult enumerateMonitors(std::vector<MonitorInfo>& outMonitors) const;

    MonitorOpResult captureSnapshot(DisplaySnapshot& outSnapshot,
                                    const std::wstring& activeMonitorDevicePath = L"") const;

    MonitorOpResult setPrimaryMonitor(const std::wstring& monitorSelector,
                                      DisplaySnapshot* outSnapshotBeforeSwitch = nullptr) const;

    MonitorOpResult restoreSnapshot(const DisplaySnapshot& snapshot) const;

    static bool saveSnapshotFiles(const DisplaySnapshot& snapshot,
                                  const std::filesystem::path& recoveryIniPath,
                                  const std::filesystem::path& snapshotBinPath);

    static bool loadSnapshotFiles(const std::filesystem::path& recoveryIniPath,
                                  const std::filesystem::path& snapshotBinPath,
                                  DisplaySnapshot& outSnapshot);

    static void removeSnapshotFiles(const std::filesystem::path& recoveryIniPath,
                                    const std::filesystem::path& snapshotBinPath);

private:
    static bool shiftAllSourcesAndNormalize(std::vector<DISPLAYCONFIG_MODE_INFO>& modes,
                                            LONG dx,
                                            LONG dy);

    std::shared_ptr<IDisplayBackend> backend_;
};

} // namespace cmonitor
