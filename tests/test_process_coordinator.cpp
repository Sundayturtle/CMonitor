#include "TestFramework.hpp"

#include "common/WinHandle.hpp"
#include "config/ConfigManager.hpp"
#include "ipc/Coordinator.hpp"
#include "ipc/PipeClient.hpp"
#include "ipc/RecoveryStore.hpp"
#include "monitor/DisplayBackend.hpp"
#include "process/ProcessManager.hpp"
#include "process/ShortcutResolver.hpp"

#include <shlobj.h>
#include <shobjidl.h>

#include <atomic>
#include <condition_variable>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace {

std::atomic<int> g_testCounter{1};

std::filesystem::path makeUniqueTempDir(const std::wstring& prefix) {
    const int id = g_testCounter.fetch_add(1);
    const auto dir = std::filesystem::temp_directory_path() /
                     (L"cmonitor_s3_" + prefix + L"_" + std::to_wstring(GetCurrentProcessId()) +
                      L"_" + std::to_wstring(id));
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    return dir;
}

std::wstring makeUniqueName(const std::wstring& prefix) {
    const int id = g_testCounter.fetch_add(1);
    return prefix + std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(id);
}

struct FakeMeta {
    std::wstring friendly;
    std::wstring path;
    std::wstring gdi;
};

class FakeBackend final : public cmonitor::IDisplayBackend {
public:
    std::vector<DISPLAYCONFIG_PATH_INFO> paths;
    std::vector<DISPLAYCONFIG_MODE_INFO> modes;
    std::map<UINT32, FakeMeta> meta;
    std::map<UINT32, std::wstring> gdi;
    mutable std::mutex mtx;
    mutable int applyCount = 0;
    mutable UINT32 lastFlags = 0;

    static std::shared_ptr<FakeBackend> makeTwoMonitors() {
        auto b = std::make_shared<FakeBackend>();
        b->add(0, 100, 2560, 1440, 0, 0, 144000, 1000,
               L"Monitor One", L"\\\\?\\DISPLAY#AAA0001#1", L"\\\\.\\DISPLAY1");
        b->add(1, 200, 1920, 1080, 2560, 0, 60000, 1000,
               L"Monitor Two", L"\\\\?\\DISPLAY#BBB0002#2", L"\\\\.\\DISPLAY2");
        return b;
    }

    void add(UINT32 srcId, UINT32 tgtId, UINT32 w, UINT32 h, LONG x, LONG y,
             UINT32 num, UINT32 den, const std::wstring& friendly,
             const std::wstring& path, const std::wstring& gdiName) {
        DISPLAYCONFIG_MODE_INFO sm{};
        sm.infoType = DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE;
        sm.id = srcId;
        sm.adapterId = LUID{1, 0};
        sm.sourceMode.width = w;
        sm.sourceMode.height = h;
        sm.sourceMode.position = POINTL{x, y};
        const UINT32 smIdx = static_cast<UINT32>(modes.size());
        modes.push_back(sm);

        DISPLAYCONFIG_MODE_INFO tm{};
        tm.infoType = DISPLAYCONFIG_MODE_INFO_TYPE_TARGET;
        tm.id = tgtId;
        tm.adapterId = LUID{1, 0};
        tm.targetMode.targetVideoSignalInfo.vSyncFreq = DISPLAYCONFIG_RATIONAL{num, den};
        const UINT32 tmIdx = static_cast<UINT32>(modes.size());
        modes.push_back(tm);

        DISPLAYCONFIG_PATH_INFO p{};
        p.sourceInfo.adapterId = LUID{1, 0};
        p.sourceInfo.id = srcId;
        p.sourceInfo.modeInfoIdx = smIdx;
        p.targetInfo.adapterId = LUID{1, 0};
        p.targetInfo.id = tgtId;
        p.targetInfo.modeInfoIdx = tmIdx;
        p.targetInfo.refreshRate = DISPLAYCONFIG_RATIONAL{num, den};
        p.flags = DISPLAYCONFIG_PATH_ACTIVE;
        paths.push_back(p);

        meta[tgtId] = FakeMeta{friendly, path, gdiName};
        gdi[srcId] = gdiName;
    }

    LONG primarySourceId() const {
        std::lock_guard<std::mutex> lock(mtx);
        for (const auto& m : modes) {
            if (m.infoType == DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE &&
                m.sourceMode.position.x == 0 && m.sourceMode.position.y == 0) {
                return static_cast<LONG>(m.id);
            }
        }
        return -1;
    }

