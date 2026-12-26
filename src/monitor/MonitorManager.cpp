#include "monitor/MonitorManager.hpp"

#include "common/Logger.hpp"
#include "common/Paths.hpp"
#include "common/StringUtils.hpp"
#include "monitor/Win32DisplayBackend.hpp"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <set>
#include <sstream>
#include <tuple>
#include <utility>

namespace cmonitor {
namespace {

constexpr UINT32 kTemporaryApplyFlags =
    SDC_APPLY | SDC_USE_SUPPLIED_DISPLAY_CONFIG | SDC_ALLOW_CHANGES;

constexpr char kSnapshotMagic[8] = {'C', 'M', 'S', 'N', 'A', 'P', '0', '1'};

struct SnapshotBinHeader {
    char magic[8];
    uint32_t pathCount;
    uint32_t modeCount;
    uint32_t pathStructSize;
    uint32_t modeStructSize;
};

struct SourceKey {
    LONG adapterHigh;
    DWORD adapterLow;
    UINT32 sourceId;

    bool operator<(const SourceKey& other) const noexcept {
        return std::tie(adapterHigh, adapterLow, sourceId) <
               std::tie(other.adapterHigh, other.adapterLow, other.sourceId);
    }
};

double computeRefreshRateHz(const DISPLAYCONFIG_PATH_INFO& path,
                            const std::vector<DISPLAYCONFIG_MODE_INFO>& modes) {
    const UINT32 targetIdx = path.targetInfo.modeInfoIdx;
    if (targetIdx != DISPLAYCONFIG_PATH_MODE_IDX_INVALID && targetIdx < modes.size()) {
        const auto& mode = modes[targetIdx];
        if (mode.infoType == DISPLAYCONFIG_MODE_INFO_TYPE_TARGET) {
            const auto& vSync = mode.targetMode.targetVideoSignalInfo.vSyncFreq;
            if (vSync.Denominator != 0 && vSync.Numerator != 0) {
                return static_cast<double>(vSync.Numerator) /
                       static_cast<double>(vSync.Denominator);
            }
        }
    }
    const auto& pathRate = path.targetInfo.refreshRate;
    if (pathRate.Denominator != 0 && pathRate.Numerator != 0) {
        return static_cast<double>(pathRate.Numerator) /
               static_cast<double>(pathRate.Denominator);
    }
    return 0.0;
}

bool parseOneBasedIndex(std::wstring_view selector, int& outIndex) {
    const std::wstring s = trim(selector);
    if (s.empty()) {
        return false;
    }
    for (wchar_t ch : s) {
        if (ch < L'0' || ch > L'9') {
            return false;
        }
    }
    try {
        const long value = std::stol(s);
        if (value <= 0) {
            return false;
        }
        outIndex = static_cast<int>(value);
        return true;
    } catch (...) {
        return false;
    }
}

std::wstring buildDevicePathFallback(const DISPLAYCONFIG_PATH_INFO& path,
                                     const std::wstring& gdiName) {
    std::wstring fallback = gdiName.empty() ? L"DISPLAY" : gdiName;
    fallback += L"#" + std::to_wstring(path.sourceInfo.id);
    fallback += L"#" + std::to_wstring(path.targetInfo.id);
    return fallback;
}

void stripUtf8Bom(std::string& text) {
    if (text.size() >= 3 &&
        static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB &&
        static_cast<unsigned char>(text[2]) == 0xBF) {
        text.erase(0, 3);
    }
}

bool parsePositionPair(std::wstring_view raw, LONG& outX, LONG& outY) {
    const size_t comma = raw.find(L',');
    if (comma == std::wstring_view::npos) {
        return false;
    }
    try {
        outX = static_cast<LONG>(std::stol(trim(raw.substr(0, comma))));
        outY = static_cast<LONG>(std::stol(trim(raw.substr(comma + 1))));
        return true;
    } catch (...) {
        return false;
    }
}

} // namespace

MonitorManager::MonitorManager(std::shared_ptr<IDisplayBackend> backend)
    : backend_(backend ? std::move(backend) : std::make_shared<Win32DisplayBackend>()) {}

bool MonitorManager::shiftAllSourcesAndNormalize(std::vector<DISPLAYCONFIG_MODE_INFO>& modes,
                                                 LONG dx,
                                                 LONG dy) {
    bool shiftedAny = false;
    for (auto& mode : modes) {
        if (mode.infoType == DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE) {
            mode.sourceMode.position.x -= dx;
            mode.sourceMode.position.y -= dy;
            shiftedAny = true;
        }
    }
    return shiftedAny;
}

MonitorOpResult MonitorManager::enumerateMonitors(std::vector<MonitorInfo>& outMonitors) const {
    outMonitors.clear();

    std::vector<DISPLAYCONFIG_PATH_INFO> paths;
    std::vector<DISPLAYCONFIG_MODE_INFO> modes;
    const LONG queryStatus = backend_->queryActiveDisplayConfig(paths, modes);
    if (queryStatus != ERROR_SUCCESS) {
        Logger::instance().logWin32Error(L"MonitorManager", L"QueryDisplayConfig",
                                         static_cast<DWORD>(queryStatus));
        return MonitorOpResult{
            false, queryStatus, false,
            L"QueryDisplayConfig failed: " + Logger::formatWin32Error(static_cast<DWORD>(queryStatus))
        };
    }

    std::set<SourceKey> seenSources;
    std::set<UINT32> seenSourceModeIndices;

    for (const auto& path : paths) {
        const SourceKey srcKey{path.sourceInfo.adapterId.HighPart,
                               path.sourceInfo.adapterId.LowPart,
                               path.sourceInfo.id};
        const UINT32 srcModeIdx = path.sourceInfo.modeInfoIdx;
        if (seenSources.count(srcKey) > 0) {
            continue;
        }
        if (srcModeIdx == DISPLAYCONFIG_PATH_MODE_IDX_INVALID || srcModeIdx >= modes.size()) {
            continue;
        }
        if (seenSourceModeIndices.count(srcModeIdx) > 0) {
            continue;
        }
        const auto& srcModeInfo = modes[srcModeIdx];
        if (srcModeInfo.infoType != DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE) {
            continue;
        }

        seenSources.insert(srcKey);
        seenSourceModeIndices.insert(srcModeIdx);

        DISPLAYCONFIG_TARGET_DEVICE_NAME targetName{};
        const LONG targetStatus = backend_->getTargetDeviceName(
            path.targetInfo.adapterId, path.targetInfo.id, targetName);
        if (targetStatus != ERROR_SUCCESS) {
            Logger::instance().logWin32Error(L"MonitorManager",
                L"DisplayConfigGetDeviceInfo(GET_TARGET_NAME)", static_cast<DWORD>(targetStatus));
        }

        DISPLAYCONFIG_SOURCE_DEVICE_NAME sourceName{};
        const LONG sourceStatus = backend_->getSourceDeviceName(
            path.sourceInfo.adapterId, path.sourceInfo.id, sourceName);
        if (sourceStatus != ERROR_SUCCESS) {
            Logger::instance().logWin32Error(L"MonitorManager",
                L"DisplayConfigGetDeviceInfo(GET_SOURCE_NAME)", static_cast<DWORD>(sourceStatus));
        }

        MonitorInfo info;
        info.index = static_cast<int>(outMonitors.size()) + 1;
        info.gdiDeviceName = (sourceStatus == ERROR_SUCCESS) ? sourceName.viewGdiDeviceName : L"";
        if (targetStatus == ERROR_SUCCESS && targetName.monitorDevicePath[0] != L'\0') {
            info.devicePath = targetName.monitorDevicePath;
        } else {
            info.devicePath = buildDevicePathFallback(path, info.gdiDeviceName);
        }
        if (targetStatus == ERROR_SUCCESS && targetName.monitorFriendlyDeviceName[0] != L'\0') {
            info.friendlyName = targetName.monitorFriendlyDeviceName;
        } else {
            info.friendlyName = info.gdiDeviceName.empty()
                ? (L"Display " + std::to_wstring(info.index))
                : info.gdiDeviceName;
        }

        info.width = srcModeInfo.sourceMode.width;
        info.height = srcModeInfo.sourceMode.height;
        info.refreshRateHz = computeRefreshRateHz(path, modes);
        info.posX = srcModeInfo.sourceMode.position.x;
        info.posY = srcModeInfo.sourceMode.position.y;
        info.isPrimary = (info.posX == 0 && info.posY == 0);
        info.adapterId = path.sourceInfo.adapterId;
        info.sourceId = path.sourceInfo.id;
        info.targetId = path.targetInfo.id;

        outMonitors.push_back(std::move(info));
    }

    if (outMonitors.empty()) {
        return MonitorOpResult{false, ERROR_DEVICE_NOT_CONNECTED, false, L"No active monitors found."};
    }

    return MonitorOpResult{true, ERROR_SUCCESS, false, L""};
}

MonitorOpResult MonitorManager::captureSnapshot(DisplaySnapshot& outSnapshot,
                                                const std::wstring& activeMonitorDevicePath) const {
    outSnapshot = DisplaySnapshot{};

    const LONG queryStatus = backend_->queryActiveDisplayConfig(outSnapshot.paths, outSnapshot.modes);
    if (queryStatus != ERROR_SUCCESS) {
        Logger::instance().logWin32Error(L"MonitorManager", L"QueryDisplayConfig",
                                         static_cast<DWORD>(queryStatus));
        return MonitorOpResult{
            false, queryStatus, false,
            L"QueryDisplayConfig failed: " + Logger::formatWin32Error(static_cast<DWORD>(queryStatus))
        };
    }

    std::vector<MonitorInfo> monitors;
    const auto enumRes = enumerateMonitors(monitors);
    if (!enumRes.ok) {
        return enumRes;
    }

    outSnapshot.activeMonitorDevicePath = activeMonitorDevicePath;
    for (const auto& m : monitors) {
        outSnapshot.originalPositions.push_back(SavedSourcePosition{m.devicePath, m.posX, m.posY});
        if (m.isPrimary) {
            outSnapshot.originalPrimaryDevicePath = m.devicePath;
        }
    }

    if (outSnapshot.originalPrimaryDevicePath.empty() && !monitors.empty()) {
        outSnapshot.originalPrimaryDevicePath = monitors.front().devicePath;
    }

    return MonitorOpResult{true, ERROR_SUCCESS, false, L""};
}

MonitorOpResult MonitorManager::setPrimaryMonitor(const std::wstring& monitorSelector,
                                                  DisplaySnapshot* outSnapshotBeforeSwitch) const {
    std::vector<MonitorInfo> monitors;
    const auto enumRes = enumerateMonitors(monitors);
    if (!enumRes.ok) {
        return enumRes;
    }

    const MonitorInfo* target = nullptr;
    int targetIndex = 0;
    if (parseOneBasedIndex(monitorSelector, targetIndex)) {
        for (const auto& m : monitors) {
            if (m.index == targetIndex) {
                target = &m;
                break;
            }
        }
    } else {
        const std::wstring loweredSelector = toLower(trim(monitorSelector));
        for (const auto& m : monitors) {
            if (toLower(m.devicePath) == loweredSelector) {
                target = &m;
                break;
            }
        }
    }

    if (!target) {
        return MonitorOpResult{
            false, ERROR_NOT_FOUND, false,
            L"Monitor not found: " + monitorSelector
        };
    }

    if (outSnapshotBeforeSwitch) {
        const auto snapRes = captureSnapshot(*outSnapshotBeforeSwitch, target->devicePath);
        if (!snapRes.ok) {
            return snapRes;
        }
    }

    if (target->isPrimary) {
        Logger::instance().log(LogLevel::Info, L"MonitorManager",
            L"Selected monitor is already primary: " + formatMonitorLabel(*target));
        return MonitorOpResult{true, ERROR_SUCCESS, false, L"Monitor is already primary."};
    }

    std::vector<DISPLAYCONFIG_PATH_INFO> paths;
    std::vector<DISPLAYCONFIG_MODE_INFO> modes;
    const LONG queryStatus = backend_->queryActiveDisplayConfig(paths, modes);
    if (queryStatus != ERROR_SUCCESS) {
        Logger::instance().logWin32Error(L"MonitorManager", L"QueryDisplayConfig",
                                         static_cast<DWORD>(queryStatus));
        return MonitorOpResult{
            false, queryStatus, false,
            L"QueryDisplayConfig failed: " + Logger::formatWin32Error(static_cast<DWORD>(queryStatus))
        };
    }

    LONG dx = 0;
    LONG dy = 0;
    bool foundMode = false;
    for (const auto& path : paths) {
        if (path.sourceInfo.adapterId.HighPart == target->adapterId.HighPart &&
            path.sourceInfo.adapterId.LowPart == target->adapterId.LowPart &&
            path.sourceInfo.id == target->sourceId &&
            path.sourceInfo.modeInfoIdx != DISPLAYCONFIG_PATH_MODE_IDX_INVALID &&
            path.sourceInfo.modeInfoIdx < modes.size()) {
            const auto& mode = modes[path.sourceInfo.modeInfoIdx];
            if (mode.infoType == DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE) {
                dx = mode.sourceMode.position.x;
                dy = mode.sourceMode.position.y;
                foundMode = true;
                break;
            }
        }
    }

    if (!foundMode) {
        return MonitorOpResult{
            false, ERROR_BAD_CONFIGURATION, false,
            L"Failed to locate source mode for target monitor."
        };
    }

    if (dx == 0 && dy == 0) {
        return MonitorOpResult{true, ERROR_SUCCESS, false, L"Monitor is already primary."};
    }

    shiftAllSourcesAndNormalize(modes, dx, dy);

    const LONG applyStatus = backend_->applyDisplayConfig(paths, modes, kTemporaryApplyFlags);
    if (applyStatus != ERROR_SUCCESS) {
        Logger::instance().logWin32Error(L"MonitorManager", L"SetDisplayConfig",
                                         static_cast<DWORD>(applyStatus));
        return MonitorOpResult{
            false, applyStatus, false,
            L"SetDisplayConfig failed: " + Logger::formatWin32Error(static_cast<DWORD>(applyStatus))
        };
    }

    Logger::instance().log(LogLevel::Info, L"MonitorManager",
        L"Switched primary monitor to " + formatMonitorLabel(*target));
    return MonitorOpResult{true, ERROR_SUCCESS, false, L"Primary monitor switched."};
}

MonitorOpResult MonitorManager::restoreSnapshot(const DisplaySnapshot& snapshot) const {
    if (snapshot.originalPrimaryDevicePath.empty()) {
        return MonitorOpResult{false, ERROR_INVALID_PARAMETER, false,
                               L"Snapshot does not contain originalPrimaryDevicePath."};
    }

    std::vector<MonitorInfo> currentMonitors;
    const auto enumRes = enumerateMonitors(currentMonitors);
    if (!enumRes.ok) {
        return enumRes;
    }

    bool topologyUnchanged = false;
    if (!snapshot.paths.empty() && !snapshot.modes.empty() &&
        !snapshot.originalPositions.empty() &&
        snapshot.originalPositions.size() == currentMonitors.size()) {
        std::set<std::wstring> savedSet;
        std::set<std::wstring> currentSet;
        for (const auto& pos : snapshot.originalPositions) {
            savedSet.insert(toLower(pos.devicePath));
        }
        for (const auto& m : currentMonitors) {
            currentSet.insert(toLower(m.devicePath));
        }
        topologyUnchanged = (savedSet == currentSet);
    }

    if (topologyUnchanged) {
        std::vector<DISPLAYCONFIG_PATH_INFO> pathsCopy = snapshot.paths;
        std::vector<DISPLAYCONFIG_MODE_INFO> modesCopy = snapshot.modes;
        const LONG applyStatus = backend_->applyDisplayConfig(pathsCopy, modesCopy, kTemporaryApplyFlags);
        if (applyStatus == ERROR_SUCCESS) {
            Logger::instance().log(LogLevel::Info, L"MonitorManager",
                L"Restored exact saved display snapshot.");
            return MonitorOpResult{true, ERROR_SUCCESS, false, L"Exact display configuration restored."};
        }
        Logger::instance().logWin32Error(L"MonitorManager",
            L"SetDisplayConfig(exact restore)", static_cast<DWORD>(applyStatus));
        Logger::instance().log(LogLevel::Warning, L"MonitorManager",
            L"Falling back to adaptive restore by originalPrimaryDevicePath.");
    }

    const std::wstring loweredOriginal = toLower(snapshot.originalPrimaryDevicePath);
    const MonitorInfo* originalMonitor = nullptr;
    for (const auto& m : currentMonitors) {
        if (toLower(m.devicePath) == loweredOriginal) {
            originalMonitor = &m;
            break;
        }
    }

    if (!originalMonitor) {
        Logger::instance().log(LogLevel::Warning, L"MonitorManager",
            L"Original primary monitor is no longer connected (" +
            snapshot.originalPrimaryDevicePath + L"); keeping current valid topology.");
        return MonitorOpResult{
            true, ERROR_SUCCESS, true,
            L"Original primary monitor is disconnected; kept current valid topology."
        };
    }

    if (originalMonitor->isPrimary) {
        Logger::instance().log(LogLevel::Info, L"MonitorManager",
            L"Original primary monitor is already at (0, 0).");
        return MonitorOpResult{true, ERROR_SUCCESS, false, L"Original primary monitor already active."};
    }

    std::vector<DISPLAYCONFIG_PATH_INFO> curPaths;
    std::vector<DISPLAYCONFIG_MODE_INFO> curModes;
    const LONG queryStatus = backend_->queryActiveDisplayConfig(curPaths, curModes);
    if (queryStatus != ERROR_SUCCESS) {
        Logger::instance().logWin32Error(L"MonitorManager", L"QueryDisplayConfig",
                                         static_cast<DWORD>(queryStatus));
        return MonitorOpResult{
            false, queryStatus, false,
            L"QueryDisplayConfig failed during restore."
        };
    }

    LONG ox = 0;
    LONG oy = 0;
    bool foundMode = false;
    for (const auto& path : curPaths) {
        if (path.sourceInfo.adapterId.HighPart == originalMonitor->adapterId.HighPart &&
            path.sourceInfo.adapterId.LowPart == originalMonitor->adapterId.LowPart &&
            path.sourceInfo.id == originalMonitor->sourceId &&
            path.sourceInfo.modeInfoIdx != DISPLAYCONFIG_PATH_MODE_IDX_INVALID &&
            path.sourceInfo.modeInfoIdx < curModes.size()) {
            const auto& mode = curModes[path.sourceInfo.modeInfoIdx];
            if (mode.infoType == DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE) {
                ox = mode.sourceMode.position.x;
                oy = mode.sourceMode.position.y;
                foundMode = true;
                break;
            }
        }
    }

    if (!foundMode) {
        return MonitorOpResult{false, ERROR_BAD_CONFIGURATION, false,
                               L"Failed to locate source mode for original primary monitor."};
    }

    shiftAllSourcesAndNormalize(curModes, ox, oy);

    const LONG applyStatus = backend_->applyDisplayConfig(curPaths, curModes, kTemporaryApplyFlags);
    if (applyStatus != ERROR_SUCCESS) {
        Logger::instance().logWin32Error(L"MonitorManager",
            L"SetDisplayConfig(adaptive restore)", static_cast<DWORD>(applyStatus));
        return MonitorOpResult{
            false, applyStatus, false,
            L"SetDisplayConfig failed during adaptive restore: " +
                Logger::formatWin32Error(static_cast<DWORD>(applyStatus))
        };
    }

    Logger::instance().log(LogLevel::Info, L"MonitorManager",
        L"Adaptively restored original primary monitor: " + originalMonitor->devicePath);
    return MonitorOpResult{true, ERROR_SUCCESS, false,
                           L"Original primary monitor restored (adaptive)."};
}

bool MonitorManager::saveSnapshotFiles(const DisplaySnapshot& snapshot,
                                       const std::filesystem::path& recoveryIniPath,
                                       const std::filesystem::path& snapshotBinPath) {
    std::wstring ini;
    ini += L"[Recovery]\r\n";
    ini += L"originalPrimaryDevicePath = " + snapshot.originalPrimaryDevicePath + L"\r\n";
    ini += L"activeMonitorDevicePath = " + snapshot.activeMonitorDevicePath + L"\r\n";
    ini += L"\r\n[OriginalPositions]\r\n";
    for (const auto& pos : snapshot.originalPositions) {
        ini += pos.devicePath + L" = " + std::to_wstring(pos.posX) + L"," +
               std::to_wstring(pos.posY) + L"\r\n";
    }

    const std::string iniUtf8 = wideToUtf8(ini);
    DWORD err = ERROR_SUCCESS;
    if (!atomicWriteFile(recoveryIniPath, iniUtf8.data(), iniUtf8.size(), &err)) {
        Logger::instance().logWin32Error(L"MonitorManager", L"atomicWriteFile(recovery.ini)", err);
        return false;
    }

    SnapshotBinHeader header{};
    std::memcpy(header.magic, kSnapshotMagic, sizeof(kSnapshotMagic));
    header.pathCount = static_cast<uint32_t>(snapshot.paths.size());
    header.modeCount = static_cast<uint32_t>(snapshot.modes.size());
    header.pathStructSize = static_cast<uint32_t>(sizeof(DISPLAYCONFIG_PATH_INFO));
    header.modeStructSize = static_cast<uint32_t>(sizeof(DISPLAYCONFIG_MODE_INFO));

    const size_t pathsBytes = snapshot.paths.size() * sizeof(DISPLAYCONFIG_PATH_INFO);
    const size_t modesBytes = snapshot.modes.size() * sizeof(DISPLAYCONFIG_MODE_INFO);
    std::vector<unsigned char> bin(sizeof(header) + pathsBytes + modesBytes);

    std::memcpy(bin.data(), &header, sizeof(header));
    if (pathsBytes > 0) {
        std::memcpy(bin.data() + sizeof(header), snapshot.paths.data(), pathsBytes);
    }
    if (modesBytes > 0) {
        std::memcpy(bin.data() + sizeof(header) + pathsBytes, snapshot.modes.data(), modesBytes);
    }

    if (!atomicWriteFile(snapshotBinPath, bin.data(), bin.size(), &err)) {
        Logger::instance().logWin32Error(L"MonitorManager", L"atomicWriteFile(snapshot.bin)", err);
        return false;
    }
    return true;
}

bool MonitorManager::loadSnapshotFiles(const std::filesystem::path& recoveryIniPath,
                                       const std::filesystem::path& snapshotBinPath,
                                       DisplaySnapshot& outSnapshot) {
    outSnapshot = DisplaySnapshot{};

    std::ifstream iniFile(recoveryIniPath, std::ios::binary);
    if (!iniFile.is_open()) {
        return false;
    }

    std::ostringstream buffer;
    buffer << iniFile.rdbuf();
    std::string rawUtf8 = buffer.str();
    stripUtf8Bom(rawUtf8);

    std::wistringstream lines(utf8ToWide(rawUtf8));
    std::wstring line;
    std::wstring section;

    while (std::getline(lines, line)) {
        const std::wstring trimmedLine = trim(line);
        if (trimmedLine.empty() || trimmedLine.front() == L';' || trimmedLine.front() == L'#') {
            continue;
        }
        if (trimmedLine.front() == L'[' && trimmedLine.back() == L']') {
            section = toLower(trim(trimmedLine.substr(1, trimmedLine.size() - 2)));
            continue;
        }
        const size_t eq = trimmedLine.find(L'=');
        if (eq == std::wstring::npos) {
            continue;
        }
        const std::wstring key = trim(trimmedLine.substr(0, eq));
        const std::wstring val = trim(trimmedLine.substr(eq + 1));

        if (section == L"recovery") {
            const std::wstring lowerKey = toLower(key);
            if (lowerKey == L"originalprimarydevicepath") {
                outSnapshot.originalPrimaryDevicePath = val;
            } else if (lowerKey == L"activemonitordevicepath") {
                outSnapshot.activeMonitorDevicePath = val;
            }
        } else if (section == L"originalpositions") {
            LONG px = 0;
            LONG py = 0;
            if (!key.empty() && parsePositionPair(val, px, py)) {
                outSnapshot.originalPositions.push_back(SavedSourcePosition{key, px, py});
            }
        }
    }

    if (outSnapshot.originalPrimaryDevicePath.empty()) {
        Logger::instance().log(LogLevel::Warning, L"MonitorManager",
            L"recovery.ini is missing originalPrimaryDevicePath.");
        return false;
    }

    // Load exact CCD snapshot from snapshot.bin if valid; otherwise keep empty
    // so restoreSnapshot seamlessly falls back to adaptive restore.
    std::ifstream binFile(snapshotBinPath, std::ios::binary | std::ios::ate);
    if (!binFile.is_open()) {
        Logger::instance().log(LogLevel::Warning, L"MonitorManager",
            L"snapshot.bin not found; will use adaptive restore from recovery.ini.");
        return true;
    }

    const std::streamsize fileSize = binFile.tellg();
    if (fileSize < static_cast<std::streamsize>(sizeof(SnapshotBinHeader))) {
        Logger::instance().log(LogLevel::Warning, L"MonitorManager",
            L"snapshot.bin is truncated; falling back to adaptive restore.");
        return true;
    }

    binFile.seekg(0, std::ios::beg);
    SnapshotBinHeader header{};
    if (!binFile.read(reinterpret_cast<char*>(&header), sizeof(header))) {
        Logger::instance().log(LogLevel::Warning, L"MonitorManager",
            L"Failed to read snapshot.bin header; falling back to adaptive restore.");
        return true;
    }

    if (std::memcmp(header.magic, kSnapshotMagic, sizeof(kSnapshotMagic)) != 0 ||
        header.pathStructSize != sizeof(DISPLAYCONFIG_PATH_INFO) ||
        header.modeStructSize != sizeof(DISPLAYCONFIG_MODE_INFO)) {
        Logger::instance().log(LogLevel::Warning, L"MonitorManager",
            L"snapshot.bin header mismatch; falling back to adaptive restore.");
        return true;
    }

    const uint64_t expectedBytes =
        static_cast<uint64_t>(sizeof(SnapshotBinHeader)) +
        static_cast<uint64_t>(header.pathCount) * sizeof(DISPLAYCONFIG_PATH_INFO) +
        static_cast<uint64_t>(header.modeCount) * sizeof(DISPLAYCONFIG_MODE_INFO);
    if (expectedBytes != static_cast<uint64_t>(fileSize)) {
        Logger::instance().log(LogLevel::Warning, L"MonitorManager",
            L"snapshot.bin size mismatch (corrupted); falling back to adaptive restore.");
        return true;
    }

    std::vector<DISPLAYCONFIG_PATH_INFO> paths(header.pathCount);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(header.modeCount);
    if (header.pathCount > 0 &&
        !binFile.read(reinterpret_cast<char*>(paths.data()),
                      static_cast<std::streamsize>(header.pathCount * sizeof(DISPLAYCONFIG_PATH_INFO)))) {
        Logger::instance().log(LogLevel::Warning, L"MonitorManager",
            L"Failed to read snapshot.bin paths; falling back to adaptive restore.");
        return true;
    }
    if (header.modeCount > 0 &&
        !binFile.read(reinterpret_cast<char*>(modes.data()),
                      static_cast<std::streamsize>(header.modeCount * sizeof(DISPLAYCONFIG_MODE_INFO)))) {
        Logger::instance().log(LogLevel::Warning, L"MonitorManager",
            L"Failed to read snapshot.bin modes; falling back to adaptive restore.");
        return true;
    }

    outSnapshot.paths = std::move(paths);
    outSnapshot.modes = std::move(modes);
    return true;
}

void MonitorManager::removeSnapshotFiles(const std::filesystem::path& recoveryIniPath,
                                         const std::filesystem::path& snapshotBinPath) {
    std::error_code ec;
    std::filesystem::remove(recoveryIniPath, ec);
    std::filesystem::remove(snapshotBinPath, ec);
}

} // namespace cmonitor
