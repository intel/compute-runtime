/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/device/device.h"
#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/source/os_interface/linux/drm_neo.h"
#include "shared/source/os_interface/linux/pci_path.h"
#include "shared/source/os_interface/os_interface.h"

#include "level_zero/api/opencl/source/cl_device/leo_cl_device.h"
#include "level_zero/api/opencl/source/platform/leo_platform.h"
#include "level_zero/api/opencl/source/sharings/va/leo_va_device.h"

#include <va/va_backend.h>

namespace NEO {
namespace LEO {

namespace {
constexpr int vaDisplayContextMagic = 0x56414430;
} // namespace

ClDevice *VADevice::getRootDeviceFromVaDisplay(Platform *pPlatform, VADisplay vaDisplay) {
    const auto pDisplayContext = reinterpret_cast<VADisplayContextP>(vaDisplay);
    UNRECOVERABLE_IF(pDisplayContext->vadpy_magic != vaDisplayContextMagic);
    const int deviceFd = *static_cast<int *>(pDisplayContext->pDriverContext->drm_state);

    UNRECOVERABLE_IF(deviceFd < 0);

    const auto devicePath = NEO::getPciPath(deviceFd);
    if (devicePath == std::nullopt) {
        return nullptr;
    }

    for (const auto &device : pPlatform->getDevices()) {
        auto *drm = device->getDevice().getRootDeviceEnvironment().osInterface->getDriverModel()->as<Drm>();
        if (devicePath == drm->getPciPath()) {
            return device.get();
        }
    }
    return nullptr;
}
} // namespace LEO
} // namespace NEO
