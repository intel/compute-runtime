/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/source/helpers/driver_model_type.h"
#include "shared/source/os_interface/os_interface.h"

#include "opencl/source/cl_device/cl_device.h"

namespace NEO {

void ClDevice::initializeOsSpecificCaps() {
    if (debugManager.flags.ClKhrExternalMemoryExtension.get()) {
        deviceInfo.externalMemorySharing = CL_EXTERNAL_MEMORY_HANDLE_DMA_BUF_KHR;
    }

    if (debugManager.flags.ClIntelExternalMemoryExportExtension.get()) {
        auto osInterface = getRootDeviceEnvironment().osInterface.get();
        if ((osInterface != nullptr) && (osInterface->getDriverModel() != nullptr) &&
            (osInterface->getDriverModel()->getDriverModelType() == DriverModelType::drm)) {
            deviceInfo.externalMemoryExportHandleTypes = {CL_EXTERNAL_MEMORY_HANDLE_DMA_BUF_KHR};
            deviceExtensions += "cl_intel_external_memory_export cl_intel_external_memory_export_dma_buf ";
        }
    }
}

} // namespace NEO
