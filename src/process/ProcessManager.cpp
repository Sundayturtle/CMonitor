#include "process/ProcessManager.hpp"

#include "common/Logger.hpp"
#include "common/StringUtils.hpp"
#include "process/ShortcutResolver.hpp"

#include <shellapi.h>
#include <tlhelp32.h>

#include <algorithm>
#include <set>

namespace cmonitor {
namespace {

constexpr ULONG_PTR kIocpShutdownKey = 0;
constexpr uint64_t kFileTimeOneSecond = 10000000ULL;

uint64_t fileTimeToUint64(const FILETIME& ft) noexcept {
    return (static_cast<uint64_t>(ft.dwHighDateTime) << 32) |
           static_cast<uint64_t>(ft.dwLowDateTime);
}

std::wstring normalizeDirPrefix(const std::filesystem::path& dir) {
    if (dir.empty()) {
        return {};
    }
    std::wstring s = toLower(dir.lexically_normal().wstring());
    std::replace(s.begin(), s.end(), L'/', L'\\');
    while (!s.empty() && s.back() == L'\\') {
        s.pop_back();
    }
    if (!s.empty()) {
        s.push_back(L'\\');
    }
    return s;
}

std::wstring getEnvVar(const wchar_t* name) {
    const DWORD needed = GetEnvironmentVariableW(name, nullptr, 0);
    if (needed == 0) {
        return {};
    }
    std::wstring value(needed, L'\0');
    const DWORD copied = GetEnvironmentVariableW(name, value.data(), needed);
    if (copied == 0) {
        return {};
    }
    value.resize(copied);
    return value;
}

std::wstring quoteArgIfNeeded(const std::wstring& s) {
    return L"\"" + s + L"\"";
}

std::vector<std::wstring> lookupRuleTargets(
    const std::filesystem::path& exePath,
    const std::unordered_map<std::wstring, std::vector<std::wstring>>& rules) {
    const std::wstring key = toLower(exePath.filename().wstring());
    auto it = rules.find(key);
    if (it == rules.end()) {
        return {};
    }
    return it->second;
}

std::vector<ProcessIdentity> findNewLauncherChildren(
    const std::filesystem::path& targetDir,
    const std::vector<std::wstring>& ruleTargets,
    uint64_t launchFileTime,
    const std::set<DWORD>& excludePids) {
    std::vector<ProcessIdentity> found;
    UniqueHandle snapshot(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    if (!snapshot) {
        Logger::instance().logWin32Error(L"ProcessManager", L"CreateToolhelp32Snapshot", GetLastError());
        return found;
    }

    const DWORD selfPid = GetCurrentProcessId();
    // Allow 100 ms clock granularity tolerance.
    const uint64_t minTime = launchFileTime > 1000000ULL ? (launchFileTime - 1000000ULL) : 0;

    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (!Process32FirstW(snapshot.get(), &pe)) {
        return found;
    }

    do {
        if (pe.th32ProcessID == 0 || pe.th32ProcessID == selfPid) {
            continue;
        }
        if (excludePids.count(pe.th32ProcessID) > 0) {
            continue;
        }

        uint64_t ctime = 0;
        if (!getProcessCreationTime(pe.th32ProcessID, ctime) || ctime < minTime) {
            continue;
        }

        const auto imagePath = getProcessImagePath(pe.th32ProcessID);
        if (!imagePath) {
            continue;
        }

        if (matchesLauncherCandidate(*imagePath, targetDir, ruleTargets)) {
            found.push_back(ProcessIdentity{pe.th32ProcessID, ctime});
        }
    } while (Process32NextW(snapshot.get(), &pe));

    return found;
}

bool waitForHandlesInterruptible(const std::vector<UniqueHandle>& handles,
                                 HANDLE stopEvent) {
    std::vector<HANDLE> waitList;
    waitList.reserve(handles.size() + 1);
    waitList.push_back(stopEvent);
    for (const auto& h : handles) {
        if (h.valid()) {
            waitList.push_back(h.get());
        }
    }

    while (waitList.size() > 1) {
        // Cap chunk size to MAXIMUM_WAIT_OBJECTS (64).
        const DWORD batchCount = static_cast<DWORD>(
            std::min<size_t>(waitList.size(), MAXIMUM_WAIT_OBJECTS));
        const DWORD waitRes = WaitForMultipleObjects(
            batchCount, waitList.data(), FALSE, INFINITE);
        if (waitRes == WAIT_OBJECT_0) {
            return false; // Stopped/cancelled.
        }
        if (waitRes > WAIT_OBJECT_0 && waitRes < WAIT_OBJECT_0 + batchCount) {
            const size_t signaledIndex = static_cast<size_t>(waitRes - WAIT_OBJECT_0);
            waitList.erase(waitList.begin() + static_cast<std::ptrdiff_t>(signaledIndex));
            continue;
        }
        Logger::instance().logWin32Error(L"ProcessManager", L"WaitForMultipleObjects", GetLastError());
        return false;
    }

    return true; // All tracked handles exited.
}

} // namespace

uint64_t currentFileTimeUint64() noexcept {
    FILETIME ft{};
    GetSystemTimeAsFileTime(&ft);
    return fileTimeToUint64(ft);
}

bool getProcessCreationTime(DWORD pid, uint64_t& outCreationTime) noexcept {
    outCreationTime = 0;
    UniqueHandle proc(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    if (!proc) {
        return false;
    }
    FILETIME created{}, exited{}, kernel{}, user{};
    if (!GetProcessTimes(proc.get(), &created, &exited, &kernel, &user)) {
        return false;
    }
    outCreationTime = fileTimeToUint64(created);
    return true;
}

bool isProcessAlive(const ProcessIdentity& id) noexcept {
    if (id.pid == 0) {
        return false;
    }
    UniqueHandle proc(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, id.pid));
    if (!proc) {
        return false;
    }
    DWORD exitCode = 0;
    if (!GetExitCodeProcess(proc.get(), &exitCode) || exitCode != STILL_ACTIVE) {
        return false;
    }
    if (id.creationTime != 0) {
        FILETIME created{}, exited{}, kernel{}, user{};
        if (!GetProcessTimes(proc.get(), &created, &exited, &kernel, &user)) {
            return false;
        }
        if (fileTimeToUint64(created) != id.creationTime) {
            return false; // PID was reused by a different process.
        }
    }
    return true;
}

std::optional<std::filesystem::path> getProcessImagePath(DWORD pid) {
    UniqueHandle proc(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    if (!proc) {
        return std::nullopt;
    }
    std::wstring buf(32768, L'\0');
    DWORD size = static_cast<DWORD>(buf.size());
    if (!QueryFullProcessImageNameW(proc.get(), 0, buf.data(), &size)) {
        return std::nullopt;
    }
    buf.resize(size);
    return std::filesystem::path(buf);
}

bool matchesLauncherCandidate(const std::filesystem::path& candidateExe,
                              const std::filesystem::path& targetDir,
                              const std::vector<std::wstring>& ruleTargets) {
    if (candidateExe.empty()) {
        return false;
    }
    const std::wstring baseName = toLower(candidateExe.filename().wstring());
    for (const auto& rule : ruleTargets) {
        if (toLower(rule) == baseName) {
            return true;
        }
    }

    const std::wstring dirPrefix = normalizeDirPrefix(targetDir);
    if (!dirPrefix.empty()) {
        std::wstring candNorm = toLower(candidateExe.lexically_normal().wstring());
        std::replace(candNorm.begin(), candNorm.end(), L'/', L'\\');
        if (candNorm.rfind(dirPrefix, 0) == 0) {
            return true;
        }
    }
    return false;
}

ProcessManager::ProcessManager() {
    iocp_.reset(CreateIoCompletionPort(INVALID_HANDLE_VALUE, nullptr, 0, 1));
    if (!iocp_) {
        Logger::instance().logWin32Error(L"ProcessManager", L"CreateIoCompletionPort", GetLastError());
        return;
    }
    iocpThread_ = std::thread([this]() { iocpLoop(); });
}

ProcessManager::~ProcessManager() {
    shuttingDown_.store(true);
    cancelAllSessions();

    if (iocp_) {
        PostQueuedCompletionStatus(iocp_.get(), 0, kIocpShutdownKey, nullptr);
    }
    if (iocpThread_.joinable()) {
        iocpThread_.join();
    }

    std::vector<std::thread> toJoin;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        toJoin.swap(retiredThreads_);
    }
    joinThreadsOutsideLock(toJoin);
}

void ProcessManager::joinThreadsOutsideLock(std::vector<std::thread>& threads) {
    const auto selfId = std::this_thread::get_id();
    for (auto& t : threads) {
        if (t.joinable()) {
            if (t.get_id() == selfId) {
                t.detach();
            } else {
                t.join();
            }
        }
    }
    threads.clear();
}

void ProcessManager::setSessionExitedCallback(SessionExitedCallback cb) {
    std::lock_guard<std::mutex> lock(mutex_);
    onSessionExited_ = std::move(cb);
}

void ProcessManager::setSessionProcessesUpdatedCallback(SessionProcessesUpdatedCallback cb) {
    std::lock_guard<std::mutex> lock(mutex_);
    onProcessesUpdated_ = std::move(cb);
}

void ProcessManager::iocpLoop() {
    while (true) {
        DWORD numBytes = 0;
        ULONG_PTR key = 0;
        LPOVERLAPPED overlapped = nullptr;
        const BOOL ok = GetQueuedCompletionStatus(
            iocp_.get(), &numBytes, &key, &overlapped, INFINITE);
        if (!ok && overlapped == nullptr && key == 0) {
            break;
        }
        if (key == kIocpShutdownKey) {
            break;
        }
        if (numBytes == JOB_OBJECT_MSG_ACTIVE_PROCESS_ZERO) {
            handleSessionCompletion(static_cast<uint64_t>(key));
        }
    }
}

LaunchResult ProcessManager::launch(const LaunchRequest& request) {
    LaunchResult result;
    if (request.targetPath.empty()) {
        result.win32Error = ERROR_INVALID_PARAMETER;
        result.message = L"Target path is empty.";
        return result;
    }

    if (!iocp_) {
        result.win32Error = ERROR_INTERNAL_ERROR;
        result.message = L"IOCP is not initialized.";
        return result;
    }

    std::filesystem::path exePath = request.targetPath;
    std::wstring args = request.arguments;
    std::filesystem::path workDir = request.workingDirectory;

    const std::wstring initialExt = toLower(exePath.extension().wstring());
    if (initialExt == L".lnk") {
        ResolvedTarget resolved;
        std::wstring lnkErr;
        if (!resolveShortcut(exePath, resolved, &lnkErr)) {
            result.win32Error = ERROR_FILE_NOT_FOUND;
            result.message = lnkErr.empty() ? L"Failed to resolve .lnk shortcut." : lnkErr;
            return result;
        }
        exePath = resolved.targetPath;
        if (!resolved.arguments.empty()) {
            args = args.empty() ? resolved.arguments : (resolved.arguments + L" " + args);
        }
        if (workDir.empty()) {
            workDir = resolved.workingDirectory;
        }
    }

    if (workDir.empty()) {
        workDir = exePath.parent_path();
    }

    const std::wstring ext = toLower(exePath.extension().wstring());
    const bool isBatch = (ext == L".bat" || ext == L".cmd");
    const bool isExe = (ext == L".exe");

    const uint64_t sessionId = nextSessionId_.fetch_add(1);
    auto session = std::make_shared<Session>();
    session->id = sessionId;
    session->stopEvent.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    session->targetDir = exePath.parent_path();
    session->ruleTargets = lookupRuleTargets(exePath, request.launcherRules);
    session->launchFileTime = currentFileTimeUint64();
    session->launcherGraceSeconds = std::max(0, request.launcherGraceSeconds);
    session->launcherWaitSeconds = std::max(0, request.launcherWaitSeconds);

    if (!session->stopEvent) {
        result.win32Error = GetLastError();
        result.message = L"Failed to create session stop event.";
        return result;
    }

    // Helper lambda to launch via ShellExecuteExW (for UAC or non-exe/bat/cmd files).
    auto launchViaShellExecute = [&](bool requestElevation) -> LaunchResult {
        LaunchResult sr;
        SHELLEXECUTEINFOW sei{};
        sei.cbSize = sizeof(sei);
        sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
        sei.lpVerb = requestElevation ? L"runas" : nullptr;
        sei.lpFile = exePath.c_str();
        sei.lpParameters = args.empty() ? nullptr : args.c_str();
        sei.lpDirectory = workDir.empty() ? nullptr : workDir.c_str();
        sei.nShow = SW_SHOWNORMAL;

        if (!ShellExecuteExW(&sei)) {
            const DWORD err = GetLastError();
            sr.win32Error = err;
            sr.message = (err == ERROR_CANCELLED)
                ? L"Elevation request was cancelled by the user."
                : (L"ShellExecuteExW failed: " + Logger::formatWin32Error(err));
            Logger::instance().logWin32Error(L"ProcessManager", L"ShellExecuteExW", err);
            return sr;
        }

        if (!sei.hProcess) {
            sr.win32Error = ERROR_GEN_FAILURE;
            sr.message = L"ShellExecuteExW succeeded but returned no process handle.";
            Logger::instance().log(LogLevel::Warning, L"ProcessManager", sr.message);
            return sr;
        }

        UniqueHandle procHandle(sei.hProcess);
        const DWORD pid = GetProcessId(procHandle.get());
        uint64_t ctime = 0;
        if (pid != 0) {
            getProcessCreationTime(pid, ctime);
        }
        session->processes.push_back(ProcessIdentity{pid, ctime});

        {
            std::lock_guard<std::mutex> lock(mutex_);
            sessions_[sessionId] = session;
        }

        std::vector<UniqueHandle> waitHandles;
        waitHandles.push_back(std::move(procHandle));
        startHandleWaitThread(session, std::move(waitHandles));

        sr.ok = true;
        sr.sessionId = sessionId;
        sr.rootProcess = ProcessIdentity{pid, ctime};
        sr.elevated = requestElevation;
        sr.message = L"Process launched via ShellExecuteExW.";
        return sr;
    };

    if (!isExe && !isBatch) {
        return launchViaShellExecute(false);
    }

    // Create Job Object WITHOUT JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE so crashing CMonitor
    // never terminates the user's game/application.
    session->job.reset(CreateJobObjectW(nullptr, nullptr));
    if (!session->job) {
        const DWORD err = GetLastError();
        Logger::instance().logWin32Error(L"ProcessManager", L"CreateJobObjectW", err);
        result.win32Error = err;
        result.message = L"CreateJobObjectW failed: " + Logger::formatWin32Error(err);
        return result;
    }

    JOBOBJECT_ASSOCIATE_COMPLETION_PORT port{};
    port.CompletionKey = reinterpret_cast<PVOID>(static_cast<ULONG_PTR>(sessionId));
    port.CompletionPort = iocp_.get();
    if (!SetInformationJobObject(
            session->job.get(),
            JobObjectAssociateCompletionPortInformation,
            &port,
            sizeof(port))) {
        const DWORD err = GetLastError();
        Logger::instance().logWin32Error(L"ProcessManager", L"SetInformationJobObject", err);
        result.win32Error = err;
        result.message = L"SetInformationJobObject failed: " + Logger::formatWin32Error(err);
        return result;
    }

    std::wstring comspec;
    std::wstring cmdLine;
    const wchar_t* applicationName = nullptr;
    DWORD creationFlags = CREATE_SUSPENDED;
    if (isBatch) {
        comspec = getEnvVar(L"ComSpec");
        if (comspec.empty()) {
            comspec = L"C:\\Windows\\System32\\cmd.exe";
        }
        applicationName = comspec.c_str();
        cmdLine = quoteArgIfNeeded(comspec) + L" /c \"" + quoteArgIfNeeded(exePath.wstring());
        if (!args.empty()) {
            cmdLine += L" " + args;
        }
        cmdLine += L"\"";
        creationFlags |= CREATE_NEW_CONSOLE;
    } else {
        applicationName = exePath.c_str();
        cmdLine = quoteArgIfNeeded(exePath.wstring());
        if (!args.empty()) {
            cmdLine += L" " + args;
        }
    }

    std::wstring mutableCmdLine = cmdLine;
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};

