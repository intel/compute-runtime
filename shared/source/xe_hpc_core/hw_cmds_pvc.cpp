/*
 * Copyright (C) 2023-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/xe_hpc_core/hw_cmds_pvc.h"

#include "shared/source/xe_hpc_core/pvc/device_ids_configs_pvc.h"

#include <algorithm>
#include <span>

namespace NEO {

bool PVC::isXl(const HardwareInfo &hwInfo) {
    auto it = std::find(pvcXlDeviceIds.begin(), pvcXlDeviceIds.end(), hwInfo.platform.usDeviceID);
    return it != pvcXlDeviceIds.end();
}

bool PVC::isXt(const HardwareInfo &hwInfo) {
    auto it = std::find(pvcXtDeviceIds.begin(), pvcXtDeviceIds.end(), hwInfo.platform.usDeviceID);
    return it != pvcXtDeviceIds.end();
}

bool PVC::isXtVg(const HardwareInfo &hwInfo) {
    auto it = std::find(pvcXtVgDeviceIds.begin(), pvcXtVgDeviceIds.end(), hwInfo.platform.usDeviceID);
    return it != pvcXtVgDeviceIds.end();
}

uint32_t PVC::getNumActiveHbmStacksPerTile(const HardwareInfo &hwInfo) {
    auto containsDeviceId = [deviceId = hwInfo.platform.usDeviceID](std::span<const unsigned short> deviceIds) {
        return std::find(deviceIds.begin(), deviceIds.end(), deviceId) != deviceIds.end();
    };
    if (containsDeviceId(pvcXtFourHbmStacksPerTileDeviceIds)) {
        return 4u;
    }
    if (containsDeviceId(pvcXtThreeHbmStacksPerTileDeviceIds)) {
        return 3u;
    }
    return 0u;
}

} // namespace NEO
