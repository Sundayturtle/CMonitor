#include "ipc/Coordinator.hpp"

#include "common/I18n.hpp"
#include "common/Logger.hpp"
#include "common/Paths.hpp"
#include "common/StringUtils.hpp"
#include "ipc/RecoveryStore.hpp"

#include <algorithm>
#include <vector>

namespace cmonitor {
namespace {

bool resolveMonitorDevicePath(const MonitorManager& mgr,
                              const std::wstring& selector,
                              std::wstring& outDevicePath,
                              std::wstring& outError) {
    std::vector<MonitorInfo> monitors;
    const auto res = mgr.enumerateMonitors(monitors);
    if (!res.ok) {
        outError = res.message;
        return false;
    }

    const std::wstring trimmedSel = trim(selector);
    if (trimmedSel.empty()) {
        outError = L"Monitor selector is empty.";
        return false;
    }

    bool allDigits = true;
    for (wchar_t ch : trimmedSel) {
        if (ch < L'0' || ch > L'9') {
            allDigits = false;
            break;
        }
    }

    if (allDigits) {
        try {
            const int idx = std::stoi(trimmedSel);
            for (const auto& m : monitors) {
                if (m.index == idx) {
                    outDevicePath = m.devicePath;
                    return true;
                }
            }
        } catch (...) {
            // Fall through to not found error.
        }
    } else {
        const std::wstring lowerSel = toLower(trimmedSel);
        for (const auto& m : monitors) {
            if (toLower(m.devicePath) == lowerSel) {
                outDevicePath = m.devicePath;
                return true;
            }
        }
    }

    outError = L"Monitor not found: " + trimmedSel;
    return false;
}

ProcessIdentity currentProcessIdentity() noexcept {
    ProcessIdentity id;
    id.pid = GetCurrentProcessId();
    getProcessCreationTime(id.pid, id.creationTime);
    return id;
}

} // namespace

CoordinatorPaths CoordinatorPaths::defaults() {
    return CoordinatorPaths{
        getDefaultConfigPath(),
        getDefaultRecoveryIniPath(),
        getDefaultSnapshotBinPath()
    };
}

Coordinator::Coordinator(std::shared_ptr<IDisplayBackend> backend,
                         CoordinatorPaths paths,
                         std::wstring pipeName,
                         std::wstring lifecycleMutexName)
    : paths_(std::move(paths)),
      pipeName_(std::move(pipeName)),
      lifecycleMutexName_(std::move(lifecycleMutexName)),
      monitorManager_(std::move(backend)),
      pipeServer_(pipeName_, [this](const IpcMessage& req) { return handleRequest(req); }) {
    if (paths_.configPath.empty()) {
        paths_ = CoordinatorPaths::defaults();
    }
    processManager_.setSessionExitedCallback(
        [this](uint64_t sid) { onSessionExited(sid); });
    processManager_.setSessionProcessesUpdatedCallback(
        [this](uint64_t sid, const std::vector<ProcessIdentity>& added) {
            onSessionProcessesUpdated(sid, added);
        });
}

Coordinator::~Coordinator() {
    stop();
}

void Coordinator::setMenuRefreshCallback(MenuRefreshCallback cb) {
    std::lock_guard<std::mutex> lock(mutex_);
    menuRefreshCallback_ = std::move(cb);
}

void Coordinator::setStopCallback(StopCallback cb) {
    std::lock_guard<std::mutex> lock(mutex_);
    stopCallback_ = std::move(cb);
}

void Coordinator::setStateChangedCallback(StateChangedCallback cb) {
    std::lock_guard<std::mutex> lock(mutex_);
    stateChangedCallback_ = std::move(cb);
}

void Coordinator::setConfigReloadedCallback(ConfigReloadedCallback cb) {
    std::lock_guard<std::mutex> lock(mutex_);
    configReloadedCallback_ = std::move(cb);
}

bool Coordinator::start() {
    if (running_.load()) {
        return true;
    }

    stopRequested_.store(false);
    stopEvent_.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!stopEvent_) {
        Logger::instance().logWin32Error(L"Coordinator", L"CreateEventW", GetLastError());
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);
        config_ = ConfigManager::loadOrCreate(paths_.configPath);
        setActiveLanguage(resolveLanguage(config_.language));
        Logger::instance().setEnabled(config_.enableLog);
    }

    recoverOnStartup();

    if (!pipeServer_.start()) {
        stopEvent_.reset();
        return false;
    }

    running_.store(true);
    Logger::instance().log(LogLevel::Info, L"Coordinator",
        L"Coordinator started (residentMode=" +
        std::wstring(config_.residentMode ? L"true" : L"false") + L").");
    return true;
}

