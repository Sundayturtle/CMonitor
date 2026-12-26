#pragma once

#include <windows.h>

#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <string_view>

namespace cmonitor {

enum class LogLevel {
    Debug = 0,
    Info = 1,
    Warning = 2,
    Error = 3
};

class Logger {
public:
    static Logger& instance();

    void initialize(const std::filesystem::path& filePath,
                    bool enabled = true,
                    LogLevel minLevel = LogLevel::Info,
                    uint64_t maxBytes = 1024ULL * 1024ULL);

    void setEnabled(bool enabled);
    void setMinLevel(LogLevel minLevel);

    void log(LogLevel level, std::wstring_view component, std::wstring_view message);
    void logWin32Error(std::wstring_view component, std::wstring_view apiName, DWORD errorCode);

    static std::wstring formatWin32Error(DWORD errorCode);

private:
    Logger() = default;
    void rotateIfNeededLocked();
    static const char* levelToString(LogLevel level) noexcept;

    std::mutex mutex_;
    std::filesystem::path filePath_;
    bool enabled_ = false;
    LogLevel minLevel_ = LogLevel::Info;
    uint64_t maxBytes_ = 1024ULL * 1024ULL;
};

} // namespace cmonitor
