#include "TestFramework.hpp"

#include "monitor/DisplayBackend.hpp"
#include "monitor/MonitorManager.hpp"

#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <tuple>
#include <vector>

namespace {

struct FakeDisplayMeta {
    std::wstring friendlyName;
    std::wstring devicePath;
    std::wstring gdiName;
};

class FakeDisplayBackend final : public cmonitor::IDisplayBackend {
public:
    std::vector<DISPLAYCONFIG_PATH_INFO> paths;
    std::vector<DISPLAYCONFIG_MODE_INFO> modes;
    std::map<UINT32, FakeDisplayMeta> targetMeta;
    std::map<UINT32, std::wstring> sourceGdi;

    mutable int applyCount = 0;
    mutable UINT32 lastAppliedFlags = 0;
    LONG nextApplyStatus = ERROR_SUCCESS;

    void addDisplay(UINT32 sourceId,
                    UINT32 targetId,
                    UINT32 width,
                    UINT32 height,
                    LONG posX,
                    LONG posY,
                    UINT32 vsyncNum,
                    UINT32 vsyncDen,
                    const std::wstring& friendlyName,
                    const std::wstring& devicePath,
                    const std::wstring& gdiName,
                    UINT32 existingSourceModeIdx = DISPLAYCONFIG_PATH_MODE_IDX_INVALID) {
        UINT32 srcIdx = existingSourceModeIdx;
        if (srcIdx == DISPLAYCONFIG_PATH_MODE_IDX_INVALID) {
            DISPLAYCONFIG_MODE_INFO srcMode{};
            srcMode.infoType = DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE;
            srcMode.id = sourceId;
            srcMode.adapterId = LUID{1, 0};
            srcMode.sourceMode.width = width;
            srcMode.sourceMode.height = height;
            srcMode.sourceMode.position = POINTL{posX, posY};
            srcIdx = static_cast<UINT32>(modes.size());
            modes.push_back(srcMode);
        }

        DISPLAYCONFIG_MODE_INFO tgtMode{};
        tgtMode.infoType = DISPLAYCONFIG_MODE_INFO_TYPE_TARGET;
        tgtMode.id = targetId;
        tgtMode.adapterId = LUID{1, 0};
        tgtMode.targetMode.targetVideoSignalInfo.vSyncFreq = DISPLAYCONFIG_RATIONAL{vsyncNum, vsyncDen};
        const UINT32 tgtIdx = static_cast<UINT32>(modes.size());
        modes.push_back(tgtMode);

        DISPLAYCONFIG_PATH_INFO path{};
        path.sourceInfo.adapterId = LUID{1, 0};
        path.sourceInfo.id = sourceId;
        path.sourceInfo.modeInfoIdx = srcIdx;
        path.targetInfo.adapterId = LUID{1, 0};
        path.targetInfo.id = targetId;
        path.targetInfo.modeInfoIdx = tgtIdx;
        path.targetInfo.refreshRate = DISPLAYCONFIG_RATIONAL{vsyncNum, vsyncDen};
        path.flags = DISPLAYCONFIG_PATH_ACTIVE;
        paths.push_back(path);

        targetMeta[targetId] = FakeDisplayMeta{friendlyName, devicePath, gdiName};
        sourceGdi[sourceId] = gdiName;
    }

    LONG queryActiveDisplayConfig(std::vector<DISPLAYCONFIG_PATH_INFO>& outPaths,
                                  std::vector<DISPLAYCONFIG_MODE_INFO>& outModes) const override {
        outPaths = paths;
        outModes = modes;
        return ERROR_SUCCESS;
    }

    LONG getTargetDeviceName(LUID /*adapterId*/,
                             UINT32 targetId,
                             DISPLAYCONFIG_TARGET_DEVICE_NAME& outName) const override {
        outName = DISPLAYCONFIG_TARGET_DEVICE_NAME{};
        auto it = targetMeta.find(targetId);
        if (it == targetMeta.end()) {
            return ERROR_NOT_FOUND;
        }
        std::wcsncpy(outName.monitorFriendlyDeviceName,
                     it->second.friendlyName.c_str(),
                     std::size(outName.monitorFriendlyDeviceName) - 1);
        std::wcsncpy(outName.monitorDevicePath,
                     it->second.devicePath.c_str(),
                     std::size(outName.monitorDevicePath) - 1);
        return ERROR_SUCCESS;
    }

