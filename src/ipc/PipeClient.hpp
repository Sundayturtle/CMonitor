#pragma once

#include "ipc/IpcProtocol.hpp"

#include <windows.h>

#include <filesystem>
#include <string>

namespace cmonitor {

class PipeClient {
public:
    PipeClient(std::wstring pipeName = getDefaultPipeName(),
               std::wstring lifecycleMutexName = getDefaultLifecycleMutexName());

    bool sendRequest(const IpcMessage& request,
                     IpcMessage& outResponse,
                     DWORD timeoutMs = 5000) const;

    bool isServerRunning(DWORD timeoutMs = 1000) const;

    bool ensureDaemonAndSend(const std::filesystem::path& daemonExePath,
                             const IpcMessage& request,
                             IpcMessage& outResponse,
                             DWORD connectTimeoutMs = 4000,
                             DWORD requestTimeoutMs = 15000) const;

private:
    std::wstring pipeName_;
    std::wstring lifecycleMutexName_;
};

} // namespace cmonitor