    if (!CreateProcessW(
            applicationName,
            mutableCmdLine.data(),
            nullptr,
            nullptr,
            FALSE,
            creationFlags,
            nullptr,
            workDir.empty() ? nullptr : workDir.c_str(),
            &si,
            &pi)) {
        const DWORD err = GetLastError();
        if (err == ERROR_ELEVATION_REQUIRED && isExe) {
            Logger::instance().log(LogLevel::Info, L"ProcessManager",
                L"ERROR_ELEVATION_REQUIRED for " + exePath.wstring() + L", falling back to UAC runas.");
            return launchViaShellExecute(true);
        }
        Logger::instance().logWin32Error(L"ProcessManager", L"CreateProcessW", err);
        result.win32Error = err;
        result.message = L"CreateProcessW failed: " + Logger::formatWin32Error(err);
        return result;
    }

    UniqueHandle procHandle(pi.hProcess);
    UniqueHandle threadHandle(pi.hThread);

    uint64_t ctime = 0;
    getProcessCreationTime(pi.dwProcessId, ctime);
    session->processes.push_back(ProcessIdentity{pi.dwProcessId, ctime});

    const bool assignedToJob = AssignProcessToJobObject(session->job.get(), procHandle.get()) != FALSE;
    if (!assignedToJob) {
        const DWORD assignErr = GetLastError();
        Logger::instance().logWin32Error(L"ProcessManager", L"AssignProcessToJobObject", assignErr);
        session->job.reset();
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);
        sessions_[sessionId] = session;
    }

