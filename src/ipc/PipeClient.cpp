#include "ipc/PipeClient.hpp"

#include "common/Logger.hpp"
#include "common/WinHandle.hpp"

namespace cmonitor {
namespace {

class ScopedMutexLock {
public:
    ScopedMutexLock(HANDLE mutex, DWORD timeoutMs) noexcept : mutex_(mutex) {
        if (mutex_) {
            const DWORD w = WaitForSingleObject(mutex_, timeoutMs);
            locked_ = (w == WAIT_OBJECT_0 || w == WAIT_ABANDONED);
        }
    }
    ~ScopedMutexLock() noexcept {
        if (locked_ && mutex_) {
            ReleaseMutex(mutex_);
        }
    }
    bool locked() const noexcept { return locked_; }

private:
    HANDLE mutex_ = nullptr;
    bool locked_ = false;
};

UniqueHandle openPipeWithWait(const std::wstring& pipeName,
                              DWORD timeoutMs,
                              bool retryNotFound,
                              DWORD& outLastError) {
    outLastError = ERROR_SUCCESS;
    const DWORD startTick = GetTickCount();

    while (true) {
        UniqueHandle pipe(CreateFileW(
            pipeName.c_str(),
            GENERIC_READ | GENERIC_WRITE,
            0,
            nullptr,
            OPEN_EXISTING,
            FILE_FLAG_OVERLAPPED,
            nullptr));
        if (pipe) {
            return pipe;
        }

        const DWORD err = GetLastError();
        outLastError = err;
        const DWORD elapsed = GetTickCount() - startTick;
        if (elapsed >= timeoutMs) {
            return {};
        }

        if (err == ERROR_PIPE_BUSY) {
            const DWORD remaining = timeoutMs - elapsed;
            WaitNamedPipeW(pipeName.c_str(), remaining > 0 ? remaining : 1);
            continue;
        }
        if (retryNotFound && err == ERROR_FILE_NOT_FOUND) {
            Sleep(25);
            continue;
        }
        return {};
    }
}

bool sendOnConnectedPipe(HANDLE pipe,
                         const IpcMessage& request,
                         IpcMessage& outResponse,
                         DWORD timeoutMs) {
    if (!writePipeFrame(pipe, request, timeoutMs)) {
        outResponse = IpcMessage::makeError(
            IpcErrorCode::ConnectionFailed,
            L"Failed to send IPC request to coordinator.");
        return false;
    }
    if (!readPipeFrame(pipe, outResponse, timeoutMs)) {
        outResponse = IpcMessage::makeError(
            IpcErrorCode::ConnectionFailed,
            L"Failed to read IPC response from coordinator.");
        return false;
    }
    return true;
}

} // namespace

PipeClient::PipeClient(std::wstring pipeName, std::wstring lifecycleMutexName)
    : pipeName_(std::move(pipeName)), lifecycleMutexName_(std::move(lifecycleMutexName)) {}

bool PipeClient::sendRequest(const IpcMessage& request,
                             IpcMessage& outResponse,
                             DWORD timeoutMs) const {
    outResponse = IpcMessage{};

    DWORD lastErr = ERROR_SUCCESS;
    UniqueHandle pipe = openPipeWithWait(pipeName_, timeoutMs, false, lastErr);
    if (!pipe) {
        outResponse = IpcMessage::makeError(
            IpcErrorCode::ConnectionFailed,
            L"Failed to connect to coordinator pipe (code " + std::to_wstring(lastErr) +
                L"): " + Logger::formatWin32Error(lastErr));
        return false;
    }

    return sendOnConnectedPipe(pipe.get(), request, outResponse, timeoutMs);
}

bool PipeClient::isServerRunning(DWORD timeoutMs) const {
    IpcMessage ping;
    ping.set("cmd", "ping");
    IpcMessage resp;
    return sendRequest(ping, resp, timeoutMs) && resp.isOk();
}

bool PipeClient::ensureDaemonAndSend(const std::filesystem::path& daemonExePath,
                                     const IpcMessage& request,
                                     IpcMessage& outResponse,
                                     DWORD connectTimeoutMs,
                                     DWORD requestTimeoutMs) const {
    // Fast path if daemon is already running.
    DWORD lastErr = ERROR_SUCCESS;
    if (UniqueHandle existingPipe = openPipeWithWait(pipeName_, 300, false, lastErr)) {
        return sendOnConnectedPipe(existingPipe.get(), request, outResponse, requestTimeoutMs);
    }

    // Hold lifecycle mutex while checking/spawning to avoid race with on-demand auto-exit.
    UniqueHandle mutex(CreateMutexW(nullptr, FALSE, lifecycleMutexName_.c_str()));
    ScopedMutexLock lock(mutex.get(), connectTimeoutMs);

    if (UniqueHandle existingPipe = openPipeWithWait(pipeName_, 300, false, lastErr)) {
        return sendOnConnectedPipe(existingPipe.get(), request, outResponse, requestTimeoutMs);
    }

    std::wstring cmdLine = L"\"" + daemonExePath.wstring() + L"\" --daemon";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};

    if (!CreateProcessW(
            daemonExePath.c_str(),
            cmdLine.data(),
            nullptr,
            nullptr,
            FALSE,
            CREATE_NO_WINDOW | DETACHED_PROCESS,
            nullptr,
            daemonExePath.parent_path().empty() ? nullptr : daemonExePath.parent_path().c_str(),
            &si,
            &pi)) {
        const DWORD err = GetLastError();
        Logger::instance().logWin32Error(L"PipeClient", L"CreateProcessW(--daemon)", err);
        outResponse = IpcMessage::makeError(
            IpcErrorCode::ConnectionFailed,
            L"Failed to start coordinator daemon: " + Logger::formatWin32Error(err));
        return false;
    }

    UniqueHandle procGuard(pi.hProcess);
    UniqueHandle threadGuard(pi.hThread);

    // Wait directly for the daemon's pipe to appear and send the request on that
    // same connection (no redundant ping disconnect/reconnect round-trip).
    UniqueHandle pipe = openPipeWithWait(pipeName_, connectTimeoutMs, true, lastErr);
    if (!pipe) {
        outResponse = IpcMessage::makeError(
            IpcErrorCode::ConnectionFailed,
            L"Timed out waiting for coordinator daemon pipe (code " +
                std::to_wstring(lastErr) + L"): " + Logger::formatWin32Error(lastErr));
        return false;
    }

    return sendOnConnectedPipe(pipe.get(), request, outResponse, requestTimeoutMs);
}

} // namespace cmonitor
