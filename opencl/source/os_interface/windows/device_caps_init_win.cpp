/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#if defined(_WIN32)

#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/device/device.h"
#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/source/helpers/driver_model_type.h"
#include "shared/source/os_interface/os_interface.h"

#include "opencl/source/cl_device/cl_device.h"
#include "opencl/source/sharings/d3d/cl_d3d_api.h"

#include "CL/cl_ext.h"
#include "CL/cl_gl.h"

namespace NEO {

void ClDevice::initializeOsSpecificCaps() {
    if (debugManager.flags.ClKhrExternalMemoryExtension.get()) {
        deviceInfo.externalMemorySharing = CL_EXTERNAL_MEMORY_HANDLE_OPAQUE_WIN32_KHR;
    }

    if (debugManager.flags.ClIntelExternalMemoryExportExtension.get()) {
        auto osInterface = getRootDeviceEnvironment().osInterface.get();
        if ((osInterface != nullptr) && (osInterface->getDriverModel() != nullptr) &&
            (osInterface->getDriverModel()->getDriverModelType() == DriverModelType::wddm)) {
            deviceInfo.externalMemoryExportHandleTypes = {CL_EXTERNAL_MEMORY_HANDLE_OPAQUE_WIN32_KHR};
            deviceExtensions += "cl_intel_external_memory_export cl_intel_external_memory_export_win32 ";
        }
    }

    deviceExtensions += "cl_intel_simultaneous_sharing ";

    simultaneousInterops = {CL_GL_CONTEXT_KHR,
                            CL_WGL_HDC_KHR,
                            CL_CONTEXT_ADAPTER_D3D9_KHR,
                            CL_CONTEXT_D3D9_DEVICE_INTEL,
                            CL_CONTEXT_ADAPTER_D3D9EX_KHR,
                            CL_CONTEXT_D3D9EX_DEVICE_INTEL,
                            CL_CONTEXT_ADAPTER_DXVA_KHR,
                            CL_CONTEXT_DXVA_DEVICE_INTEL,
                            CL_CONTEXT_D3D10_DEVICE_KHR,
                            CL_CONTEXT_D3D11_DEVICE_KHR,
                            0};
}

} // namespace NEO

#endif