    if (ResumeThread(threadHandle.get()) == static_cast<DWORD>(-1)) {
        const DWORD err = GetLastError();
        Logger::instance().logWin32Error(L"ProcessManager", L"ResumeThread", err);
    }

    if (!assignedToJob) {
        // Fallback: track root process handle directly without Job Object.
        std::vector<UniqueHandle> waitHandles;
        waitHandles.push_back(std::move(procHandle));
        startHandleWaitThread(session, std::move(waitHandles));
    }

    result.ok = true;
    result.sessionId = sessionId;
    result.rootProcess = ProcessIdentity{pi.dwProcessId, ctime};
    result.elevated = false;
    result.message = assignedToJob
        ? L"Process launched and tracked via Job Object."
        : L"Process launched and tracked via process handle fallback.";
    Logger::instance().log(LogLevel::Info, L"ProcessManager",
        L"Started session " + std::to_wstring(sessionId) + L" PID=" + std::to_wstring(pi.dwProcessId) +
        L" (" + exePath.filename().wstring() + L")");
    return result;
}

uint64_t ProcessManager::adoptProcesses(const std::vector<ProcessIdentity>& processes) {
    std::vector<UniqueHandle> handles;
    std::vector<ProcessIdentity> alive;

    for (const auto& id : processes) {
        if (!isProcessAlive(id)) {
            continue;
        }
        UniqueHandle h(OpenProcess(SYNCHRONIZE, FALSE, id.pid));
        if (!h) {
            Logger::instance().logWin32Error(L"ProcessManager", L"OpenProcess(SYNCHRONIZE)", GetLastError());
            continue;
        }
        handles.push_back(std::move(h));
        alive.push_back(id);
    }

    if (handles.empty()) {
        return 0;
    }

    const uint64_t sessionId = nextSessionId_.fetch_add(1);
    auto session = std::make_shared<Session>();
    session->id = sessionId;
    session->stopEvent.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    session->graceCheckDone = true; // Adopted orphans skip launcher stub check.
    session->processes = std::move(alive);

    {
        std::lock_guard<std::mutex> lock(mutex_);
        sessions_[sessionId] = session;
    }

    startHandleWaitThread(session, std::move(handles));
    Logger::instance().log(LogLevel::Info, L"ProcessManager",
        L"Adopted " + std::to_wstring(session->processes.size()) +
        L" orphaned process(es) into session " + std::to_wstring(sessionId));
    return sessionId;
}

