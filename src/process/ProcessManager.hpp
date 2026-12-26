#pragma once

#include "common/WinHandle.hpp"
#include "process/ProcessTypes.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

namespace cmonitor {

class ProcessManager {
public:
    using SessionExitedCallback = std::function<void(uint64_t sessionId)>;
    using SessionProcessesUpdatedCallback =
        std::function<void(uint64_t sessionId, const std::vector<ProcessIdentity>& addedProcesses)>;

    ProcessManager();
    ~ProcessManager();

    ProcessManager(const ProcessManager&) = delete;
    ProcessManager& operator=(const ProcessManager&) = delete;

    void setSessionExitedCallback(SessionExitedCallback cb);
    void setSessionProcessesUpdatedCallback(SessionProcessesUpdatedCallback cb);

    LaunchResult launch(const LaunchRequest& request);
    uint64_t adoptProcesses(const std::vector<ProcessIdentity>& processes);

    void cancelAllSessions();

    std::vector<ProcessIdentity> getSessionProcesses(uint64_t sessionId) const;
    std::vector<ProcessIdentity> getAllTrackedProcesses() const;
    size_t activeSessionCount() const;

private:
    struct Session {
        uint64_t id = 0;
        UniqueHandle job;
        UniqueHandle stopEvent;
        std::filesystem::path targetDir;
        std::vector<std::wstring> ruleTargets;
        uint64_t launchFileTime = 0;
        int launcherGraceSeconds = 0;
        int launcherWaitSeconds = 2;
        bool graceCheckDone = false;
        std::vector<ProcessIdentity> processes;
        std::vector<std::thread> waitThreads;
    };

    void iocpLoop();
    void handleSessionCompletion(uint64_t sessionId);
    void startHandleWaitThread(const std::shared_ptr<Session>& session,
                               std::vector<UniqueHandle> handles);
    void startGraceCheckThread(const std::shared_ptr<Session>& session);
    void finalizeSessionAndNotify(uint64_t sessionId);
    static void joinThreadsOutsideLock(std::vector<std::thread>& threads);

    UniqueHandle iocp_;
    std::thread iocpThread_;
    std::atomic<bool> shuttingDown_{false};
    std::atomic<uint64_t> nextSessionId_{1};

    mutable std::mutex mutex_;
    SessionExitedCallback onSessionExited_;
    SessionProcessesUpdatedCallback onProcessesUpdated_;
    std::unordered_map<uint64_t, std::shared_ptr<Session>> sessions_;
    std::vector<std::thread> retiredThreads_;
};

} // namespace cmonitor