void Coordinator::waitUntilStopped() {
    if (!stopEvent_) {
        return;
    }
    WaitForSingleObject(stopEvent_.get(), INFINITE);
    stop();
}

void Coordinator::stop() {
    if (!running_.exchange(false)) {
        return;
    }

    pipeServer_.stop();

    // Cancel waits without killing user apps.
    processManager_.cancelAllSessions();

    bool wasLocked = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (state_ == CoordinatorState::Locked) {
            wasLocked = true;
            Logger::instance().log(LogLevel::Warning, L"Coordinator",
                L"Shutting down while locked; restoring original display configuration.");
            restoreAndUnlockLocked();
        }
    }

    if (wasLocked) {
        triggerMenuRefresh(L"");
        triggerStateChanged();
    }

    if (stopEvent_) {
        SetEvent(stopEvent_.get());
    }
    Logger::instance().log(LogLevel::Info, L"Coordinator", L"Coordinator stopped.");
}

CoordinatorState Coordinator::state() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return state_;
}

std::wstring Coordinator::activeMonitorDevicePath() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return activeMonitorDevicePath_;
}

size_t Coordinator::activeSessionCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return activeSessions_.size();
}

AppConfig Coordinator::currentConfig() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return config_;
}

void Coordinator::recoverOnStartup() {
    RecoveryCheckpoint checkpoint;
    if (!RecoveryStore::load(paths_.recoveryIniPath, paths_.snapshotBinPath, checkpoint)) {
        return;
    }

    Logger::instance().log(LogLevel::Warning, L"Coordinator",
        L"Found recovery checkpoint on startup; inspecting recorded processes.");

    std::vector<ProcessIdentity> alive;
    for (const auto& proc : checkpoint.trackedProcesses) {
        if (isProcessAlive(proc)) {
            alive.push_back(proc);
        }
    }

    if (!alive.empty()) {
        const uint64_t adoptedSession = processManager_.adoptProcesses(alive);
        if (adoptedSession != 0) {
            std::wstring lockedPath;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                state_ = CoordinatorState::Locked;
                savedSnapshot_ = checkpoint.snapshot;
                activeMonitorDevicePath_ = checkpoint.snapshot.activeMonitorDevicePath.empty()
                    ? checkpoint.snapshot.originalPrimaryDevicePath
                    : checkpoint.snapshot.activeMonitorDevicePath;
                activeSessions_.insert(adoptedSession);
                persistCheckpointLocked();
                lockedPath = activeMonitorDevicePath_;
            }
            Logger::instance().log(LogLevel::Info, L"Coordinator",
                L"Adopted " + std::to_wstring(alive.size()) +
                L" orphaned process(es); staying locked on " + lockedPath);
            triggerMenuRefresh(lockedPath);
            triggerStateChanged();
            return;
        }
    }

    // No live tracked processes left — restore display configuration immediately.
    const auto restoreRes = monitorManager_.restoreSnapshot(checkpoint.snapshot);
    if (restoreRes.ok) {
        RecoveryStore::remove(paths_.recoveryIniPath, paths_.snapshotBinPath);
        Logger::instance().log(LogLevel::Info, L"Coordinator",
            L"Startup recovery restored display config: " + restoreRes.message);
        triggerMenuRefresh(L"");
    } else {
        Logger::instance().log(LogLevel::Error, L"Coordinator",
            L"Startup recovery failed to restore display config: " + restoreRes.message);
    }
}

void Coordinator::persistCheckpointLocked() {
    RecoveryCheckpoint cp;
    cp.snapshot = savedSnapshot_;
    cp.snapshot.activeMonitorDevicePath = activeMonitorDevicePath_;
    cp.daemonProcess = currentProcessIdentity();
    cp.trackedProcesses = processManager_.getAllTrackedProcesses();
    RecoveryStore::save(cp, paths_.recoveryIniPath, paths_.snapshotBinPath);
}

