/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/helpers/get_info.h"

#include "level_zero/api/opencl/source/api/leo_api.h"
#include "level_zero/api/opencl/source/context/leo_context.h"
#include "level_zero/api/opencl/source/gtpin/leo_gtpin_notify.h"
#include "level_zero/api/opencl/source/helpers/cl_to_l0_handles.h"
#include "level_zero/api/opencl/source/helpers/l0_to_cl_return_types_mapper.h"
#include "level_zero/api/opencl/source/helpers/leo_base_object.h"
#include "level_zero/api/opencl/source/helpers/leo_cl_validators.h"
#include "level_zero/api/opencl/source/helpers/leo_property_list.h"
#include "level_zero/api/opencl/source/l0_dispatch/leo_l0_dispatch.h"
#include "level_zero/api/opencl/source/tracing/leo_tracing_notify.h"
#include "level_zero/core/source/device/device.h"
#include "level_zero/core/source/driver/driver_handle.h"
#include <level_zero/ze_api.h>

#include "CL/cl.h"

#include <algorithm>
#include <memory>
#include <span>
#include <vector>

namespace NEO {
namespace LEO {

extern "C" {

cl_context CL_API_CALL clCreateContext(const cl_context_properties *properties,
                                       cl_uint numDevices,
                                       const cl_device_id *devices,
                                       void(CL_CALLBACK *funcNotify)(const char *, const void *,
                                                                     size_t, void *),
                                       void *userData,
                                       cl_int *errcodeRet) {
    NEO::LEO::gtPinTryNotifyInit();
    TRACING_ENTER(ClCreateContext, &properties, &numDevices, &devices, &funcNotify, &userData, &errcodeRet);
    ErrorCodeHelper err(errcodeRet, CL_SUCCESS);

    if (numDevices == 0 || !devices) {
        err.set(CL_INVALID_VALUE);
        return tracingScope.exit(nullptr);
    }

    if (funcNotify == nullptr && userData != nullptr) {
        err.set(CL_INVALID_VALUE);
        return tracingScope.exit(nullptr);
    }

    if (const auto retVal = NEO::LEO::validateObject(NEO::LEO::DeviceList(devices, numDevices)); retVal != CL_SUCCESS) {
        err.set(retVal);
        return tracingScope.exit(nullptr);
    }

    const auto inputContextHandle = NEO::LEO::PropertyList{properties}.find<uintptr_t>(CL_CONTEXT_L0_HANDLE_INTEL);
    const bool externalHandle = inputContextHandle.has_value();

    ze_context_handle_t l0Context = nullptr;
    if (externalHandle) {
        l0Context = reinterpret_cast<ze_context_handle_t>(*inputContextHandle);
    } else {
        std::vector<ze_device_handle_t> l0Devices(numDevices);
        std::ranges::transform(std::span(devices, numDevices), l0Devices.begin(), NEO::LEO::ConvertTo::zeDeviceHandle);
        const auto l0Driver = L0::Device::fromHandle(l0Devices[0])->getDriverHandle();
        ze_context_desc_t contextDesc{ZE_STRUCTURE_TYPE_CONTEXT_DESC};
        if (const auto ret = L0ToClResultMapper(zeContextCreateEx(l0Driver, &contextDesc, numDevices, l0Devices.data(), &l0Context)); ret != CL_SUCCESS) {
            err.set(ret);
            return tracingScope.exit(nullptr);
        }
    }

    auto pContext = std::make_unique<NEO::LEO::Context>(properties, l0Context, numDevices, devices, externalHandle);
    const auto ret = pContext->initialize();
    err.set(ret);
    if (ret != CL_SUCCESS) {
        return tracingScope.exit(nullptr);
    }

    return tracingScope.exit(pContext.release());
}

cl_context CL_API_CALL clCreateContextFromType(const cl_context_properties *properties,
                                               cl_device_type deviceType,
                                               void(CL_CALLBACK *funcNotify)(const char *, const void *,
                                                                             size_t, void *),
                                               void *userData,
                                               cl_int *errcodeRet) {
    TRACING_ENTER(ClCreateContextFromType, &properties, &deviceType, &funcNotify, &userData, &errcodeRet);
    ErrorCodeHelper err(errcodeRet, CL_SUCCESS);

    cl_uint numDevices = 0;
    auto retVal = clGetDeviceIDs(nullptr, deviceType, 0, nullptr, &numDevices);
    if (retVal != CL_SUCCESS) {
        err.set(retVal);
        return tracingScope.exit(nullptr);
    }
    std::vector<cl_device_id> devices(numDevices, nullptr);
    retVal = clGetDeviceIDs(nullptr, deviceType, numDevices, devices.data(), nullptr);
    if (retVal != CL_SUCCESS) {
        err.set(retVal);
        return tracingScope.exit(nullptr);
    }

    return tracingScope.exit(clCreateContext(properties, numDevices, devices.data(), funcNotify, userData, errcodeRet));
}

cl_int CL_API_CALL clRetainContext(cl_context context) {
    TRACING_ENTER(ClRetainContext, &context);
    return tracingScope.exit(NEO::LEO::retainObject(context));
}

cl_int CL_API_CALL clReleaseContext(cl_context context) {
    TRACING_ENTER(ClReleaseContext, &context);
    auto [retVal, pContext] = NEO::LEO::validateAndCast(std::make_tuple(context));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    pContext->incRefInternal();
    // NOLINTBEGIN(clang-analyzer-cplusplus.NewDelete)
    pContext->decRefApi();
    if (pContext->getReference() == 0) {
        pContext->destroyPendingImageHandles();
    }
    pContext->decRefInternal();
    // NOLINTEND(clang-analyzer-cplusplus.NewDelete)
    return tracingScope.exit(CL_SUCCESS);
}

cl_int CL_API_CALL clGetContextInfo(cl_context context,
                                    cl_context_info paramName,
                                    size_t paramValueSize,
                                    void *paramValue,
                                    size_t *paramValueSizeRet) {
    TRACING_ENTER(ClGetContextInfo, &context, &paramName, &paramValueSize, &paramValue, &paramValueSizeRet);
    auto [retVal, pContext] = NEO::LEO::validateAndCast(std::make_tuple(context));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    return tracingScope.exit(pContext->getInfo(paramName, paramValueSize, paramValue, paramValueSizeRet));
}

cl_int CL_API_CALL clSetContextDestructorCallback(cl_context context,
                                                  void(CL_CALLBACK *pfnNotify)(cl_context, void *),
                                                  void *userData) {
    TRACING_ENTER(ClSetContextDestructorCallback, &context, &pfnNotify, &userData);
    auto [retVal, pContext] = NEO::LEO::validateAndCast(std::make_tuple(context), std::make_tuple(reinterpret_cast<void *>(pfnNotify)));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }
    pContext->registerCallback(pfnNotify, userData);
    return tracingScope.exit(CL_SUCCESS);
}

cl_int CL_API_CALL clSetDefaultDeviceCommandQueue(cl_context context,
                                                  cl_device_id device,
                                                  cl_command_queue commandQueue) {
    TRACING_ENTER(ClSetDefaultDeviceCommandQueue, &context, &device, &commandQueue);
    return tracingScope.exit(CL_INVALID_OPERATION);
}

} // extern "C"

} // namespace LEO
} // namespace NEO
