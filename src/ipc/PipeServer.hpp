#pragma once

#include "common/WinHandle.hpp"
#include "ipc/IpcProtocol.hpp"

#include <atomic>
#include <functional>
#include <string>
#include <thread>

namespace cmonitor {

class PipeServer {
public:
    using RequestHandler = std::function<IpcMessage(const IpcMessage& request)>;

    PipeServer(std::wstring pipeName, RequestHandler handler);
    ~PipeServer();

    PipeServer(const PipeServer&) = delete;
    PipeServer& operator=(const PipeServer&) = delete;

    bool start();
    void stop();
    bool isRunning() const noexcept { return running_.load(); }

private:
    void acceptLoop(UniqueHandle initialPipe, HANDLE readyEvent);
    UniqueHandle createPipeInstance() const;

    std::wstring pipeName_;
    RequestHandler handler_;
    UniqueLocalPtr<void> securityDescriptor_;
    UniqueHandle stopEvent_;
    std::thread serverThread_;
    std::atomic<bool> running_{false};
};

} // namespace cmonitor
