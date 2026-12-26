#pragma once

#include <windows.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>

namespace cmonitor {

constexpr uint32_t kMaxIpcFrameBytes = 64u * 1024u;

enum class IpcErrorCode : int {
    Ok = 0,
    InvalidRequest = 1,
    LockedToOtherMonitor = 2,
    MonitorError = 3,
    LaunchError = 4,
    InternalError = 5,
    ConnectionFailed = 6
};

struct IpcMessage {
    std::unordered_map<std::string, std::string> fields;

    void set(std::string_view key, std::string_view value);
    void setWide(std::string_view key, std::wstring_view value);
    std::string get(std::string_view key, std::string_view fallback = "") const;
    std::wstring getWide(std::string_view key, std::wstring_view fallback = L"") const;
    int getInt(std::string_view key, int fallback = 0) const;

    std::string serialize() const;
    static bool deserialize(std::string_view payload, IpcMessage& outMsg);

    static IpcMessage makeOk(std::wstring_view message = L"");
    static IpcMessage makeError(IpcErrorCode code, std::wstring_view message);
    bool isOk() const;
    IpcErrorCode errorCode() const;
};

std::wstring getCurrentUserSidString();
std::wstring getDefaultPipeName();
std::wstring getDefaultLifecycleMutexName();

bool writePipeFrame(HANDLE pipe,
                    const IpcMessage& msg,
                    DWORD timeoutMs = 5000,
                    HANDLE cancelEvent = nullptr);

bool readPipeFrame(HANDLE pipe,
                   IpcMessage& outMsg,
                   DWORD timeoutMs = 5000,
                   HANDLE cancelEvent = nullptr);

} // namespace cmonitor