    LONG getSourceDeviceName(LUID /*adapterId*/,
                             UINT32 sourceId,
                             DISPLAYCONFIG_SOURCE_DEVICE_NAME& outName) const override {
        outName = DISPLAYCONFIG_SOURCE_DEVICE_NAME{};
        auto it = sourceGdi.find(sourceId);
        if (it == sourceGdi.end()) {
            return ERROR_NOT_FOUND;
        }
        std::wcsncpy(outName.viewGdiDeviceName,
                     it->second.c_str(),
                     std::size(outName.viewGdiDeviceName) - 1);
        return ERROR_SUCCESS;
    }

    LONG applyDisplayConfig(std::vector<DISPLAYCONFIG_PATH_INFO>& inPaths,
                            std::vector<DISPLAYCONFIG_MODE_INFO>& inModes,
                            UINT32 flags) const override {
        ++applyCount;
        lastAppliedFlags = flags;
        if (nextApplyStatus != ERROR_SUCCESS) {
            return nextApplyStatus;
        }
        // Cast away const to update fake live desktop state
        auto* self = const_cast<FakeDisplayBackend*>(this);
        self->paths = inPaths;
        self->modes = inModes;
        return ERROR_SUCCESS;
    }
};

std::shared_ptr<FakeDisplayBackend> makeTwoMonitorBackend() {
    auto b = std::make_shared<FakeDisplayBackend>();
    b->addDisplay(0, 100, 2560, 1440, 0, 0, 144000, 1000,
                  L"LG ULTRAGEAR", L"\\\\?\\DISPLAY#GSM0001#1", L"\\\\.\\DISPLAY1");
    b->addDisplay(1, 200, 1920, 1080, 2560, 0, 59940, 1000,
                  L"DELL U2419H", L"\\\\?\\DISPLAY#DEL0002#2", L"\\\\.\\DISPLAY2");
    return b;
}

std::filesystem::path makeTempDir(const std::wstring& suffix) {
    const auto base = std::filesystem::temp_directory_path() / (L"cmonitor_mon_" + suffix);
    std::error_code ec;
    std::filesystem::remove_all(base, ec);
    std::filesystem::create_directories(base, ec);
    return base;
}

} // namespace

CM_TEST(test_enumerate_two_monitors_and_refresh_rates) {
    auto backend = makeTwoMonitorBackend();
    cmonitor::MonitorManager mgr(backend);

    std::vector<cmonitor::MonitorInfo> monitors;
    const auto res = mgr.enumerateMonitors(monitors);
    CM_EXPECT_TRUE(res.ok);
    CM_EXPECT_EQ(monitors.size(), static_cast<size_t>(2));

    CM_EXPECT_EQ(monitors[0].index, 1);
    CM_EXPECT_EQ(monitors[0].friendlyName, std::wstring(L"LG ULTRAGEAR"));
    CM_EXPECT_EQ(monitors[0].width, static_cast<UINT32>(2560));
    CM_EXPECT_EQ(monitors[0].height, static_cast<UINT32>(1440));
    CM_EXPECT_NEAR(monitors[0].refreshRateHz, 144.0, 0.01);
    CM_EXPECT_TRUE(monitors[0].isPrimary);

    CM_EXPECT_EQ(monitors[1].index, 2);
    CM_EXPECT_EQ(monitors[1].friendlyName, std::wstring(L"DELL U2419H"));
    CM_EXPECT_NEAR(monitors[1].refreshRateHz, 59.94, 0.01);
    CM_EXPECT_FALSE(monitors[1].isPrimary);
    CM_EXPECT_EQ(cmonitor::formatRefreshRate(monitors[1].refreshRateHz), std::wstring(L"59.94"));
}

CM_TEST(test_enumerate_zero_denominator_and_empty_friendly_name) {
    auto backend = std::make_shared<FakeDisplayBackend>();
    backend->addDisplay(0, 100, 1920, 1080, 0, 0, 60000, 0,
                        L"", L"\\\\?\\DISPLAY#UNK0001#1", L"\\\\.\\DISPLAY1");

    cmonitor::MonitorManager mgr(backend);
    std::vector<cmonitor::MonitorInfo> monitors;
    const auto res = mgr.enumerateMonitors(monitors);
    CM_EXPECT_TRUE(res.ok);
    CM_EXPECT_EQ(monitors.size(), static_cast<size_t>(1));
    CM_EXPECT_NEAR(monitors[0].refreshRateHz, 0.0, 0.001);
    CM_EXPECT_EQ(monitors[0].friendlyName, std::wstring(L"\\\\.\\DISPLAY1"));
    CM_EXPECT_EQ(cmonitor::formatRefreshRate(monitors[0].refreshRateHz), std::wstring(L"?"));
}

