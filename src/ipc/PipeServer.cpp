#include "ipc/PipeServer.hpp"

#include "common/Logger.hpp"

#include <sddl.h>

namespace cmonitor {

PipeServer::PipeServer(std::wstring pipeName, RequestHandler handler)
    : pipeName_(std::move(pipeName)), handler_(std::move(handler)) {}

PipeServer::~PipeServer() {
    stop();
}

bool PipeServer::start() {
    if (running_.load()) {
        return true;
    }
    stopEvent_.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!stopEvent_) {
        Logger::instance().logWin32Error(L"PipeServer", L"CreateEventW", GetLastError());
        return false;
    }

    // Build DACL allowing only the current user SID and LocalSystem.
    const std::wstring sid = getCurrentUserSidString();
    if (sid != L"default") {
        const std::wstring sddl = L"D:(A;;GA;;;SY)(A;;GA;;;" + sid + L")";
        PSECURITY_DESCRIPTOR rawSd = nullptr;
        if (ConvertStringSecurityDescriptorToSecurityDescriptorW(
                sddl.c_str(), SDDL_REVISION_1, &rawSd, nullptr) && rawSd != nullptr) {
            securityDescriptor_.reset(rawSd);
        } else {
            Logger::instance().logWin32Error(L"PipeServer",
                L"ConvertStringSecurityDescriptorToSecurityDescriptorW", GetLastError());
        }
    }

    // Create the first pipe instance synchronously so clients can connect immediately
    // after start() returns.
    UniqueHandle initialPipe = createPipeInstance();
    if (!initialPipe) {
        Logger::instance().logWin32Error(L"PipeServer", L"CreateNamedPipeW(initial)", GetLastError());
        stopEvent_.reset();
        return false;
    }

    UniqueHandle readyEvent(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!readyEvent) {
        Logger::instance().logWin32Error(L"PipeServer", L"CreateEventW(ready)", GetLastError());
        stopEvent_.reset();
        return false;
    }

    running_.store(true);
    serverThread_ = std::thread(
        [this, pipe = std::move(initialPipe), ready = readyEvent.get()]() mutable {
            acceptLoop(std::move(pipe), ready);
        });
    WaitForSingleObject(readyEvent.get(), INFINITE);
    return true;
}

void PipeServer::stop() {
    if (!running_.exchange(false)) {
        return;
    }
    if (stopEvent_) {
        SetEvent(stopEvent_.get());
    }
    if (serverThread_.joinable()) {
        serverThread_.join();
    }
    stopEvent_.reset();
}

UniqueHandle PipeServer::createPipeInstance() const {
    SECURITY_ATTRIBUTES sa{};
    SECURITY_ATTRIBUTES* saPtr = nullptr;
    if (securityDescriptor_) {
        sa.nLength = sizeof(sa);
        sa.lpSecurityDescriptor = securityDescriptor_.get();
        sa.bInheritHandle = FALSE;
        saPtr = &sa;
    }

    return UniqueHandle(CreateNamedPipeW(
        pipeName_.c_str(),
        PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
        PIPE_UNLIMITED_INSTANCES,
        kMaxIpcFrameBytes + 16,
        kMaxIpcFrameBytes + 16,
        5000,
        saPtr));
}

void PipeServer::acceptLoop(UniqueHandle initialPipe, HANDLE readyEvent) {
    // Keep the named pipe instance alive across requests so there is never a
    // zero-instance gap between DisconnectNamedPipe and the next ConnectNamedPipe.
    UniqueHandle pipe = std::move(initialPipe);
    while (running_.load()) {
        if (!pipe) {
            pipe = createPipeInstance();
        }
        if (!pipe) {
            if (readyEvent) {
                SetEvent(readyEvent);
                readyEvent = nullptr;
            }
            Logger::instance().logWin32Error(L"PipeServer", L"CreateNamedPipeW", GetLastError());
            if (WaitForSingleObject(stopEvent_.get(), 250) == WAIT_OBJECT_0) {
                break;
            }
            continue;
        }

        UniqueHandle connectEvent(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        if (!connectEvent) {
            if (readyEvent) {
                SetEvent(readyEvent);
                readyEvent = nullptr;
            }
            Logger::instance().logWin32Error(L"PipeServer", L"CreateEventW(connect)", GetLastError());
            break;
        }

        OVERLAPPED ov{};
        ov.hEvent = connectEvent.get();

        bool connected = false;
        const BOOL ok = ConnectNamedPipe(pipe.get(), &ov);
        if (readyEvent) {
            SetEvent(readyEvent);
            readyEvent = nullptr;
        }
        if (ok) {
            connected = true;
        } else {
            const DWORD err = GetLastError();
            if (err == ERROR_PIPE_CONNECTED) {
                connected = true;
            } else if (err == ERROR_IO_PENDING) {
                HANDLE events[2]{stopEvent_.get(), connectEvent.get()};
                const DWORD w = WaitForMultipleObjects(2, events, FALSE, INFINITE);
                if (w == WAIT_OBJECT_0) {
                    CancelIoEx(pipe.get(), &ov);
                    DWORD ignored = 0;
                    GetOverlappedResult(pipe.get(), &ov, &ignored, TRUE);
                    break;
                }
                if (w == WAIT_OBJECT_0 + 1) {
                    DWORD transferred = 0;
                    connected = GetOverlappedResult(pipe.get(), &ov, &transferred, FALSE) != FALSE;
                }
            } else {
                Logger::instance().logWin32Error(L"PipeServer", L"ConnectNamedPipe", err);
                pipe.reset();
                continue;
            }
        }

        if (!connected || !running_.load()) {
            if (!DisconnectNamedPipe(pipe.get())) {
                pipe.reset();
            }
            continue;
        }

        IpcMessage request;
        if (readPipeFrame(pipe.get(), request, 5000, stopEvent_.get())) {
            IpcMessage response;
            if (handler_) {
                try {
                    response = handler_(request);
                } catch (const std::exception& ex) {
                    Logger::instance().log(LogLevel::Error, L"PipeServer",
                        L"Handler threw exception.");
                    response = IpcMessage::makeError(
                        IpcErrorCode::InternalError,
                        L"Internal error in coordinator.");
                    (void)ex;
                } catch (...) {
                    response = IpcMessage::makeError(
                        IpcErrorCode::InternalError,
                        L"Unknown internal error in coordinator.");
                }
            } else {
                response = IpcMessage::makeError(IpcErrorCode::InternalError, L"No handler configured.");
            }
            writePipeFrame(pipe.get(), response, 5000, stopEvent_.get());
            FlushFileBuffers(pipe.get());
        }

        if (!DisconnectNamedPipe(pipe.get())) {
            const DWORD discErr = GetLastError();
            if (discErr != ERROR_PIPE_NOT_CONNECTED) {
                Logger::instance().logWin32Error(L"PipeServer", L"DisconnectNamedPipe", discErr);
                pipe.reset();
            }
        }
    }
}

} // namespace cmonitor
