/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/api/opencl/source/platform/leo_platform.h"

#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/helpers/debug_helpers.h"
#include "shared/source/helpers/hw_info.h"
#include "shared/source/memory_manager/unified_memory_manager.h"
#include "shared/source/pin/pin.h"

#include "level_zero/api/opencl/source/cl_device/leo_cl_device.h"
#include "level_zero/api/opencl/source/helpers/leo_info_writer.h"
#include "level_zero/api/opencl/source/sharings/leo_sharing_factory.h"
#include "level_zero/core/source/device/device.h"
#include "level_zero/core/source/driver/driver_handle.h"

namespace NEO {
namespace LEO {

std::vector<std::unique_ptr<Platform>> *platformsImpl = nullptr;

bool platformsInitAttempted = false;

namespace {
constexpr const char *platformVersion = "OpenCL 3.1 ";
constexpr const char *platformIcdSuffixKhr = "INTEL";
constexpr cl_bool platformUnloadable = CL_TRUE;
} // namespace

Platform::Platform(ze_driver_handle_t driverHandle) : driverHandle(driverHandle) {
    const auto &deviceHandles = L0::DriverHandle::fromHandle(driverHandle)->devicesToExpose;
    this->clDevices.reserve(deviceHandles.size());
    for (auto deviceHandle : deviceHandles) {
        this->clDevices.push_back(std::make_unique<ClDevice>(this, deviceHandle));
    }

    const auto &capabilityTable = this->clDevices[0]->getHardwareInfo().capabilityTable;
    if (capabilityTable.preferredPlatformName != nullptr) {
        this->name = capabilityTable.preferredPlatformName;
    } else {
        this->name += capabilityTable.isIntegratedDevice ? " (integrated)" : " (discrete)";
    }

    if (auto overrideName = debugManager.flags.OverridePlatformName.get(); overrideName != "unk") {
        this->name = std::move(overrideName);
    }

    sharingFactory.fillGlobalDispatchTable();
}

Platform::~Platform() {
    this->asyncEventsHandler->closeThread();
}

cl_int Platform::getInfo(cl_platform_info paramName,
                         size_t paramValueSize,
                         void *paramValue,
                         size_t *paramValueSizeRet) {
    auto &device = *this->clDevices[0];
    const auto &deviceInfo = device.getDeviceInfo();
    const InfoWriter infoWriter(paramValue, paramValueSize, paramValueSizeRet);

    switch (paramName) {
    case CL_PLATFORM_HOST_TIMER_RESOLUTION:
        return infoWriter.writeValue(static_cast<uint64_t>(device.getPlatformHostTimerResolution()));
    case CL_PLATFORM_NUMERIC_VERSION:
        return infoWriter.writeValue(deviceInfo.numericClVersion);
    case CL_PLATFORM_EXTENSIONS_WITH_VERSION: {
        const auto &extensionsWithVersion = device.getExtensionsWithVersion();
        return infoWriter.writeBytes(extensionsWithVersion.data(), extensionsWithVersion.size() * sizeof(cl_name_version));
    }
    case CL_PLATFORM_PROFILE:
        return infoWriter.writeString(deviceInfo.profile);
    case CL_PLATFORM_VERSION:
        return infoWriter.writeString(platformVersion);
    case CL_PLATFORM_NAME:
        return infoWriter.writeString(this->name);
    case CL_PLATFORM_VENDOR:
        return infoWriter.writeString(deviceInfo.vendor);
    case CL_PLATFORM_EXTENSIONS:
        return infoWriter.writeString(deviceInfo.deviceExtensions);
    case CL_PLATFORM_ICD_SUFFIX_KHR:
        return infoWriter.writeString(platformIcdSuffixKhr);
    case CL_PLATFORM_EXTERNAL_MEMORY_IMPORT_HANDLE_TYPES_KHR:
        return infoWriter.writeValue(deviceInfo.externalMemorySharing);
    case CL_PLATFORM_UNLOADABLE_KHR:
        return infoWriter.writeValue(platformUnloadable);
    case CL_PLATFORM_L0_DRIVER_HANDLE_INTEL:
        return infoWriter.writeValue(this->driverHandle);
    default:
        return CL_INVALID_VALUE;
    }
}

bool isLeoExposedDriver(ze_driver_handle_t driverHandle) {
    if (debugManager.flags.EnableLEO.get() == 1) {
        return true;
    }

    auto *driver = L0::DriverHandle::fromHandle(driverHandle);
    if (driver == nullptr || driver->devices.empty()) {
        return false;
    }
    return driver->devices[0]->getHwInfo().caps.leoSupported;
}

void Platform::tryNotifyGtpinInit() {
    std::call_once(this->gtpinInitOnce, []() {
        if (debugManager.flags.ZET_ENABLE_PROGRAM_INSTRUMENTATION.get()) {
            PinContext::init("OpenGTPinOCL");
        }
    });
}

void Platform::incActiveContextCount() {
    std::lock_guard<std::mutex> lock(this->activeContextCountMutex);
    ++this->activeContextCount;
}

void Platform::decActiveContextCount() {
    std::lock_guard<std::mutex> lock(this->activeContextCountMutex);
    DEBUG_BREAK_IF(this->activeContextCount == 0u);
    --this->activeContextCount;
    if (this->activeContextCount == 0u) {
        L0::DriverHandle::fromHandle(this->driverHandle)->getSvmAllocsManager()->trimUSMAllocCaches();
    }
}

} // namespace LEO
} // namespace NEO