void Coordinator::restoreAndUnlockLocked(MonitorOpResult* outResult) {
    const auto res = monitorManager_.restoreSnapshot(savedSnapshot_);
    if (outResult) {
        *outResult = res;
    }
    if (res.ok) {
        RecoveryStore::remove(paths_.recoveryIniPath, paths_.snapshotBinPath);
    } else {
        Logger::instance().log(LogLevel::Error, L"Coordinator",
            L"Failed to restore display snapshot: " + res.message);
    }
    activeSessions_.clear();
    activeMonitorDevicePath_.clear();
    savedSnapshot_ = DisplaySnapshot{};
    state_ = CoordinatorState::Idle;
}

void Coordinator::triggerMenuRefresh(const std::wstring& lockedDevicePath) {
    MenuRefreshCallback cb;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        cb = menuRefreshCallback_;
    }
    if (cb) {
        cb(lockedDevicePath);
    }
}

void Coordinator::triggerStateChanged() {
    StateChangedCallback cb;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        cb = stateChangedCallback_;
    }
    if (cb) {
        cb();
    }
}

void Coordinator::triggerConfigReloaded(const AppConfig& cfg) {
    ConfigReloadedCallback cb;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        cb = configReloadedCallback_;
    }
    if (cb) {
        cb(cfg);
    }
}

void Coordinator::requestStopAsync() {
    stopRequested_.store(true);
    if (stopEvent_) {
        SetEvent(stopEvent_.get());
    }
    StopCallback cb;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        cb = stopCallback_;
    }
    if (cb) {
        cb();
    }
}

void Coordinator::onSessionExited(uint64_t sessionId) {
    bool becameIdle = false;
    bool shouldAutoExit = false;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = activeSessions_.find(sessionId);
        if (it == activeSessions_.end()) {
            return;
        }
        activeSessions_.erase(it);

        if (activeSessions_.empty() && state_ == CoordinatorState::Locked) {
            restoreAndUnlockLocked();
            becameIdle = true;
            shouldAutoExit = !config_.residentMode;
        } else if (state_ == CoordinatorState::Locked) {
            persistCheckpointLocked();
        }
    }

    if (becameIdle) {
        triggerMenuRefresh(L"");
    }
    triggerStateChanged();

    if (shouldAutoExit) {
        // Guard against a concurrent PipeClient::ensureDaemonAndSend spawning/connecting.
        UniqueHandle mutex(CreateMutexW(nullptr, FALSE, lifecycleMutexName_.c_str()));
        if (mutex) {
            const DWORD w = WaitForSingleObject(mutex.get(), 2000);
            if (w == WAIT_OBJECT_0 || w == WAIT_ABANDONED) {
                bool stillIdle = false;
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    stillIdle = (state_ == CoordinatorState::Idle && activeSessions_.empty() &&
                                 !config_.residentMode);
                }
                if (stillIdle) {
                    Logger::instance().log(LogLevel::Info, L"Coordinator",
                        L"On-demand mode: all sessions finished, requesting exit.");
                    requestStopAsync();
                }
                ReleaseMutex(mutex.get());
            }
        } else {
            requestStopAsync();
        }
    }
}

void Coordinator::onSessionProcessesUpdated(uint64_t /*sessionId*/,
                                            const std::vector<ProcessIdentity>& /*addedProcesses*/) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (state_ == CoordinatorState::Locked) {
        persistCheckpointLocked();
    }
}

IpcMessage Coordinator::handleRequest(const IpcMessage& request) {
    const std::string cmd = request.get("cmd");
    if (cmd == "ping") {
        return IpcMessage::makeOk(L"pong");
    }
    if (cmd == "status") {
        return handleStatus();
    }
    if (cmd == "launch") {
        return handleLaunch(request);
    }
    if (cmd == "set-primary") {
        return handleSetPrimary(request);
    }
    if (cmd == "restore") {
        return handleRestore();
    }
    if (cmd == "reload-config") {
        return handleReloadConfig();
    }
    if (cmd == "shutdown") {
        return handleShutdown();
    }
    return IpcMessage::makeError(
        IpcErrorCode::InvalidRequest,
        L"Unknown IPC command.");
}