CM_TEST(test_enumerate_and_switch_cloned_displays) {
    auto backend = std::make_shared<FakeDisplayBackend>();
    // Two cloned targets sharing sourceId=0 and sourceModeIdx=0
    backend->addDisplay(0, 100, 1920, 1080, 0, 0, 60, 1,
                        L"Clone Primary A", L"\\\\?\\DISPLAY#CLN0001#1", L"\\\\.\\DISPLAY1");
    backend->addDisplay(0, 101, 1920, 1080, 0, 0, 60, 1,
                        L"Clone Primary B", L"\\\\?\\DISPLAY#CLN0002#2", L"\\\\.\\DISPLAY1", 0);
    // Extended secondary monitor at (1920, 0)
    backend->addDisplay(1, 200, 2560, 1440, 1920, 0, 144, 1,
                        L"Extended Monitor", L"\\\\?\\DISPLAY#EXT0003#3", L"\\\\.\\DISPLAY2");

    cmonitor::MonitorManager mgr(backend);
    std::vector<cmonitor::MonitorInfo> monitors;
    CM_EXPECT_TRUE(mgr.enumerateMonitors(monitors).ok);
    CM_EXPECT_EQ(monitors.size(), static_cast<size_t>(2));

    const auto switchRes = mgr.setPrimaryMonitor(L"2");
    CM_EXPECT_TRUE(switchRes.ok);

    // Verify source mode 0 was shifted ONCE by -1920, not twice (-3840)
    CM_EXPECT_EQ(backend->modes[0].sourceMode.position.x, static_cast<LONG>(-1920));
    CM_EXPECT_EQ(backend->modes[0].sourceMode.position.y, static_cast<LONG>(0));
}

CM_TEST(test_set_primary_shifts_coordinates_without_save_to_database) {
    auto backend = makeTwoMonitorBackend();
    cmonitor::MonitorManager mgr(backend);

    cmonitor::DisplaySnapshot snapshot;
    const auto res = mgr.setPrimaryMonitor(L"2", &snapshot);
    CM_EXPECT_TRUE(res.ok);
    CM_EXPECT_EQ(backend->applyCount, 1);
    CM_EXPECT_TRUE((backend->lastAppliedFlags & SDC_APPLY) != 0);
    CM_EXPECT_TRUE((backend->lastAppliedFlags & SDC_USE_SUPPLIED_DISPLAY_CONFIG) != 0);
    CM_EXPECT_TRUE((backend->lastAppliedFlags & SDC_ALLOW_CHANGES) != 0);
    CM_EXPECT_TRUE((backend->lastAppliedFlags & SDC_SAVE_TO_DATABASE) == 0);

    std::vector<cmonitor::MonitorInfo> after;
    CM_EXPECT_TRUE(mgr.enumerateMonitors(after).ok);
    CM_EXPECT_FALSE(after[0].isPrimary);
    CM_EXPECT_EQ(after[0].posX, static_cast<LONG>(-2560));
    CM_EXPECT_TRUE(after[1].isPrimary);
    CM_EXPECT_EQ(after[1].posX, static_cast<LONG>(0));
    CM_EXPECT_EQ(snapshot.originalPrimaryDevicePath, std::wstring(L"\\\\?\\DISPLAY#GSM0001#1"));
    CM_EXPECT_EQ(snapshot.activeMonitorDevicePath, std::wstring(L"\\\\?\\DISPLAY#DEL0002#2"));
}

CM_TEST(test_set_primary_noop_when_already_primary) {
    auto backend = makeTwoMonitorBackend();
    cmonitor::MonitorManager mgr(backend);

    const auto res = mgr.setPrimaryMonitor(L"1");
    CM_EXPECT_TRUE(res.ok);
    CM_EXPECT_EQ(backend->applyCount, 0);
}

CM_TEST(test_restore_exact_when_topology_unchanged) {
    auto backend = makeTwoMonitorBackend();
    cmonitor::MonitorManager mgr(backend);

    cmonitor::DisplaySnapshot snapshot;
    CM_EXPECT_TRUE(mgr.setPrimaryMonitor(L"\\\\?\\DISPLAY#DEL0002#2", &snapshot).ok);
    CM_EXPECT_EQ(backend->applyCount, 1);

    const auto restoreRes = mgr.restoreSnapshot(snapshot);
    CM_EXPECT_TRUE(restoreRes.ok);
    CM_EXPECT_FALSE(restoreRes.warning);
    CM_EXPECT_EQ(backend->applyCount, 2);
    CM_EXPECT_TRUE((backend->lastAppliedFlags & SDC_SAVE_TO_DATABASE) == 0);

    std::vector<cmonitor::MonitorInfo> after;
    CM_EXPECT_TRUE(mgr.enumerateMonitors(after).ok);
    CM_EXPECT_TRUE(after[0].isPrimary);
    CM_EXPECT_EQ(after[1].posX, static_cast<LONG>(2560));
}