    LONG queryActiveDisplayConfig(std::vector<DISPLAYCONFIG_PATH_INFO>& outPaths,
                                  std::vector<DISPLAYCONFIG_MODE_INFO>& outModes) const override {
        std::lock_guard<std::mutex> lock(mtx);
        outPaths = paths;
        outModes = modes;
        return ERROR_SUCCESS;
    }

    LONG getTargetDeviceName(LUID, UINT32 targetId,
                             DISPLAYCONFIG_TARGET_DEVICE_NAME& outName) const override {
        std::lock_guard<std::mutex> lock(mtx);
        outName = DISPLAYCONFIG_TARGET_DEVICE_NAME{};
        auto it = meta.find(targetId);
        if (it == meta.end()) {
            return ERROR_NOT_FOUND;
        }
        std::wcsncpy(outName.monitorFriendlyDeviceName, it->second.friendly.c_str(),
                     std::size(outName.monitorFriendlyDeviceName) - 1);
        std::wcsncpy(outName.monitorDevicePath, it->second.path.c_str(),
                     std::size(outName.monitorDevicePath) - 1);
        return ERROR_SUCCESS;
    }

    LONG getSourceDeviceName(LUID, UINT32 sourceId,
                             DISPLAYCONFIG_SOURCE_DEVICE_NAME& outName) const override {
        std::lock_guard<std::mutex> lock(mtx);
        outName = DISPLAYCONFIG_SOURCE_DEVICE_NAME{};
        auto it = gdi.find(sourceId);
        if (it == gdi.end()) {
            return ERROR_NOT_FOUND;
        }
        std::wcsncpy(outName.viewGdiDeviceName, it->second.c_str(),
                     std::size(outName.viewGdiDeviceName) - 1);
        return ERROR_SUCCESS;
    }

    LONG applyDisplayConfig(std::vector<DISPLAYCONFIG_PATH_INFO>& inPaths,
                            std::vector<DISPLAYCONFIG_MODE_INFO>& inModes,
                            UINT32 flags) const override {
        std::lock_guard<std::mutex> lock(mtx);
        ++applyCount;
        lastFlags = flags;
        auto* self = const_cast<FakeBackend*>(this);
        self->paths = inPaths;
        self->modes = inModes;
        return ERROR_SUCCESS;
    }
};

std::filesystem::path writeBatchFile(const std::filesystem::path& path, const std::string& content) {
    std::ofstream f(path, std::ios::binary);
    f << content;
    return path;
}

bool createShortcutFile(const std::filesystem::path& lnkPath,
                        const std::filesystem::path& target,
                        const std::wstring& args,
                        const std::filesystem::path& workDir) {
    cmonitor::ScopedComInit com(COINIT_APARTMENTTHREADED);
    if (!com.ok()) {
        return false;
    }
    cmonitor::ComPtr<IShellLinkW> link;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                IID_IShellLinkW, reinterpret_cast<void**>(link.put())))) {
        return false;
    }
    link->SetPath(target.c_str());
    link->SetArguments(args.c_str());
    link->SetWorkingDirectory(workDir.c_str());

    cmonitor::ComPtr<IPersistFile> pf;
    if (FAILED(link->QueryInterface(IID_IPersistFile, reinterpret_cast<void**>(pf.put())))) {
        return false;
    }
    return SUCCEEDED(pf->Save(lnkPath.c_str(), TRUE));
}

bool waitUntil(std::function<bool()> pred, DWORD timeoutMs = 8000) {
    const DWORD start = GetTickCount();
    while ((GetTickCount() - start) < timeoutMs) {
        if (pred()) {
            return true;
        }
        Sleep(25);
    }
    return pred();
}

void killPid(DWORD pid) {
    if (pid == 0) {
        return;
    }
    cmonitor::UniqueHandle proc(OpenProcess(PROCESS_TERMINATE, FALSE, pid));
    if (proc) {
        TerminateProcess(proc.get(), 1);
    }
}

cmonitor::CoordinatorPaths makePaths(const std::filesystem::path& dir) {
    return cmonitor::CoordinatorPaths{
        dir / L"config.ini",
        dir / L"recovery.ini",
        dir / L"snapshot.bin"
    };
}

} // namespace