void ProcessManager::startHandleWaitThread(const std::shared_ptr<Session>& session,
                                           std::vector<UniqueHandle> handles) {
    std::lock_guard<std::mutex> lock(mutex_);
    session->waitThreads.emplace_back([this, session, waitList = std::move(handles)]() mutable {
        const bool allExited = waitForHandlesInterruptible(waitList, session->stopEvent.get());
        if (allExited && !shuttingDown_.load()) {
            handleSessionCompletion(session->id);
        }
    });
}

void ProcessManager::startGraceCheckThread(const std::shared_ptr<Session>& session) {
    std::lock_guard<std::mutex> lock(mutex_);
    session->waitThreads.emplace_back([this, session]() {
        if (session->launcherWaitSeconds > 0) {
            const DWORD waitMs = static_cast<DWORD>(session->launcherWaitSeconds) * 1000;
            const DWORD w = WaitForSingleObject(session->stopEvent.get(), waitMs);
            if (w == WAIT_OBJECT_0 || shuttingDown_.load()) {
                return;
            }
        }

        std::set<DWORD> excludePids;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            for (const auto& p : session->processes) {
                excludePids.insert(p.pid);
            }
        }

        auto candidates = findNewLauncherChildren(
            session->targetDir, session->ruleTargets, session->launchFileTime, excludePids);

        std::vector<UniqueHandle> childHandles;
        std::vector<ProcessIdentity> opened;
        for (const auto& id : candidates) {
            UniqueHandle h(OpenProcess(SYNCHRONIZE, FALSE, id.pid));
            if (h) {
                childHandles.push_back(std::move(h));
                opened.push_back(id);
            }
        }

        if (childHandles.empty()) {
            finalizeSessionAndNotify(session->id);
            return;
        }

        SessionProcessesUpdatedCallback updateCb;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            for (const auto& id : opened) {
                session->processes.push_back(id);
            }
            updateCb = onProcessesUpdated_;
        }
        Logger::instance().log(LogLevel::Info, L"ProcessManager",
            L"Session " + std::to_wstring(session->id) +
            L" launcher heuristic attached to " + std::to_wstring(opened.size()) +
            L" child process(es).");
        if (updateCb) {
            updateCb(session->id, opened);
        }

        const bool allExited = waitForHandlesInterruptible(childHandles, session->stopEvent.get());
        if (allExited && !shuttingDown_.load()) {
            finalizeSessionAndNotify(session->id);
        }
    });
}

