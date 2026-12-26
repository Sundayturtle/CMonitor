#pragma once

#include "process/ProcessTypes.hpp"

#include <filesystem>
#include <string>

namespace cmonitor {

bool resolveShortcut(const std::filesystem::path& lnkPath,
                     ResolvedTarget& outTarget,
                     std::wstring* outError = nullptr);

} // namespace cmonitor