IpcMessage Coordinator::handleStatus() const {
    auto msg = IpcMessage::makeOk();
    std::lock_guard<std::mutex> lock(mutex_);
    msg.set("state", state_ == CoordinatorState::Locked ? "locked" : "idle");
    msg.setWide("activeMonitor", activeMonitorDevicePath_);
    msg.set("sessionCount", std::to_string(activeSessions_.size()));
    msg.set("residentMode", config_.residentMode ? "1" : "0");
    msg.set("daemonPid", std::to_string(GetCurrentProcessId()));

    const auto procs = processManager_.getAllTrackedProcesses();
    std::wstring pidList;
    for (size_t i = 0; i < procs.size(); ++i) {
        if (i > 0) {
            pidList += L",";
        }
        pidList += std::to_wstring(procs[i].pid);
    }
    msg.setWide("pids", pidList);
    return msg;
}

IpcMessage Coordinator::handleLaunch(const IpcMessage& request) {
    const std::wstring monitorSel = request.getWide("monitor");
    const std::wstring targetPathStr = request.getWide("target");
    const std::wstring args = request.getWide("args");
    const std::wstring workDirStr = request.getWide("workdir");

    if (monitorSel.empty() || targetPathStr.empty()) {
        return IpcMessage::makeError(
            IpcErrorCode::InvalidRequest,
            L"Both 'monitor' and 'target' parameters are required.");
    }

    std::wstring targetDevicePath;
    std::wstring resolveErr;
    if (!resolveMonitorDevicePath(monitorManager_, monitorSel, targetDevicePath, resolveErr)) {
        return IpcMessage::makeError(IpcErrorCode::MonitorError, resolveErr);
    }

    bool switchedDisplay = false;
    AppConfig cfgCopy;
    DisplaySnapshot snapshotBeforeSwitch;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        cfgCopy = config_;

        if (state_ == CoordinatorState::Locked) {
            if (toLower(activeMonitorDevicePath_) != toLower(targetDevicePath)) {
                const UiStrings& s = uiStrings();
                return IpcMessage::makeError(
                    IpcErrorCode::LockedToOtherMonitor,
                    std::wstring(s.lockedOtherPrefix) + activeMonitorDevicePath_ + s.lockedOtherSuffix);
            }
        } else {
            const auto swRes = monitorManager_.setPrimaryMonitor(targetDevicePath, &snapshotBeforeSwitch);
            if (!swRes.ok) {
                return IpcMessage::makeError(IpcErrorCode::MonitorError, swRes.message);
            }
            snapshotBeforeSwitch.activeMonitorDevicePath = targetDevicePath;
            savedSnapshot_ = snapshotBeforeSwitch;
            activeMonitorDevicePath_ = targetDevicePath;
            state_ = CoordinatorState::Locked;
            switchedDisplay = true;
        }
    }

    if (switchedDisplay && cfgCopy.switchSettleDelayMs > 0) {
        Sleep(static_cast<DWORD>(cfgCopy.switchSettleDelayMs));
    }

    LaunchRequest launchReq;
    launchReq.targetPath = targetPathStr;
    launchReq.arguments = args;
    launchReq.workingDirectory = workDirStr;
    launchReq.launcherGraceSeconds = cfgCopy.launcherGraceSeconds;
    launchReq.launcherWaitSeconds = cfgCopy.launcherWaitSeconds;
    launchReq.launcherRules = cfgCopy.launcherRules;

    const auto launchRes = processManager_.launch(launchReq);
    if (!launchRes.ok) {
        bool rolledBack = false;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (switchedDisplay && activeSessions_.empty() && state_ == CoordinatorState::Locked) {
                restoreAndUnlockLocked();
                rolledBack = true;
            }
        }
        if (rolledBack) {
            triggerMenuRefresh(L"");
        }
        return IpcMessage::makeError(IpcErrorCode::LaunchError, launchRes.message);
    }

    std::wstring lockedPath;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        // Guard against race where --restore happened while launch was starting.
        if (state_ == CoordinatorState::Locked) {
            activeSessions_.insert(launchRes.sessionId);
            persistCheckpointLocked();
            lockedPath = activeMonitorDevicePath_;
        }
    }

    if (switchedDisplay && !lockedPath.empty()) {
        triggerMenuRefresh(lockedPath);
    }
    triggerStateChanged();

    auto okMsg = IpcMessage::makeOk(launchRes.message);
    okMsg.set("sessionId", std::to_string(launchRes.sessionId));
    okMsg.set("pid", std::to_string(launchRes.rootProcess.pid));
    okMsg.setWide("monitor", targetDevicePath);
    okMsg.set("elevated", launchRes.elevated ? "1" : "0");
    return okMsg;
}

