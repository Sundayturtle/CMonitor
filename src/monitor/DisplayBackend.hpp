#pragma once

#include <windows.h>

#include <vector>

namespace cmonitor {

class IDisplayBackend {
public:
    virtual ~IDisplayBackend() = default;

    virtual LONG queryActiveDisplayConfig(
        std::vector<DISPLAYCONFIG_PATH_INFO>& paths,
        std::vector<DISPLAYCONFIG_MODE_INFO>& modes) const = 0;

    virtual LONG getTargetDeviceName(
        LUID adapterId,
        UINT32 targetId,
        DISPLAYCONFIG_TARGET_DEVICE_NAME& outName) const = 0;

    virtual LONG getSourceDeviceName(
        LUID adapterId,
        UINT32 sourceId,
        DISPLAYCONFIG_SOURCE_DEVICE_NAME& outName) const = 0;

    virtual LONG applyDisplayConfig(
        std::vector<DISPLAYCONFIG_PATH_INFO>& paths,
        std::vector<DISPLAYCONFIG_MODE_INFO>& modes,
        UINT32 flags) const = 0;
};

} // namespace cmonitor
