#include "common/Paths.hpp"

#include "common/StringUtils.hpp"
#include "common/WinHandle.hpp"

#include <shlobj.h>

#include <limits>
#include <system_error>

namespace cmonitor {

std::filesystem::path getExecutableDir() {
    std::wstring buf(32768, L'\0');
    const DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    if (len == 0) {
        return {};
    }
    buf.resize(len);
    return std::filesystem::path(buf).parent_path();
}

std::filesystem::path getAppDataDir() {
    std::filesystem::path dir;
    PWSTR rawPath = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &rawPath)) && rawPath != nullptr) {
        UniqueCoTaskMemPtr<wchar_t> pathGuard(rawPath);
        dir = std::filesystem::path(pathGuard.get()) / L"CMonitor";
    } else {
        std::error_code ec;
        dir = std::filesystem::temp_directory_path(ec) / L"CMonitor";
    }
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return dir;
}

std::filesystem::path resolveConfigPathForDir(const std::filesystem::path& exeDir,
                                              const std::filesystem::path& appDataDir) {
    // Portable mode: if config.ini sits next to the executable, prefer it.
    if (!exeDir.empty()) {
        std::error_code ec;
        const auto portablePath = exeDir / L"config.ini";
        if (std::filesystem::exists(portablePath, ec)) {
            return portablePath;
        }
    }
    return appDataDir / L"config.ini";
}

std::filesystem::path resolveCustomTrayIconPath(const std::wstring& configuredPath,
                                                const std::filesystem::path& exeDir,
                                                const std::filesystem::path& appDataDir) {
    std::error_code ec;
    const std::wstring trimmed = stripQuotes(configuredPath);

    // Priority 1: explicit trayIconPath from config.ini (relative to exeDir first).
    if (!trimmed.empty()) {
        const std::filesystem::path candidate(trimmed);
        if (candidate.is_relative() && !exeDir.empty()) {
            const auto relToExe = exeDir / candidate;
            if (std::filesystem::exists(relToExe, ec)) {
                return relToExe;
            }
        }
        ec.clear();
        if (std::filesystem::exists(candidate, ec)) {
            return candidate;
        }
    }

    // Priority 2: cmonitor.ico next to the executable.
    if (!exeDir.empty()) {
        ec.clear();
        const auto nextToExe = exeDir / L"cmonitor.ico";
        if (std::filesystem::exists(nextToExe, ec)) {
            return nextToExe;
        }
    }

    // Priority 3: cmonitor.ico in %LOCALAPPDATA%\CMonitor.
    if (!appDataDir.empty()) {
        ec.clear();
        const auto inAppData = appDataDir / L"cmonitor.ico";
        if (std::filesystem::exists(inAppData, ec)) {
            return inAppData;
        }
    }

    return {};
}

std::filesystem::path getDefaultConfigPath() {
    return resolveConfigPathForDir(getExecutableDir(), getAppDataDir());
}

std::filesystem::path getDefaultLogPath() {
    return getAppDataDir() / L"cmonitor.log";
}

std::filesystem::path getDefaultRecoveryIniPath() {
    return getAppDataDir() / L"recovery.ini";
}

std::filesystem::path getDefaultSnapshotBinPath() {
    return getAppDataDir() / L"snapshot.bin";
}

bool atomicWriteFile(const std::filesystem::path& path,
                     const void* data,
                     size_t size,
                     DWORD* outError) {
    if (outError) {
        *outError = ERROR_SUCCESS;
    }
    const auto parent = path.parent_path();
    if (!parent.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(parent, ec);
    }

    const std::filesystem::path tmpPath(path.wstring() + L".tmp");
    UniqueHandle file(CreateFileW(
        tmpPath.c_str(),
        GENERIC_WRITE,
        0,
        nullptr,
        CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr));
    if (!file) {
        if (outError) {
            *outError = GetLastError();
        }
        return false;
    }

    const auto* bytes = static_cast<const unsigned char*>(data);
    size_t remaining = size;
    while (remaining > 0) {
        const size_t chunkSize = remaining > static_cast<size_t>(std::numeric_limits<DWORD>::max())
            ? static_cast<size_t>(std::numeric_limits<DWORD>::max())
            : remaining;
        DWORD written = 0;
        if (!WriteFile(file.get(), bytes, static_cast<DWORD>(chunkSize), &written, nullptr) || written == 0) {
            const DWORD err = GetLastError();
            file.reset();
            DeleteFileW(tmpPath.c_str());
            if (outError) {
                *outError = err;
            }
            return false;
        }
        bytes += written;
        remaining -= written;
    }

    if (!FlushFileBuffers(file.get())) {
        const DWORD err = GetLastError();
        file.reset();
        DeleteFileW(tmpPath.c_str());
        if (outError) {
            *outError = err;
        }
        return false;
    }

    file.reset();

    if (!MoveFileExW(tmpPath.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const DWORD err = GetLastError();
        DeleteFileW(tmpPath.c_str());
        if (outError) {
            *outError = err;
        }
        return false;
    }

    return true;
}

} // namespace cmonitor