CM_TEST(test_restore_adaptive_when_secondary_unplugged) {
    auto backend = makeTwoMonitorBackend();
    cmonitor::MonitorManager mgr(backend);

    cmonitor::DisplaySnapshot snapshot;
    CM_EXPECT_TRUE(mgr.setPrimaryMonitor(L"2", &snapshot).ok);

    // Unplug monitor 2 while monitor 1 is at (-2560, 0)
    backend->paths.erase(backend->paths.begin() + 1);

    const auto restoreRes = mgr.restoreSnapshot(snapshot);
    CM_EXPECT_TRUE(restoreRes.ok);
    CM_EXPECT_FALSE(restoreRes.warning);

    std::vector<cmonitor::MonitorInfo> after;
    CM_EXPECT_TRUE(mgr.enumerateMonitors(after).ok);
    CM_EXPECT_EQ(after.size(), static_cast<size_t>(1));
    CM_EXPECT_TRUE(after[0].isPrimary);
    CM_EXPECT_EQ(after[0].posX, static_cast<LONG>(0));
}

CM_TEST(test_restore_graceful_when_original_primary_unplugged) {
    auto backend = makeTwoMonitorBackend();
    cmonitor::MonitorManager mgr(backend);

    cmonitor::DisplaySnapshot snapshot;
    CM_EXPECT_TRUE(mgr.setPrimaryMonitor(L"2", &snapshot).ok);
    const int appliesBeforeRestore = backend->applyCount;

    // Unplug original primary (monitor 1)
    backend->paths.erase(backend->paths.begin());

    const auto restoreRes = mgr.restoreSnapshot(snapshot);
    CM_EXPECT_TRUE(restoreRes.ok);
    CM_EXPECT_TRUE(restoreRes.warning);
    CM_EXPECT_EQ(backend->applyCount, appliesBeforeRestore);
}

CM_TEST(test_snapshot_persistence_and_corrupted_bin_fallback) {
    const auto dir = makeTempDir(L"snap");
    const auto iniPath = dir / L"recovery.ini";
    const auto binPath = dir / L"snapshot.bin";

    auto backend = makeTwoMonitorBackend();
    cmonitor::MonitorManager mgr(backend);

    cmonitor::DisplaySnapshot saved;
    CM_EXPECT_TRUE(mgr.setPrimaryMonitor(L"2", &saved).ok);
    CM_EXPECT_TRUE(cmonitor::MonitorManager::saveSnapshotFiles(saved, iniPath, binPath));

    cmonitor::DisplaySnapshot loaded;
    CM_EXPECT_TRUE(cmonitor::MonitorManager::loadSnapshotFiles(iniPath, binPath, loaded));
    CM_EXPECT_EQ(loaded.originalPrimaryDevicePath, saved.originalPrimaryDevicePath);
    CM_EXPECT_EQ(loaded.paths.size(), saved.paths.size());
    CM_EXPECT_EQ(loaded.modes.size(), saved.modes.size());

    // Corrupt/truncate snapshot.bin -> adaptive fallback must still restore original primary
    {
        std::ofstream corrupt(binPath, std::ios::binary | std::ios::trunc);
        corrupt << "TRUNC";
    }

    cmonitor::DisplaySnapshot loadedFallback;
    CM_EXPECT_TRUE(cmonitor::MonitorManager::loadSnapshotFiles(iniPath, binPath, loadedFallback));
    CM_EXPECT_EQ(loadedFallback.originalPrimaryDevicePath, saved.originalPrimaryDevicePath);
    CM_EXPECT_TRUE(loadedFallback.paths.empty());
    CM_EXPECT_TRUE(loadedFallback.modes.empty());

    const auto restoreRes = mgr.restoreSnapshot(loadedFallback);
    CM_EXPECT_TRUE(restoreRes.ok);
    std::vector<cmonitor::MonitorInfo> after;
    CM_EXPECT_TRUE(mgr.enumerateMonitors(after).ok);
    CM_EXPECT_TRUE(after[0].isPrimary);

    cmonitor::MonitorManager::removeSnapshotFiles(iniPath, binPath);
    CM_EXPECT_FALSE(std::filesystem::exists(iniPath));
    CM_EXPECT_FALSE(std::filesystem::exists(binPath));

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}