IpcMessage Coordinator::handleSetPrimary(const IpcMessage& request) {
    const std::wstring monitorSel = request.getWide("monitor");
    if (monitorSel.empty()) {
        return IpcMessage::makeError(IpcErrorCode::InvalidRequest, L"Missing 'monitor' parameter.");
    }

    std::wstring targetDevicePath;
    std::wstring resolveErr;
    if (!resolveMonitorDevicePath(monitorManager_, monitorSel, targetDevicePath, resolveErr)) {
        return IpcMessage::makeError(IpcErrorCode::MonitorError, resolveErr);
    }

    std::lock_guard<std::mutex> lock(mutex_);
    if (state_ == CoordinatorState::Locked &&
        toLower(activeMonitorDevicePath_) != toLower(targetDevicePath)) {
        return IpcMessage::makeError(
            IpcErrorCode::LockedToOtherMonitor,
            L"Cannot switch primary while locked to another monitor.");
    }

    DisplaySnapshot snapshot;
    const auto res = monitorManager_.setPrimaryMonitor(
        targetDevicePath, state_ == CoordinatorState::Idle ? &snapshot : nullptr);
    if (!res.ok) {
        return IpcMessage::makeError(IpcErrorCode::MonitorError, res.message);
    }
    return IpcMessage::makeOk(res.message);
}

IpcMessage Coordinator::handleRestore() {
    processManager_.cancelAllSessions();

    MonitorOpResult restoreRes;
    bool hadLock = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (state_ == CoordinatorState::Locked) {
            hadLock = true;
            restoreAndUnlockLocked(&restoreRes);
        }
    }

    if (hadLock) {
        triggerMenuRefresh(L"");
        triggerStateChanged();
        if (!restoreRes.ok) {
            return IpcMessage::makeError(IpcErrorCode::MonitorError, restoreRes.message);
        }
        return IpcMessage::makeOk(restoreRes.message);
    }

    // Check disk checkpoint if coordinator was Idle.
    RecoveryCheckpoint cp;
    if (RecoveryStore::load(paths_.recoveryIniPath, paths_.snapshotBinPath, cp)) {
        const auto res = monitorManager_.restoreSnapshot(cp.snapshot);
        if (!res.ok) {
            return IpcMessage::makeError(IpcErrorCode::MonitorError, res.message);
        }
        RecoveryStore::remove(paths_.recoveryIniPath, paths_.snapshotBinPath);
        triggerMenuRefresh(L"");
        return IpcMessage::makeOk(res.message);
    }

    return IpcMessage::makeOk(L"Already idle; nothing to restore.");
}

IpcMessage Coordinator::handleReloadConfig() {
    bool shouldExit = false;
    AppConfig updated;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        config_ = ConfigManager::load(paths_.configPath);
        updated = config_;
        setActiveLanguage(resolveLanguage(config_.language));
        Logger::instance().setEnabled(config_.enableLog);
        shouldExit = (!config_.residentMode && state_ == CoordinatorState::Idle &&
                      activeSessions_.empty());
    }
    Logger::instance().log(LogLevel::Info, L"Coordinator", L"Configuration reloaded.");
    triggerConfigReloaded(updated);
    if (shouldExit) {
        requestStopAsync();
    }
    return IpcMessage::makeOk(L"Configuration reloaded.");
}

IpcMessage Coordinator::handleShutdown() {
    Logger::instance().log(LogLevel::Info, L"Coordinator", L"Shutdown requested via IPC.");
    requestStopAsync();
    return IpcMessage::makeOk(L"Shutting down.");
}

} // namespace cmonitor
