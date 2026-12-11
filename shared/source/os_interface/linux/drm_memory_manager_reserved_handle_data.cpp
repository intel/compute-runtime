/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/os_interface/linux/drm_fabric.h"
#include "shared/source/os_interface/linux/drm_memory_manager.h"
#include "shared/source/os_interface/linux/drm_neo.h"

namespace NEO {

int DrmMemoryManager::obtainReservedHandleData(int fd, uint32_t boHandle, uint32_t rootDeviceindex, void *reservedHandleData) {
    auto &drm = getDrm(rootDeviceindex);
    return drm.getDrmFabric()->exportHandle(fd, boHandle, reservedHandleData);
}

void DrmMemoryManager::closeInternalHandleWithReservedData(uint64_t &handle, uint32_t handleId, GraphicsAllocation *graphicsAllocation, void *reservedHandleData) {
    closeInternalHandle(handle, handleId, graphicsAllocation);
    if (reservedHandleData && graphicsAllocation) {
        auto &drm = getDrm(graphicsAllocation->getRootDeviceIndex());
        int ret = drm.getDrmFabric()->handleClose(reservedHandleData);
        PRINT_STRING(debugManager.flags.PrintDebugMessages.get(), stderr, "handleClose for reservedHandleData returned %d\n", ret);
        DEBUG_BREAK_IF(ret != 0);
    }
}

bool DrmMemoryManager::isReservedHandleDataExportUnsupported(uint32_t rootDeviceIndex) const {
    return !getDrm(rootDeviceIndex).getDrmFabric()->isAvailable();
}

bool DrmMemoryManager::isRemoteReadAllowedForReservedHandleData(const void *reservedHandleData, uint32_t rootDeviceIndex) {
    return getDrm(rootDeviceIndex).getDrmFabric()->isRemoteReadAllowed(reservedHandleData);
}

bool DrmMemoryManager::isReservedHandleDataExporterRemote(const void *reservedHandleData, uint32_t rootDeviceIndex) {
    return getDrm(rootDeviceIndex).getDrmFabric()->isExporterRemote(reservedHandleData);
}

int DrmMemoryManager::getImportHandleFromReservedHandleData(void *reservedHandleData, uint32_t rootDeviceIndex) {
    if (!reservedHandleData) {
        return -1;
    }

    auto &drm = getDrm(rootDeviceIndex);
    int32_t dmabufFd = -1;
    int ret = drm.getDrmFabric()->handleToFd(reservedHandleData, dmabufFd);

    if (ret != 0) {
        return ret;
    }

    return dmabufFd;
}

} // namespace NEO