CM_TEST(test_raii_local_and_cotaskmem_wrappers) {
    wchar_t* localBuf = static_cast<wchar_t*>(LocalAlloc(LMEM_FIXED, 16 * sizeof(wchar_t)));
    CM_EXPECT_TRUE(localBuf != nullptr);
    {
        cmonitor::UniqueLocalPtr<wchar_t> guard(localBuf);
        CM_EXPECT_TRUE(guard.get() == localBuf);
    }

    wchar_t* comBuf = static_cast<wchar_t*>(CoTaskMemAlloc(16 * sizeof(wchar_t)));
    CM_EXPECT_TRUE(comBuf != nullptr);
    {
        cmonitor::UniqueCoTaskMemPtr<wchar_t> guard(comBuf);
        CM_EXPECT_TRUE(guard.get() == comBuf);
    }

    cmonitor::ScopedComInit com(COINIT_APARTMENTTHREADED);
    CM_EXPECT_TRUE(com.ok());
}

CM_TEST(test_shortcut_resolver_real_lnk) {
    const auto dir = makeUniqueTempDir(L"lnk");
    const auto target = dir / L"dummy.exe";
    writeBatchFile(target, "");
    const auto lnkPath = dir / L"test.lnk";

    CM_EXPECT_TRUE(createShortcutFile(lnkPath, target, L"--hello world", dir));

    cmonitor::ResolvedTarget resolved;
    std::wstring err;
    CM_EXPECT_TRUE(cmonitor::resolveShortcut(lnkPath, resolved, &err));
    CM_EXPECT_EQ(resolved.targetPath.filename().wstring(), std::wstring(L"dummy.exe"));
    CM_EXPECT_EQ(resolved.arguments, std::wstring(L"--hello world"));
    CM_EXPECT_FALSE(resolved.workingDirectory.empty());

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

CM_TEST(test_launcher_candidate_matching) {
    const std::filesystem::path targetDir = L"C:\\Games\\MyGame";
    const std::vector<std::wstring> rules = {L"actualgame.exe"};

    CM_EXPECT_TRUE(cmonitor::matchesLauncherCandidate(
        L"C:\\Games\\MyGame\\bin\\win64\\Game.exe", targetDir, rules));
    CM_EXPECT_TRUE(cmonitor::matchesLauncherCandidate(
        L"D:\\Other\\ActualGame.EXE", targetDir, rules));
    CM_EXPECT_FALSE(cmonitor::matchesLauncherCandidate(
        L"C:\\Games\\MyGame2\\Other.exe", targetDir, rules));
    CM_EXPECT_FALSE(cmonitor::matchesLauncherCandidate(
        L"C:\\Windows\\System32\\notepad.exe", targetDir, rules));
}

CM_TEST(test_process_manager_bat_child_tree_and_failed_launch) {
    const auto dir = makeUniqueTempDir(L"pm_bat");
    cmonitor::ProcessManager pm;

    // 1. Failed launch returns error cleanly.
    cmonitor::LaunchRequest badReq;
    badReq.targetPath = dir / L"does_not_exist.exe";
    badReq.launcherGraceSeconds = 0;
    const auto badRes = pm.launch(badReq);
    CM_EXPECT_FALSE(badRes.ok);
    CM_EXPECT_TRUE(badRes.win32Error != ERROR_SUCCESS);

    // 2. Real .bat spawning a child cmd/ping exits cleanly and fires callback.
    std::atomic<bool> exited{false};
    pm.setSessionExitedCallback([&](uint64_t) { exited.store(true); });

    const auto batPath = writeBatchFile(
        dir / L"child_test.bat",
        "@echo off\r\n"
        "ping -n 2 127.0.0.1 >nul\r\n"
        "exit /b 0\r\n");

    cmonitor::LaunchRequest batReq;
    batReq.targetPath = batPath;
    batReq.launcherGraceSeconds = 0;
    const auto batRes = pm.launch(batReq);
    CM_EXPECT_TRUE(batRes.ok);
    CM_EXPECT_TRUE(batRes.rootProcess.pid != 0);

    CM_EXPECT_TRUE(waitUntil([&]() { return exited.load(); }, 8000));
    CM_EXPECT_EQ(pm.activeSessionCount(), static_cast<size_t>(0));

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

CM_TEST(test_process_manager_forced_termination) {
    cmonitor::ProcessManager pm;
    std::atomic<bool> exited{false};
    pm.setSessionExitedCallback([&](uint64_t) { exited.store(true); });

    cmonitor::LaunchRequest req;
    req.targetPath = L"C:\\Windows\\System32\\ping.exe";
    req.arguments = L"-n 30 127.0.0.1";
    req.launcherGraceSeconds = 0;
    const auto res = pm.launch(req);
    CM_EXPECT_TRUE(res.ok);

    Sleep(150);
    killPid(res.rootProcess.pid);

    CM_EXPECT_TRUE(waitUntil([&]() { return exited.load(); }, 5000));
    CM_EXPECT_EQ(pm.activeSessionCount(), static_cast<size_t>(0));
}

CM_TEST(test_coordinator_launch_single_monitor_lock_and_restore) {
    const auto dir = makeUniqueTempDir(L"coord_lock");
    const auto paths = makePaths(dir);

    cmonitor::AppConfig cfg;
    cfg.residentMode = true;
    cfg.switchSettleDelayMs = 0;
    cfg.launcherGraceSeconds = 0;
    CM_EXPECT_TRUE(cmonitor::ConfigManager::save(paths.configPath, cfg));

    auto backend = FakeBackend::makeTwoMonitors();
    const std::wstring pipeName = L"\\\\.\\pipe\\" + makeUniqueName(L"CMTestLock_");
    const std::wstring mutexName = L"Local\\" + makeUniqueName(L"CMTestLockMtx_");

    cmonitor::Coordinator coord(backend, paths, pipeName, mutexName);
    CM_EXPECT_TRUE(coord.start());

    // Launch app A on Monitor 2 over real Named Pipe.
    cmonitor::PipeClient client(pipeName, mutexName);
    cmonitor::IpcMessage reqA;
    reqA.set("cmd", "launch");
    reqA.set("monitor", "2");
    reqA.setWide("target", L"C:\\Windows\\System32\\ping.exe");
    reqA.setWide("args", L"-n 30 127.0.0.1");
    cmonitor::IpcMessage respA;
    CM_EXPECT_TRUE(client.sendRequest(reqA, respA, 5000));
    CM_EXPECT_TRUE(respA.isOk());
    const DWORD pidA = static_cast<DWORD>(respA.getInt("pid"));

    CM_EXPECT_EQ(backend->primarySourceId(), static_cast<LONG>(1)); // Monitor 2 is now primary
    CM_EXPECT_TRUE((backend->lastFlags & SDC_SAVE_TO_DATABASE) == 0);
    CM_EXPECT_TRUE(coord.state() == cmonitor::CoordinatorState::Locked);
    CM_EXPECT_TRUE(std::filesystem::exists(paths.recoveryIniPath));

    // Launch app B on Monitor 1 -> MUST be rejected (LockedToOtherMonitor).
    cmonitor::IpcMessage reqB;
    reqB.set("cmd", "launch");
    reqB.set("monitor", "1");
    reqB.setWide("target", L"C:\\Windows\\System32\\ping.exe");
    reqB.setWide("args", L"-n 30 127.0.0.1");
    cmonitor::IpcMessage respB;
    CM_EXPECT_TRUE(client.sendRequest(reqB, respB, 5000));
    CM_EXPECT_FALSE(respB.isOk());
    CM_EXPECT_TRUE(respB.errorCode() == cmonitor::IpcErrorCode::LockedToOtherMonitor);

    // Launch app C on Monitor 2 -> ALLOWED, shares the lock.
    cmonitor::IpcMessage reqC;
    reqC.set("cmd", "launch");
    reqC.set("monitor", "2");
    reqC.setWide("target", L"C:\\Windows\\System32\\ping.exe");
    reqC.setWide("args", L"-n 30 127.0.0.1");
    cmonitor::IpcMessage respC;
    CM_EXPECT_TRUE(client.sendRequest(reqC, respC, 5000));
    CM_EXPECT_TRUE(respC.isOk());
    const DWORD pidC = static_cast<DWORD>(respC.getInt("pid"));
    CM_EXPECT_EQ(coord.activeSessionCount(), static_cast<size_t>(2));

    // Kill A -> Monitor 2 MUST STAY primary while C is still alive.
    killPid(pidA);
    CM_EXPECT_TRUE(waitUntil([&]() { return coord.activeSessionCount() == 1; }, 5000));
    CM_EXPECT_EQ(backend->primarySourceId(), static_cast<LONG>(1));

    // Kill C -> Monitor 1 MUST automatically restore and recovery files removed.
    killPid(pidC);
    CM_EXPECT_TRUE(waitUntil([&]() { return coord.state() == cmonitor::CoordinatorState::Idle; }, 5000));
    CM_EXPECT_EQ(backend->primarySourceId(), static_cast<LONG>(0));
    CM_EXPECT_FALSE(std::filesystem::exists(paths.recoveryIniPath));

    coord.stop();
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

CM_TEST(test_coordinator_rollback_on_failed_launch) {
    const auto dir = makeUniqueTempDir(L"coord_rollback");
    const auto paths = makePaths(dir);

    cmonitor::AppConfig cfg;
    cfg.residentMode = true;
    cfg.switchSettleDelayMs = 0;
    cfg.launcherGraceSeconds = 0;
    CM_EXPECT_TRUE(cmonitor::ConfigManager::save(paths.configPath, cfg));

    auto backend = FakeBackend::makeTwoMonitors();
    const std::wstring pipeName = L"\\\\.\\pipe\\" + makeUniqueName(L"CMTestRb_");
    const std::wstring mutexName = L"Local\\" + makeUniqueName(L"CMTestRbMtx_");

    cmonitor::Coordinator coord(backend, paths, pipeName, mutexName);
    CM_EXPECT_TRUE(coord.start());

    cmonitor::IpcMessage req;
    req.set("cmd", "launch");
    req.set("monitor", "2");
    req.setWide("target", (dir / L"missing.exe").wstring());
    const auto resp = coord.handleRequest(req);
    CM_EXPECT_FALSE(resp.isOk());
    CM_EXPECT_TRUE(resp.errorCode() == cmonitor::IpcErrorCode::LaunchError);
    CM_EXPECT_TRUE(coord.state() == cmonitor::CoordinatorState::Idle);
    CM_EXPECT_EQ(backend->primarySourceId(), static_cast<LONG>(0));
    CM_EXPECT_FALSE(std::filesystem::exists(paths.recoveryIniPath));

    coord.stop();
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

CM_TEST(test_coordinator_crash_recovery_dead_processes) {
    const auto dir = makeUniqueTempDir(L"coord_rec_dead");
    const auto paths = makePaths(dir);

    auto backend = FakeBackend::makeTwoMonitors();
    cmonitor::MonitorManager mgr(backend);

    // Simulate crash: Monitor 2 was made primary, recovery checkpoint saved with dead PID.
    cmonitor::DisplaySnapshot snap;
    CM_EXPECT_TRUE(mgr.setPrimaryMonitor(L"2", &snap).ok);
    CM_EXPECT_EQ(backend->primarySourceId(), static_cast<LONG>(1));

    cmonitor::RecoveryCheckpoint cp;
    cp.snapshot = snap;
    cp.daemonProcess = cmonitor::ProcessIdentity{999999, 12345};
    cp.trackedProcesses.push_back(cmonitor::ProcessIdentity{999998, 12345});
    CM_EXPECT_TRUE(cmonitor::RecoveryStore::save(cp, paths.recoveryIniPath, paths.snapshotBinPath));

    const std::wstring pipeName = L"\\\\.\\pipe\\" + makeUniqueName(L"CMTestRD_");
    const std::wstring mutexName = L"Local\\" + makeUniqueName(L"CMTestRDMtx_");
    cmonitor::Coordinator coord(backend, paths, pipeName, mutexName);
    CM_EXPECT_TRUE(coord.start());

    CM_EXPECT_TRUE(coord.state() == cmonitor::CoordinatorState::Idle);
    CM_EXPECT_EQ(backend->primarySourceId(), static_cast<LONG>(0));
    CM_EXPECT_FALSE(std::filesystem::exists(paths.recoveryIniPath));

    coord.stop();
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

CM_TEST(test_coordinator_crash_recovery_adopt_live_orphan) {
    const auto dir = makeUniqueTempDir(L"coord_rec_adopt");
    const auto paths = makePaths(dir);

    // Spawn an independent "orphan game" process.
    std::wstring cmdLine = L"\"C:\\Windows\\System32\\ping.exe\" -n 30 127.0.0.1";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    CM_EXPECT_TRUE(CreateProcessW(
        L"C:\\Windows\\System32\\ping.exe", cmdLine.data(),
        nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi));
    cmonitor::UniqueHandle orphanProc(pi.hProcess);
    cmonitor::UniqueHandle orphanThread(pi.hThread);

    uint64_t orphanCtime = 0;
    CM_EXPECT_TRUE(cmonitor::getProcessCreationTime(pi.dwProcessId, orphanCtime));

    auto backend = FakeBackend::makeTwoMonitors();
    cmonitor::MonitorManager mgr(backend);
    cmonitor::DisplaySnapshot snap;
    CM_EXPECT_TRUE(mgr.setPrimaryMonitor(L"2", &snap).ok);

    cmonitor::RecoveryCheckpoint cp;
    cp.snapshot = snap;
    cp.daemonProcess = cmonitor::ProcessIdentity{999999, 1};
    cp.trackedProcesses.push_back(cmonitor::ProcessIdentity{pi.dwProcessId, orphanCtime});
    CM_EXPECT_TRUE(cmonitor::RecoveryStore::save(cp, paths.recoveryIniPath, paths.snapshotBinPath));

    const std::wstring pipeName = L"\\\\.\\pipe\\" + makeUniqueName(L"CMTestRA_");
    const std::wstring mutexName = L"Local\\" + makeUniqueName(L"CMTestRAMtx_");
    cmonitor::Coordinator coord(backend, paths, pipeName, mutexName);
    CM_EXPECT_TRUE(coord.start());

    // Must adopt the live orphan and STAY locked on Monitor 2!
    CM_EXPECT_TRUE(coord.state() == cmonitor::CoordinatorState::Locked);
    CM_EXPECT_EQ(backend->primarySourceId(), static_cast<LONG>(1));

    // When orphan exits, Monitor 1 must restore automatically.
    killPid(pi.dwProcessId);
    CM_EXPECT_TRUE(waitUntil([&]() { return coord.state() == cmonitor::CoordinatorState::Idle; }, 5000));
    CM_EXPECT_EQ(backend->primarySourceId(), static_cast<LONG>(0));
    CM_EXPECT_FALSE(std::filesystem::exists(paths.recoveryIniPath));

    coord.stop();
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

CM_TEST(test_coordinator_on_demand_auto_exit) {
    const auto dir = makeUniqueTempDir(L"coord_ondemand");
    const auto paths = makePaths(dir);

    cmonitor::AppConfig cfg;
    cfg.residentMode = false;
    cfg.switchSettleDelayMs = 0;
    cfg.launcherGraceSeconds = 0;
    CM_EXPECT_TRUE(cmonitor::ConfigManager::save(paths.configPath, cfg));

    auto backend = FakeBackend::makeTwoMonitors();
    const std::wstring pipeName = L"\\\\.\\pipe\\" + makeUniqueName(L"CMTestOD_");
    const std::wstring mutexName = L"Local\\" + makeUniqueName(L"CMTestODMtx_");

    cmonitor::Coordinator coord(backend, paths, pipeName, mutexName);
    CM_EXPECT_TRUE(coord.start());

    std::atomic<bool> waiterFinished{false};
    std::thread waiter([&]() {
        coord.waitUntilStopped();
        waiterFinished.store(true);
    });

    cmonitor::IpcMessage req;
    req.set("cmd", "launch");
    req.set("monitor", "2");
    req.setWide("target", L"C:\\Windows\\System32\\ping.exe");
    req.setWide("args", L"-n 30 127.0.0.1");
    const auto resp = coord.handleRequest(req);
    CM_EXPECT_TRUE(resp.isOk());

    Sleep(100);
    killPid(static_cast<DWORD>(resp.getInt("pid")));

    CM_EXPECT_TRUE(waitUntil([&]() { return waiterFinished.load(); }, 6000));
    if (waiter.joinable()) {
        waiter.join();
    }
    CM_EXPECT_EQ(backend->primarySourceId(), static_cast<LONG>(0));
    CM_EXPECT_FALSE(coord.isRunning());

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

CM_TEST(test_pipe_rapid_back_to_back_requests) {
    const std::wstring pipeName = L"\\\\.\\pipe\\" + makeUniqueName(L"CMTestRapid_");
    const std::wstring mutexName = L"Local\\" + makeUniqueName(L"CMTestRapidMtx_");

    cmonitor::PipeServer server(pipeName, [](const cmonitor::IpcMessage& req) {
        if (req.get("cmd") == "ping") {
            return cmonitor::IpcMessage::makeOk(L"pong");
        }
        return cmonitor::IpcMessage::makeOk(L"echo");
    });
    CM_EXPECT_TRUE(server.start());

    cmonitor::PipeClient client(pipeName, mutexName);
    for (int i = 0; i < 50; ++i) {
        CM_EXPECT_TRUE(client.isServerRunning(500));
        cmonitor::IpcMessage req;
        req.set("cmd", "echo");
        cmonitor::IpcMessage resp;
        CM_EXPECT_TRUE(client.sendRequest(req, resp, 500));
        CM_EXPECT_TRUE(resp.isOk());
    }

    server.stop();
}
