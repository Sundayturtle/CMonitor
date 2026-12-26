#pragma once

#include "common/WinHandle.hpp"
#include "config/ConfigManager.hpp"
#include "ipc/IpcProtocol.hpp"
#include "ipc/PipeServer.hpp"
#include "monitor/DisplayBackend.hpp"
#include "monitor/MonitorManager.hpp"
#include "process/ProcessManager.hpp"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <set>
#include <string>

namespace cmonitor {

enum class CoordinatorState {
    Idle,
    Locked
};

struct CoordinatorPaths {
    std::filesystem::path configPath;
    std::filesystem::path recoveryIniPath;
    std::filesystem::path snapshotBinPath;

    static CoordinatorPaths defaults();
};

class Coordinator {
public:
    using MenuRefreshCallback = std::function<void(const std::wstring& lockedMonitorDevicePath)>;
    using StopCallback = std::function<void()>;
    using StateChangedCallback = std::function<void()>;
    using ConfigReloadedCallback = std::function<void(const AppConfig& config)>;

    explicit Coordinator(std::shared_ptr<IDisplayBackend> backend = nullptr,
                         CoordinatorPaths paths = CoordinatorPaths::defaults(),
                         std::wstring pipeName = getDefaultPipeName(),
                         std::wstring lifecycleMutexName = getDefaultLifecycleMutexName());
    ~Coordinator();

    Coordinator(const Coordinator&) = delete;
    Coordinator& operator=(const Coordinator&) = delete;

    void setMenuRefreshCallback(MenuRefreshCallback cb);
    void setStopCallback(StopCallback cb);
    void setStateChangedCallback(StateChangedCallback cb);
    void setConfigReloadedCallback(ConfigReloadedCallback cb);

    bool start();
    void waitUntilStopped();
    void stop();

    CoordinatorState state() const;
    std::wstring activeMonitorDevicePath() const;
    size_t activeSessionCount() const;
    AppConfig currentConfig() const;
    bool isRunning() const noexcept { return running_.load(); }

    // Direct invocation helper (also used by PipeServer handler and unit tests).
    IpcMessage handleRequest(const IpcMessage& request);

private:
    void recoverOnStartup();
    void onSessionExited(uint64_t sessionId);
    void onSessionProcessesUpdated(uint64_t sessionId,
                                   const std::vector<ProcessIdentity>& addedProcesses);

    IpcMessage handleStatus() const;
    IpcMessage handleLaunch(const IpcMessage& request);
    IpcMessage handleSetPrimary(const IpcMessage& request);
    IpcMessage handleRestore();
    IpcMessage handleReloadConfig();
    IpcMessage handleShutdown();

    void persistCheckpointLocked();
    void restoreAndUnlockLocked(MonitorOpResult* outResult = nullptr);
    void triggerMenuRefresh(const std::wstring& lockedDevicePath);
    void triggerStateChanged();
    void triggerConfigReloaded(const AppConfig& cfg);
    void requestStopAsync();

    CoordinatorPaths paths_;
    std::wstring pipeName_;
    std::wstring lifecycleMutexName_;

    MonitorManager monitorManager_;
    ProcessManager processManager_;
    PipeServer pipeServer_;

    UniqueHandle stopEvent_;
    std::atomic<bool> running_{false};
    std::atomic<bool> stopRequested_{false};

    mutable std::mutex mutex_;
    AppConfig config_;
    CoordinatorState state_ = CoordinatorState::Idle;
    std::wstring activeMonitorDevicePath_;
    DisplaySnapshot savedSnapshot_;
    std::set<uint64_t> activeSessions_;
    MenuRefreshCallback menuRefreshCallback_;
    StopCallback stopCallback_;
    StateChangedCallback stateChangedCallback_;
    ConfigReloadedCallback configReloadedCallback_;
};

} // namespace cmonitor
