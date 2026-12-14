/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/api/opencl/source/api/leo_additional_extensions.h"
#include "level_zero/api/opencl/source/api/leo_api.h"
#include "level_zero/api/opencl/source/cl_device/leo_cl_device.h"
#include "level_zero/api/opencl/source/command_buffer/leo_command_buffer.h"
#include "level_zero/api/opencl/source/helpers/l0_to_cl_return_types_mapper.h"
#include "level_zero/api/opencl/source/helpers/leo_base_object.h"
#include "level_zero/api/opencl/source/helpers/leo_cl_validators.h"
#include "level_zero/api/opencl/source/l0_dispatch/leo_l0_dispatch.h"
#include "level_zero/api/opencl/source/platform/leo_platform.h"
#include "level_zero/api/opencl/source/sharings/leo_sharing_factory.h"
#include "level_zero/api/opencl/source/tracing/leo_tracing_api.h"
#include "level_zero/api/opencl/source/tracing/leo_tracing_notify.h"
#include "level_zero/core/source/driver/driver.h"
#include <level_zero/ze_api.h>

#include "CL/cl.h"

#include <algorithm>
#include <array>
#include <string_view>
#include <utility>

namespace NEO {
namespace LEO {

namespace {

using ExtensionFunction = std::pair<std::string_view, void *>;

#define EXTENSION_FUNCTION(name) \
    ExtensionFunction { #name, reinterpret_cast<void *>(name) }

template <size_t tableSize>
void *findExtensionFunction(const std::array<ExtensionFunction, tableSize> &table, std::string_view name) {
    const auto entry = std::find_if(table.begin(), table.end(), [name](const ExtensionFunction &function) { return function.first == name; });
    return entry != table.end() ? entry->second : nullptr;
}

const auto commonExtensionFunctions = std::to_array<ExtensionFunction>({
    EXTENSION_FUNCTION(clIcdGetPlatformIDsKHR),
    EXTENSION_FUNCTION(clCreatePerfCountersCommandQueueINTEL),
    EXTENSION_FUNCTION(clSetPerformanceConfigurationINTEL),
    EXTENSION_FUNCTION(clCreateAcceleratorINTEL),
    EXTENSION_FUNCTION(clGetAcceleratorInfoINTEL),
    EXTENSION_FUNCTION(clRetainAcceleratorINTEL),
    EXTENSION_FUNCTION(clReleaseAcceleratorINTEL),
    EXTENSION_FUNCTION(clCreateBufferWithPropertiesINTEL),
    EXTENSION_FUNCTION(clCreateImageWithPropertiesINTEL),
    EXTENSION_FUNCTION(clAddCommentINTEL),
    EXTENSION_FUNCTION(clEnqueueVerifyMemoryINTEL),
    EXTENSION_FUNCTION(clCreateTracingHandleINTEL),
    EXTENSION_FUNCTION(clSetTracingPointINTEL),
    EXTENSION_FUNCTION(clDestroyTracingHandleINTEL),
    EXTENSION_FUNCTION(clEnableTracingINTEL),
    EXTENSION_FUNCTION(clDisableTracingINTEL),
    EXTENSION_FUNCTION(clGetTracingStateINTEL),
    EXTENSION_FUNCTION(clHostMemAllocINTEL),
    EXTENSION_FUNCTION(clDeviceMemAllocINTEL),
    EXTENSION_FUNCTION(clSharedMemAllocINTEL),
    EXTENSION_FUNCTION(clMemFreeINTEL),
    EXTENSION_FUNCTION(clMemBlockingFreeINTEL),
    EXTENSION_FUNCTION(clGetMemAllocInfoINTEL),
    EXTENSION_FUNCTION(clSetKernelArgMemPointerINTEL),
    EXTENSION_FUNCTION(clEnqueueMemsetINTEL),
    EXTENSION_FUNCTION(clEnqueueMemFillINTEL),
    EXTENSION_FUNCTION(clEnqueueMemcpyINTEL),
    EXTENSION_FUNCTION(clEnqueueMigrateMemINTEL),
    EXTENSION_FUNCTION(clEnqueueMemAdviseINTEL),
    EXTENSION_FUNCTION(clGetDeviceFunctionPointerINTEL),
    EXTENSION_FUNCTION(clGetDeviceGlobalVariablePointerINTEL),
    EXTENSION_FUNCTION(clGetKernelMaxConcurrentWorkGroupCountINTEL),
    EXTENSION_FUNCTION(clGetKernelSuggestedLocalWorkSizeINTEL),
    EXTENSION_FUNCTION(clEnqueueNDCountKernelINTEL),
    EXTENSION_FUNCTION(clEnqueueAcquireExternalMemObjectsKHR),
    EXTENSION_FUNCTION(clEnqueueReleaseExternalMemObjectsKHR),
});

const auto commandBufferExtensionFunctions = std::to_array<ExtensionFunction>({
    EXTENSION_FUNCTION(clCreateCommandBufferKHR),
    EXTENSION_FUNCTION(clFinalizeCommandBufferKHR),
    EXTENSION_FUNCTION(clRetainCommandBufferKHR),
    EXTENSION_FUNCTION(clReleaseCommandBufferKHR),
    EXTENSION_FUNCTION(clEnqueueCommandBufferKHR),
    EXTENSION_FUNCTION(clGetCommandBufferInfoKHR),
    EXTENSION_FUNCTION(clCommandBarrierWithWaitListKHR),
    EXTENSION_FUNCTION(clCommandCopyBufferKHR),
    EXTENSION_FUNCTION(clCommandCopyBufferRectKHR),
    EXTENSION_FUNCTION(clCommandCopyBufferToImageKHR),
    EXTENSION_FUNCTION(clCommandCopyImageKHR),
    EXTENSION_FUNCTION(clCommandCopyImageToBufferKHR),
    EXTENSION_FUNCTION(clCommandFillBufferKHR),
    EXTENSION_FUNCTION(clCommandFillImageKHR),
    EXTENSION_FUNCTION(clCommandSVMMemcpyKHR),
    EXTENSION_FUNCTION(clCommandSVMMemFillKHR),
    EXTENSION_FUNCTION(clCommandNDRangeKernelKHR),
});

const auto peerAccessExtensionFunctions = std::to_array<ExtensionFunction>({
    EXTENSION_FUNCTION(clGetDevicePeerInfoINTEL),
});

const auto ilProgramAndKernelExtensionFunctions = std::to_array<ExtensionFunction>({
    EXTENSION_FUNCTION(clCreateProgramWithILKHR),
    EXTENSION_FUNCTION(clCreateCommandQueueWithPropertiesKHR),
    EXTENSION_FUNCTION(clSetProgramSpecializationConstant),
    EXTENSION_FUNCTION(clGetKernelSuggestedLocalWorkSize),
    EXTENSION_FUNCTION(clGetKernelSuggestedLocalWorkSizeKHR),
});

#undef EXTENSION_FUNCTION

} // namespace

extern "C" {

cl_int CL_API_CALL clGetPlatformIDs(cl_uint numEntries,
                                    cl_platform_id *platforms,
                                    cl_uint *numPlatforms) {
    TRACING_ENTER(ClGetPlatformIDs, &numEntries, &platforms, &numPlatforms);
    if ((numEntries == 0 && platforms != nullptr) ||
        (numEntries > 0 && platforms == nullptr && numPlatforms == nullptr)) [[unlikely]] {
        return tracingScope.exit(CL_INVALID_VALUE);
    }

    if (!NEO::LEO::platformsImpl) {
        if (numPlatforms) {
            *numPlatforms = 0;
        }
        return tracingScope.exit(CL_SUCCESS);
    }

    ze_result_t initResult = ZE_RESULT_SUCCESS;
    {
        std::lock_guard<std::mutex> lock(NEO::LEO::Platform::platformsMutex);

        if (!NEO::LEO::platformsInitAttempted && NEO::LEO::platformsImpl->empty()) {
            NEO::LEO::platformsInitAttempted = true;

            uint32_t driverCount = 0;
            ze_init_driver_type_desc_t desc{ZE_STRUCTURE_TYPE_INIT_DRIVER_TYPE_DESC, nullptr, ZE_INIT_DRIVER_TYPE_FLAG_GPU};

            L0::Driver::get()->setGtpinInitSkipped(true);
            initL0Dispatch();

            initResult = zeInitDrivers(&driverCount, nullptr, &desc);

            if (initResult == ZE_RESULT_SUCCESS) {
                L0::levelZeroDriverInitializedByLeo = true;
                std::vector<ze_driver_handle_t> driverHandles(driverCount);
                initResult = zeInitDrivers(&driverCount, driverHandles.data(), &desc);

                if (initResult == ZE_RESULT_SUCCESS) {
                    for (int i = 0; i < std::ssize(driverHandles); ++i) {
                        if (!NEO::LEO::isLeoExposedDriver(driverHandles[i])) {
                            continue;
                        }
                        NEO::LEO::platformsImpl->push_back(std::make_unique<NEO::LEO::Platform>(driverHandles[i]));
                    }
                }
            }
            L0::Driver::get()->setGtpinInitSkipped(false);
        }
    }

    if (initResult != ZE_RESULT_SUCCESS) {
        return tracingScope.exit(L0ToClResultMapper(initResult));
    }

    if (numPlatforms) {
        *numPlatforms = NEO::LEO::platformsImpl ? static_cast<cl_uint>(NEO::LEO::platformsImpl->size()) : 0u;
    }
    if (platforms && NEO::LEO::platformsImpl) {
        auto numPlatformsToReturn = std::min(static_cast<cl_uint>(NEO::LEO::platformsImpl->size()), numEntries);
        for (cl_uint i = 0; i < numPlatformsToReturn; ++i) {
            platforms[i] = (*NEO::LEO::platformsImpl)[i].get();
        }
    }

    return tracingScope.exit(CL_SUCCESS);
}

CL_API_ENTRY cl_int CL_API_CALL clIcdGetPlatformIDsKHR(cl_uint numEntries,
                                                       cl_platform_id *platforms,
                                                       cl_uint *numPlatforms) {
    TRACING_ENTER(ClIcdGetPlatformIDsKHR, &numEntries, &platforms, &numPlatforms);
    return tracingScope.exit(clGetPlatformIDs(numEntries, platforms, numPlatforms));
}

cl_int CL_API_CALL clGetPlatformInfo(cl_platform_id platform,
                                     cl_platform_info paramName,
                                     size_t paramValueSize,
                                     void *paramValue,
                                     size_t *paramValueSizeRet) {
    TRACING_ENTER(ClGetPlatformInfo, &platform, &paramName, &paramValueSize, &paramValue, &paramValueSizeRet);
    auto [retVal, pPlatform] = NEO::LEO::validateAndCast(std::make_tuple(platform));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    return tracingScope.exit(pPlatform->getInfo(paramName, paramValueSize, paramValue, paramValueSizeRet));
}

cl_int CL_API_CALL clUnloadPlatformCompiler(cl_platform_id platform) {
    TRACING_ENTER(ClUnloadPlatformCompiler, &platform);
    auto [retVal, pPlatform] = NEO::LEO::validateAndCast(std::make_tuple(platform));
    return tracingScope.exit(retVal);
}

cl_int CL_API_CALL clUnloadCompiler() {
    return CL_SUCCESS;
}

void *CL_API_CALL clGetExtensionFunctionAddress(const char *funcName) {
    TRACING_ENTER(ClGetExtensionFunctionAddress, &funcName);
    const std::string_view name{funcName};

    if (auto address = findExtensionFunction(commonExtensionFunctions, name)) {
        return tracingScope.exit(address);
    }

    // Resolved only while cl_khr_command_buffer is advertised, so a client probing for a
    // function pointer cannot mistake it for support.
    if (NEO::LEO::CommandBuffer::isSupported()) {
        if (auto address = findExtensionFunction(commandBufferExtensionFunctions, name)) {
            return tracingScope.exit(address);
        }
    }

    // Resolved only while cl_intel_peer_access is advertised, so a client probing for a
    // function pointer cannot mistake it for support.
    if (NEO::LEO::ClDevice::isPeerAccessExtensionSupported()) {
        if (auto address = findExtensionFunction(peerAccessExtensionFunctions, name)) {
            return tracingScope.exit(address);
        }
    }

    if (auto address = NEO::LEO::sharingFactory.getExtensionFunctionAddress(funcName)) {
        return tracingScope.exit(address);
    }

    if (auto address = findExtensionFunction(ilProgramAndKernelExtensionFunctions, name)) {
        return tracingScope.exit(address);
    }

    return tracingScope.exit(NEO::getAdditionalExtensionFunctionAddress(funcName));
}

// OpenCL 1.2
void *CL_API_CALL clGetExtensionFunctionAddressForPlatform(cl_platform_id platform,
                                                           const char *funcName) {
    TRACING_ENTER(ClGetExtensionFunctionAddressForPlatform, &platform, &funcName);
    return tracingScope.exit(clGetExtensionFunctionAddress(funcName));
}

} // extern "C"

} // namespace LEO
} // namespace NEO
