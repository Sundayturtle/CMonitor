#include "common/Logger.hpp"

#include "common/StringUtils.hpp"
#include "common/WinHandle.hpp"

#include <cstdio>
#include <system_error>

namespace cmonitor {

Logger& Logger::instance() {
    static Logger logger;
    return logger;
}

void Logger::initialize(const std::filesystem::path& filePath,
                        bool enabled,
                        LogLevel minLevel,
                        uint64_t maxBytes) {
    std::lock_guard<std::mutex> lock(mutex_);
    filePath_ = filePath;
    enabled_ = enabled;
    minLevel_ = minLevel;
    maxBytes_ = maxBytes > 0 ? maxBytes : (1024ULL * 1024ULL);

    if (enabled_ && !filePath_.parent_path().empty()) {
        std::error_code ec;
        std::filesystem::create_directories(filePath_.parent_path(), ec);
    }
}

void Logger::setEnabled(bool enabled) {
    std::lock_guard<std::mutex> lock(mutex_);
    enabled_ = enabled;
}

void Logger::setMinLevel(LogLevel minLevel) {
    std::lock_guard<std::mutex> lock(mutex_);
    minLevel_ = minLevel;
}

const char* Logger::levelToString(LogLevel level) noexcept {
    switch (level) {
        case LogLevel::Debug:   return "DEBUG";
        case LogLevel::Info:    return "INFO";
        case LogLevel::Warning: return "WARN";
        case LogLevel::Error:   return "ERROR";
    }
    return "INFO";
}

std::wstring Logger::formatWin32Error(DWORD errorCode) {
    if (errorCode == ERROR_SUCCESS) {
        return L"The operation completed successfully.";
    }
    wchar_t* rawBuffer = nullptr;
    const DWORD flags = FORMAT_MESSAGE_ALLOCATE_BUFFER |
                        FORMAT_MESSAGE_FROM_SYSTEM |
                        FORMAT_MESSAGE_IGNORE_INSERTS;
    const DWORD len = FormatMessageW(
        flags,
        nullptr,
        errorCode,
        MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        reinterpret_cast<LPWSTR>(&rawBuffer),
        0,
        nullptr);
    std::wstring message;
    if (len > 0 && rawBuffer != nullptr) {
        UniqueLocalPtr<wchar_t> bufGuard(rawBuffer);
        message = trim(std::wstring_view(bufGuard.get(), len));
    } else {
        message = L"Unknown Win32 error";
    }
    return message;
}

void Logger::rotateIfNeededLocked() {
    if (filePath_.empty()) {
        return;
    }
    std::error_code ec;
    const auto size = std::filesystem::file_size(filePath_, ec);
    if (ec || size < maxBytes_) {
        return;
    }
    const std::filesystem::path backupPath(filePath_.wstring() + L".old");
    MoveFileExW(filePath_.c_str(), backupPath.c_str(), MOVEFILE_REPLACE_EXISTING);
}

void Logger::log(LogLevel level, std::wstring_view component, std::wstring_view message) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!enabled_ || filePath_.empty() || static_cast<int>(level) < static_cast<int>(minLevel_)) {
        return;
    }

    rotateIfNeededLocked();

    SYSTEMTIME st{};
    GetLocalTime(&st);

    char header[96]{};
    const int headerLen = std::snprintf(
        header,
        sizeof(header),
        "[%04u-%02u-%02u %02u:%02u:%02u.%03u] [%s] ",
        st.wYear, st.wMonth, st.wDay,
        st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
        levelToString(level));

    std::string line;
    if (headerLen > 0) {
        line.append(header, static_cast<size_t>(headerLen));
    }
    line.push_back('[');
    line.append(wideToUtf8(component));
    line.append("] ");
    line.append(wideToUtf8(message));
    line.append("\r\n");

    UniqueHandle file(CreateFileW(
        filePath_.c_str(),
        FILE_APPEND_DATA,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr,
        OPEN_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr));
    if (!file) {
        return;
    }
    DWORD written = 0;
    WriteFile(file.get(), line.data(), static_cast<DWORD>(line.size()), &written, nullptr);
}

void Logger::logWin32Error(std::wstring_view component, std::wstring_view apiName, DWORD errorCode) {
    std::wstring msg;
    msg.append(apiName);
    msg.append(L" failed (code ");
    msg.append(std::to_wstring(errorCode));
    msg.append(L"): ");
    msg.append(formatWin32Error(errorCode));
    log(LogLevel::Error, component, msg);
}

} // namespace cmonitor
