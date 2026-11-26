/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/aub/aub_center.h"
#include "shared/source/device/device.h"
#include "shared/source/execution_environment/root_device_environment.h"

#include "level_zero/api/opencl/source/api/leo_api.h"
#include "level_zero/api/opencl/source/cl_device/leo_cl_device.h"
#include "level_zero/api/opencl/source/helpers/l0_to_cl_return_types_mapper.h"
#include "level_zero/api/opencl/source/helpers/leo_base_object.h"
#include "level_zero/api/opencl/source/helpers/leo_cl_validators.h"
#include "level_zero/api/opencl/source/l0_dispatch/leo_l0_dispatch.h"
#include "level_zero/api/opencl/source/platform/leo_platform.h"
#include "level_zero/api/opencl/source/program/leo_program.h"
#include "level_zero/api/opencl/source/tracing/leo_tracing_notify.h"
#include "level_zero/core/source/device/device.h"

#include "CL/cl.h"

namespace NEO {
namespace LEO {

extern "C" {

cl_int CL_API_CALL clGetDeviceIDs(cl_platform_id platform,
                                  cl_device_type deviceType,
                                  cl_uint numEntries,
                                  cl_device_id *devices,
                                  cl_uint *numDevices) {
    TRACING_ENTER(ClGetDeviceIDs, &platform, &deviceType, &numEntries, &devices, &numDevices);
    auto pPlatform = NEO::LEO::castToObject<NEO::LEO::Platform>(platform);
    if (!pPlatform) {
        pPlatform = (*NEO::LEO::platformsImpl)[0].get();
    }

    constexpr cl_device_type validType = CL_DEVICE_TYPE_GPU | CL_DEVICE_TYPE_CPU |
                                         CL_DEVICE_TYPE_ACCELERATOR | CL_DEVICE_TYPE_DEFAULT |
                                         CL_DEVICE_TYPE_CUSTOM;

    if ((deviceType & validType) == 0) {
        return tracingScope.exit(CL_INVALID_DEVICE_TYPE);
    }

    if ((devices == nullptr && numDevices == nullptr) ||
        (devices && numEntries == 0)) {
        return tracingScope.exit(CL_INVALID_VALUE);
    }

    if ((deviceType & CL_DEVICE_TYPE_ALL) == CL_DEVICE_TYPE_ALL) {
        deviceType = CL_DEVICE_TYPE_GPU | CL_DEVICE_TYPE_CPU |
                     CL_DEVICE_TYPE_ACCELERATOR | CL_DEVICE_TYPE_DEFAULT;
    }

    const bool allGpusRequested = (deviceType & CL_DEVICE_TYPE_GPU) != 0;
    const bool defaultGpuRequested = (deviceType & CL_DEVICE_TYPE_DEFAULT) != 0;
    if (!allGpusRequested && !defaultGpuRequested) {
        if (numDevices) {
            *numDevices = 0;
        }
        return tracingScope.exit(CL_DEVICE_NOT_FOUND);
    }

    const auto numAvailableDevices = allGpusRequested ? static_cast<cl_uint>(pPlatform->getDevices().size()) : 1u;
    if (numDevices) {
        *numDevices = numAvailableDevices;
    }

    if (devices) {
        auto numDevicesToReturn = std::min(numAvailableDevices, numEntries);
        for (cl_uint i = 0; i < numDevicesToReturn; ++i) {
            devices[i] = pPlatform->getDevices()[i].get();
        }
    }

    return tracingScope.exit(CL_SUCCESS);
}

cl_int CL_API_CALL clGetDeviceInfo(cl_device_id device,
                                   cl_device_info paramName,
                                   size_t paramValueSize,
                                   void *paramValue,
                                   size_t *paramValueSizeRet) {
    TRACING_ENTER(ClGetDeviceInfo, &device, &paramName, &paramValueSize, &paramValue, &paramValueSizeRet);
    auto [retVal, pDevice] = NEO::LEO::validateAndCast(std::make_tuple(device));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    return tracingScope.exit(pDevice->getDeviceInfo(paramName, paramValueSize, paramValue, paramValueSizeRet));
}

cl_int CL_API_CALL clCreateSubDevices(cl_device_id inDevice,
                                      const cl_device_partition_property *properties,
                                      cl_uint numDevices,
                                      cl_device_id *outDevices,
                                      cl_uint *numDevicesRet) {
    TRACING_ENTER(ClCreateSubDevices, &inDevice, &properties, &numDevices, &outDevices, &numDevicesRet);
    auto pInDevice = NEO::LEO::castToObject<NEO::LEO::ClDevice>(inDevice);
    if (pInDevice == nullptr) [[unlikely]] {
        return tracingScope.exit(CL_INVALID_DEVICE);
    }

    if (numDevicesRet != nullptr) {
        *numDevicesRet = 0;
    }

    return tracingScope.exit(CL_DEVICE_PARTITION_FAILED);
}

cl_int CL_API_CALL clRetainDevice(cl_device_id device) {
    TRACING_ENTER(ClRetainDevice, &device);
    auto [retVal, pDevice] = NEO::LEO::validateAndCast(std::make_tuple(device));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    if (pDevice->getIsSubdevice()) [[unlikely]] {
        pDevice->incRefApi();
    }
    return tracingScope.exit(CL_SUCCESS);
}

cl_int CL_API_CALL clReleaseDevice(cl_device_id device) {
    TRACING_ENTER(ClReleaseDevice, &device);
    auto [retVal, pDevice] = NEO::LEO::validateAndCast(std::make_tuple(device));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    if (pDevice->getIsSubdevice()) [[unlikely]] {
        pDevice->decRefApi();
    }
    return tracingScope.exit(CL_SUCCESS);
}

cl_int CL_API_CALL clGetDeviceAndHostTimer(cl_device_id device,
                                           cl_ulong *deviceTimestamp,
                                           cl_ulong *hostTimestamp) {
    TRACING_ENTER(ClGetDeviceAndHostTimer, &device, &deviceTimestamp, &hostTimestamp);
    auto [retVal, pDevice] = NEO::LEO::validateAndCast(std::make_tuple(device), std::make_tuple(static_cast<void *>(deviceTimestamp), static_cast<void *>(hostTimestamp)));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    if (!pDevice->getDeviceAndHostTimer(static_cast<uint64_t *>(deviceTimestamp), static_cast<uint64_t *>(hostTimestamp))) [[unlikely]] {
        return tracingScope.exit(CL_OUT_OF_RESOURCES);
    }

    if (*hostTimestamp == 0u) [[unlikely]] {
        return tracingScope.exit(CL_INVALID_OPERATION);
    }

    return tracingScope.exit(CL_SUCCESS);
}

cl_int CL_API_CALL clGetHostTimer(cl_device_id device,
                                  cl_ulong *hostTimestamp) {
    TRACING_ENTER(ClGetHostTimer, &device, &hostTimestamp);
    auto [retVal, pDevice] = NEO::LEO::validateAndCast(std::make_tuple(device), std::make_tuple(static_cast<void *>(hostTimestamp)));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    if (!pDevice->getHostTimer(static_cast<uint64_t *>(hostTimestamp))) [[unlikely]] {
        return tracingScope.exit(CL_OUT_OF_RESOURCES);
    }

    if (*hostTimestamp == 0u) [[unlikely]] {
        return tracingScope.exit(CL_INVALID_OPERATION);
    }

    return tracingScope.exit(CL_SUCCESS);
}

cl_int CL_API_CALL clAddCommentINTEL(cl_device_id device, const char *comment) {
    TRACING_ENTER(ClAddCommentINTEL, &device, &comment);
    auto [retVal, pDevice] = NEO::LEO::validateAndCast(
        std::make_tuple(device),
        std::make_tuple());
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    auto aubCenter = pDevice->getL0Object()->getNEODevice()->getRootDeviceEnvironment().aubCenter.get();

    if (!comment || (aubCenter && !aubCenter->getAubManager())) {
        return tracingScope.exit(CL_INVALID_VALUE);
    }

    if (aubCenter) {
        aubCenter->getAubManager()->addComment(comment);
    }

    return tracingScope.exit(CL_SUCCESS);
}

cl_int CL_API_CALL clGetDeviceGlobalVariablePointerINTEL(
    cl_device_id device,
    cl_program program,
    const char *globalVariableName,
    size_t *globalVariableSizeRet,
    void **globalVariablePointerRet) {
    TRACING_ENTER(ClGetDeviceGlobalVariablePointerINTEL, &device, &program, &globalVariableName, &globalVariableSizeRet, &globalVariablePointerRet);
    auto [retVal, pProgram] = NEO::LEO::validateAndCast(std::make_tuple(program));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    auto pDevice = NEO::LEO::castToObject<NEO::LEO::ClDevice>(device);
    auto moduleHandle = pDevice ? pProgram->getModuleHandle(pDevice->getRootDeviceIndex()) : pProgram->getModuleHandle();
    return tracingScope.exit(L0ToClResultMapper(zeModuleGetGlobalPointer(moduleHandle, globalVariableName, globalVariableSizeRet, globalVariablePointerRet)));
}

cl_int CL_API_CALL clGetDeviceFunctionPointerINTEL(
    cl_device_id device,
    cl_program program,
    const char *functionName,
    cl_ulong *functionPointerRet) {
    TRACING_ENTER(ClGetDeviceFunctionPointerINTEL, &device, &program, &functionName, &functionPointerRet);
    auto [retVal, pProgram] = NEO::LEO::validateAndCast(std::make_tuple(program));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    auto pDevice = NEO::LEO::castToObject<NEO::LEO::ClDevice>(device);
    auto moduleHandle = pDevice ? pProgram->getModuleHandle(pDevice->getRootDeviceIndex()) : pProgram->getModuleHandle();
    return tracingScope.exit(L0ToClResultMapper(zeModuleGetFunctionPointer(moduleHandle, functionName, reinterpret_cast<void **>(functionPointerRet))));
}

cl_int CL_API_CALL clGetDevicePeerInfoINTEL(cl_device_id device,
                                            cl_device_id peerDevice,
                                            cl_device_peer_info_intel paramName,
                                            size_t paramValueSize,
                                            void *paramValue,
                                            size_t *paramValueSizeRet) {
    TRACING_ENTER(ClGetDevicePeerInfoINTEL, &device, &peerDevice, &paramName, &paramValueSize, &paramValue, &paramValueSizeRet);
    auto [retVal, pDevice, pPeerDevice] = NEO::LEO::validateAndCast(std::make_tuple(device, peerDevice));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    return tracingScope.exit(pDevice->getPeerInfo(*pPeerDevice, paramName, paramValueSize, paramValue, paramValueSizeRet));
}

CL_API_ENTRY cl_int CL_API_CALL
clSetPerformanceConfigurationINTEL(
    cl_device_id device,
    cl_uint count,
    cl_uint *offsets,
    cl_uint *values) {
    return CL_INVALID_OPERATION;
}

} // extern "C"

} // namespace LEO
} // namespace NEO
