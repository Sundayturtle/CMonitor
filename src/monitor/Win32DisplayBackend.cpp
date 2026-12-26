#include "monitor/Win32DisplayBackend.hpp"

namespace cmonitor {

LONG Win32DisplayBackend::queryActiveDisplayConfig(
    std::vector<DISPLAYCONFIG_PATH_INFO>& paths,
    std::vector<DISPLAYCONFIG_MODE_INFO>& modes) const {
    constexpr int kMaxAttempts = 8;
    for (int attempt = 0; attempt < kMaxAttempts; ++attempt) {
        UINT32 pathCount = 0;
        UINT32 modeCount = 0;
        LONG status = GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount);
        if (status != ERROR_SUCCESS) {
            return status;
        }
        paths.assign(pathCount, DISPLAYCONFIG_PATH_INFO{});
        modes.assign(modeCount, DISPLAYCONFIG_MODE_INFO{});

        status = QueryDisplayConfig(
            QDC_ONLY_ACTIVE_PATHS,
            &pathCount,
            paths.data(),
            &modeCount,
            modes.data(),
            nullptr);
        if (status == ERROR_SUCCESS) {
            paths.resize(pathCount);
            modes.resize(modeCount);
            return ERROR_SUCCESS;
        }
        if (status != ERROR_INSUFFICIENT_BUFFER) {
            paths.clear();
            modes.clear();
            return status;
        }
    }
    paths.clear();
    modes.clear();
    return ERROR_INSUFFICIENT_BUFFER;
}

LONG Win32DisplayBackend::getTargetDeviceName(
    LUID adapterId,
    UINT32 targetId,
    DISPLAYCONFIG_TARGET_DEVICE_NAME& outName) const {
    outName = DISPLAYCONFIG_TARGET_DEVICE_NAME{};
    outName.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME;
    outName.header.size = sizeof(outName);
    outName.header.adapterId = adapterId;
    outName.header.id = targetId;
    return DisplayConfigGetDeviceInfo(&outName.header);
}

LONG Win32DisplayBackend::getSourceDeviceName(
    LUID adapterId,
    UINT32 sourceId,
    DISPLAYCONFIG_SOURCE_DEVICE_NAME& outName) const {
    outName = DISPLAYCONFIG_SOURCE_DEVICE_NAME{};
    outName.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
    outName.header.size = sizeof(outName);
    outName.header.adapterId = adapterId;
    outName.header.id = sourceId;
    return DisplayConfigGetDeviceInfo(&outName.header);
}

LONG Win32DisplayBackend::applyDisplayConfig(
    std::vector<DISPLAYCONFIG_PATH_INFO>& paths,
    std::vector<DISPLAYCONFIG_MODE_INFO>& modes,
    UINT32 flags) const {
    return SetDisplayConfig(
        static_cast<UINT32>(paths.size()),
        paths.empty() ? nullptr : paths.data(),
        static_cast<UINT32>(modes.size()),
        modes.empty() ? nullptr : modes.data(),
        flags);
}

} // namespace cmonitor