void ProcessManager::handleSessionCompletion(uint64_t sessionId) {
    std::shared_ptr<Session> session;
    bool runGraceCheck = false;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = sessions_.find(sessionId);
        if (it == sessions_.end()) {
            return;
        }
        session = it->second;
        if (!session->graceCheckDone && session->launcherGraceSeconds > 0) {
            const uint64_t now = currentFileTimeUint64();
            const uint64_t elapsed = (now >= session->launchFileTime) ? (now - session->launchFileTime) : 0;
            const uint64_t graceThreshold = static_cast<uint64_t>(session->launcherGraceSeconds) * kFileTimeOneSecond;
            if (elapsed <= graceThreshold) {
                session->graceCheckDone = true;
                runGraceCheck = true;
            }
        }
    }

    if (runGraceCheck) {
        Logger::instance().log(LogLevel::Info, L"ProcessManager",
            L"Session " + std::to_wstring(sessionId) +
            L" exited quickly; running bounded launcher check.");
        startGraceCheckThread(session);
        return;
    }

    finalizeSessionAndNotify(sessionId);
}

void ProcessManager::finalizeSessionAndNotify(uint64_t sessionId) {
    SessionExitedCallback cb;
    std::vector<std::thread> threadsToRetire;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = sessions_.find(sessionId);
        if (it == sessions_.end()) {
            return;
        }
        threadsToRetire = std::move(it->second->waitThreads);
        sessions_.erase(it);
        // Move retired threads to be joined cleanly on destructor/cancel (never detach leaks).
        for (auto& t : threadsToRetire) {
            if (t.get_id() == std::this_thread::get_id()) {
                retiredThreads_.push_back(std::move(t));
            } else if (t.joinable()) {
                retiredThreads_.push_back(std::move(t));
            }
        }
        cb = onSessionExited_;
    }

    Logger::instance().log(LogLevel::Info, L"ProcessManager",
        L"Session " + std::to_wstring(sessionId) + L" completed.");
    if (cb) {
        cb(sessionId);
    }
}

void ProcessManager::cancelAllSessions() {
    std::vector<std::thread> toJoin;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto& [_, session] : sessions_) {
            if (session->stopEvent) {
                SetEvent(session->stopEvent.get());
            }
            for (auto& t : session->waitThreads) {
                toJoin.push_back(std::move(t));
            }
            session->waitThreads.clear();
        }
        sessions_.clear();
        for (auto& t : retiredThreads_) {
            toJoin.push_back(std::move(t));
        }
        retiredThreads_.clear();
    }
    joinThreadsOutsideLock(toJoin);
}

std::vector<ProcessIdentity> ProcessManager::getSessionProcesses(uint64_t sessionId) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = sessions_.find(sessionId);
    if (it == sessions_.end()) {
        return {};
    }
    return it->second->processes;
}

std::vector<ProcessIdentity> ProcessManager::getAllTrackedProcesses() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<ProcessIdentity> all;
    for (const auto& [_, session] : sessions_) {
        all.insert(all.end(), session->processes.begin(), session->processes.end());
    }
    return all;
}

size_t ProcessManager::activeSessionCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return sessions_.size();
}

} // namespace cmonitor
