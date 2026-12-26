#pragma once

#include "monitor/DisplayBackend.hpp"

namespace cmonitor {

class Win32DisplayBackend final : public IDisplayBackend {
public:
    LONG queryActiveDisplayConfig(
        std::vector<DISPLAYCONFIG_PATH_INFO>& paths,
        std::vector<DISPLAYCONFIG_MODE_INFO>& modes) const override;

    LONG getTargetDeviceName(
        LUID adapterId,
        UINT32 targetId,
        DISPLAYCONFIG_TARGET_DEVICE_NAME& outName) const override;

    LONG getSourceDeviceName(
        LUID adapterId,
        UINT32 sourceId,
        DISPLAYCONFIG_SOURCE_DEVICE_NAME& outName) const override;

    LONG applyDisplayConfig(
        std::vector<DISPLAYCONFIG_PATH_INFO>& paths,
        std::vector<DISPLAYCONFIG_MODE_INFO>& modes,
        UINT32 flags) const override;
};

} // namespace cmonitor
