/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/api/opencl/source/platform/leo_platform.h"

#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/helpers/get_info.h"
#include "shared/source/helpers/hw_info.h"
#include "shared/source/pin/pin.h"

#include "level_zero/api/opencl/source/cl_device/leo_cl_device.h"
#include "level_zero/api/opencl/source/helpers/leo_get_info_status_mapper.h"
#include "level_zero/api/opencl/source/sharings/leo_sharing_factory.h"
#include "level_zero/core/source/device/device.h"
#include "level_zero/core/source/driver/driver_handle.h"

#include <string_view>

namespace NEO {
namespace LEO {

std::vector<std::unique_ptr<Platform>> *platformsImpl = nullptr;

bool platformsInitAttempted = false;

namespace {
constexpr std::string_view platformVersion = "OpenCL 3.1 ";
constexpr std::string_view platformIcdSuffixKhr = "INTEL";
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
    const void *src = nullptr;
    size_t srcSize = GetInfo::invalidSourceSize;
    uint64_t hostTimerResolution = 0;

    const auto setString = [&](std::string_view value) {
        src = value.data();
        srcSize = value.size() + 1;
    };
    const auto setValue = [&](const auto &value) {
        src = &value;
        srcSize = sizeof(value);
    };

    switch (paramName) {
    case CL_PLATFORM_HOST_TIMER_RESOLUTION:
        hostTimerResolution = static_cast<uint64_t>(device.getPlatformHostTimerResolution());
        setValue(hostTimerResolution);
        break;
    case CL_PLATFORM_NUMERIC_VERSION:
        setValue(deviceInfo.numericClVersion);
        break;
    case CL_PLATFORM_EXTENSIONS_WITH_VERSION: {
        const auto &extensionsWithVersion = device.getExtensionsWithVersion();
        src = extensionsWithVersion.data();
        srcSize = extensionsWithVersion.size() * sizeof(cl_name_version);
        break;
    }
    case CL_PLATFORM_PROFILE:
        setString(deviceInfo.profile);
        break;
    case CL_PLATFORM_VERSION:
        setString(platformVersion);
        break;
    case CL_PLATFORM_NAME:
        setString(this->name);
        break;
    case CL_PLATFORM_VENDOR:
        setString(deviceInfo.vendor);
        break;
    case CL_PLATFORM_EXTENSIONS:
        setString(deviceInfo.deviceExtensions);
        break;
    case CL_PLATFORM_ICD_SUFFIX_KHR:
        setString(platformIcdSuffixKhr);
        break;
    case CL_PLATFORM_EXTERNAL_MEMORY_IMPORT_HANDLE_TYPES_KHR:
        setValue(deviceInfo.externalMemorySharing);
        break;
    case CL_PLATFORM_UNLOADABLE_KHR:
        setValue(platformUnloadable);
        break;
    case CL_PLATFORM_L0_DRIVER_HANDLE_INTEL:
        setValue(this->driverHandle);
        break;
    default:
        break;
    }

    const auto getInfoStatus = GetInfo::getInfo(paramValue, paramValueSize, src, srcSize);
    GetInfo::setParamValueReturnSize(paramValueSizeRet, srcSize, getInfoStatus);
    return changeGetInfoStatusToCLResultType(getInfoStatus);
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

} // namespace LEO
} // namespace NEO
