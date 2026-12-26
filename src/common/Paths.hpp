#pragma once

#include <windows.h>

#include <cstddef>
#include <filesystem>
#include <string>

namespace cmonitor {

std::filesystem::path getExecutableDir();
std::filesystem::path getAppDataDir();

std::filesystem::path resolveConfigPathForDir(const std::filesystem::path& exeDir,
                                              const std::filesystem::path& appDataDir);

std::filesystem::path resolveCustomTrayIconPath(const std::wstring& configuredPath,
                                                const std::filesystem::path& exeDir,
                                                const std::filesystem::path& appDataDir);

std::filesystem::path getDefaultConfigPath();
std::filesystem::path getDefaultLogPath();
std::filesystem::path getDefaultRecoveryIniPath();
std::filesystem::path getDefaultSnapshotBinPath();

bool atomicWriteFile(const std::filesystem::path& path,
                     const void* data,
                     size_t size,
                     DWORD* outError = nullptr);

} // namespace cmonitor
