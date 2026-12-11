/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/helpers/get_info.h"
#include "shared/source/helpers/hw_info.h"

#include "level_zero/api/opencl/extensions/public/cl_ext_private.h"
#include "level_zero/api/opencl/source/api/leo_api.h"
#include "level_zero/api/opencl/source/cl_device/leo_cl_device.h"
#include "level_zero/api/opencl/source/command_queue/leo_command_queue.h"
#include "level_zero/api/opencl/source/context/leo_context.h"
#include "level_zero/api/opencl/source/helpers/l0_to_cl_return_types_mapper.h"
#include "level_zero/api/opencl/source/helpers/leo_base_object.h"
#include "level_zero/api/opencl/source/helpers/leo_cl_validators.h"
#include "level_zero/api/opencl/source/tracing/leo_tracing_notify.h"
#include "level_zero/core/source/cmdlist/cmdlist.h"
#include <level_zero/ze_api.h>

#include "CL/cl.h"

namespace {

bool isSupportedQueueProperty(cl_queue_properties propertyName) {
    switch (propertyName) {
    case CL_QUEUE_PROPERTIES:
    case CL_QUEUE_SIZE:
    case CL_QUEUE_PRIORITY_KHR:
    case CL_QUEUE_THROTTLE_KHR:
    case CL_QUEUE_SLICE_COUNT_INTEL:
    case CL_QUEUE_FAMILY_INTEL:
    case CL_QUEUE_INDEX_INTEL:
    case CL_QUEUE_MDAPI_PROPERTIES_INTEL:
    case CL_QUEUE_MDAPI_CONFIGURATION_INTEL:
    case CL_QUEUE_L0_IMMEDIATE_CMD_LIST_HANDLE_INTEL:
        return true;
    default:
        return false;
    }
}

cl_command_queue enablePerfCounters(cl_command_queue commandQueue, ErrorCodeHelper &err) {
    if (NEO::LEO::castToObject<NEO::LEO::CommandQueue>(commandQueue)->setPerfCountersEnabled()) {
        return commandQueue;
    }
    clReleaseCommandQueue(commandQueue);
    err.set(CL_OUT_OF_RESOURCES);
    return nullptr;
}

} // namespace

cl_command_queue CL_API_CALL clCreateCommandQueue(cl_context context,
                                                  cl_device_id device,
                                                  const cl_command_queue_properties properties,
                                                  cl_int *errcodeRet) {
    TRACING_ENTER(ClCreateCommandQueue, &context, &device, &properties, &errcodeRet);
    ErrorCodeHelper err(errcodeRet, CL_SUCCESS);

    auto [retVal, pContext, pDevice] = NEO::LEO::validateAndCast(std::make_tuple(context, device));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        err.set(retVal);
        return tracingScope.exit(nullptr);
    }

    if (properties &
        ~(CL_QUEUE_OUT_OF_ORDER_EXEC_MODE_ENABLE | CL_QUEUE_PROFILING_ENABLE)) [[unlikely]] {
        err.set(CL_INVALID_VALUE);
        return tracingScope.exit(nullptr);
    }
    cl_queue_properties queueProperties[3] = {CL_QUEUE_PROPERTIES, properties, 0};
    return tracingScope.exit(clCreateCommandQueueWithProperties(context, device, queueProperties, errcodeRet));
}

cl_command_queue CL_API_CALL clCreateCommandQueueWithProperties(cl_context context,
                                                                cl_device_id device,
                                                                const cl_queue_properties *properties,
                                                                cl_int *errcodeRet) {
    TRACING_ENTER(ClCreateCommandQueueWithProperties, &context, &device, &properties, &errcodeRet);
    ErrorCodeHelper err(errcodeRet, CL_SUCCESS);

    auto [retVal, pContext, pDevice] = NEO::LEO::validateAndCast(std::make_tuple(context, device));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        err.set(retVal);
        return tracingScope.exit(nullptr);
    }

    using NEO::LEO::CommandQueue;
    const auto inputCmdListHandle = NEO::LEO::findProperty<uintptr_t>(properties, CL_QUEUE_L0_IMMEDIATE_CMD_LIST_HANDLE_INTEL);
    const auto queueFlags = CommandQueue::getQueueFlags(properties);

    if (properties) [[likely]] {
        for (auto property = properties; *property != 0; property += 2) {
            if (!isSupportedQueueProperty(*property)) {
                err.set(CL_INVALID_VALUE);
                return tracingScope.exit(nullptr);
            }
        }

        if (queueFlags & static_cast<cl_command_queue_properties>(CL_QUEUE_ON_DEVICE)) {
            const bool outOfOrder = queueFlags & static_cast<cl_command_queue_properties>(CL_QUEUE_OUT_OF_ORDER_EXEC_MODE_ENABLE);
            err.set(outOfOrder ? CL_INVALID_QUEUE_PROPERTIES : CL_INVALID_VALUE);
            return tracingScope.exit(nullptr);
        }

        const auto queueFamily = NEO::LEO::findProperty<cl_queue_properties>(properties, CL_QUEUE_FAMILY_INTEL);
        const auto queueIndex = NEO::LEO::findProperty<cl_queue_properties>(properties, CL_QUEUE_INDEX_INTEL);
        const auto &queueFamilies = pDevice->getDeviceInfo().queueFamilyProperties;
        if (!inputCmdListHandle &&
            ((queueFamily.has_value() != queueIndex.has_value()) ||
             (queueFamily && (*queueFamily >= queueFamilies.size() || *queueIndex >= queueFamilies[*queueFamily].count)))) {
            err.set(CL_INVALID_VALUE);
            return tracingScope.exit(nullptr);
        }
    }

    if (NEO::LEO::getPropertyOrZero<cl_uint>(properties, CL_QUEUE_MDAPI_CONFIGURATION_INTEL) != 0) {
        err.set(CL_INVALID_OPERATION);
        return tracingScope.exit(nullptr);
    }

    cl_command_queue tracingRetVal = nullptr;
    if (inputCmdListHandle) {
        const auto profilingEnabled = queueFlags & static_cast<cl_command_queue_properties>(CL_QUEUE_PROFILING_ENABLE);
        const auto cmdListHandle = reinterpret_cast<ze_command_list_handle_t>(*inputCmdListHandle);
        const auto outOfOrderEnabled = L0::CommandList::fromHandle(cmdListHandle)->isInOrderExecutionRequested()
                                           ? static_cast<cl_command_queue_properties>(0)
                                           : static_cast<cl_command_queue_properties>(CL_QUEUE_OUT_OF_ORDER_EXEC_MODE_ENABLE);
        const cl_queue_properties importProperties[] = {CL_QUEUE_L0_IMMEDIATE_CMD_LIST_HANDLE_INTEL, static_cast<cl_queue_properties>(*inputCmdListHandle),
                                                        CL_QUEUE_PROPERTIES, profilingEnabled | outOfOrderEnabled,
                                                        0};
        tracingRetVal = new CommandQueue(pContext, pDevice, importProperties, cmdListHandle);
    } else {
        ze_result_t createResult = ZE_RESULT_SUCCESS;
        auto commandQueue = CommandQueue::create(pContext, pDevice, properties, createResult);
        if (commandQueue == nullptr) {
            err.set(L0ToClResultMapper(createResult));
            return tracingScope.exit(nullptr);
        }
        tracingRetVal = commandQueue.release();
    }

    if (NEO::LEO::getPropertyOrZero<cl_command_queue_mdapi_properties_intel>(properties, CL_QUEUE_MDAPI_PROPERTIES_INTEL) & CL_QUEUE_MDAPI_ENABLE_INTEL) {
        tracingRetVal = enablePerfCounters(tracingRetVal, err);
    }

    return tracingScope.exit(tracingRetVal);
}

cl_command_queue CL_API_CALL clCreateCommandQueueWithPropertiesKHR(cl_context context,
                                                                   cl_device_id device,
                                                                   const cl_queue_properties_khr *properties,
                                                                   cl_int *errcodeRet) {
    TRACING_ENTER(ClCreateCommandQueueWithPropertiesKHR, &context, &device, &properties, &errcodeRet);
    return tracingScope.exit(clCreateCommandQueueWithProperties(context, device, properties, errcodeRet));
}

cl_int CL_API_CALL clRetainCommandQueue(cl_command_queue commandQueue) {
    TRACING_ENTER(ClRetainCommandQueue, &commandQueue);
    auto [retVal, pCommandQueue] = NEO::LEO::validateAndCast(std::make_tuple(commandQueue));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    pCommandQueue->incRefApi();
    return tracingScope.exit(CL_SUCCESS);
}

cl_int CL_API_CALL clReleaseCommandQueue(cl_command_queue commandQueue) {
    TRACING_ENTER(ClReleaseCommandQueue, &commandQueue);
    auto [retVal, pCommandQueue] = NEO::LEO::validateAndCast(std::make_tuple(commandQueue));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    if (pCommandQueue->getReference() == 1 && pCommandQueue->hasDependencies()) {
        pCommandQueue->finish();
    }

    pCommandQueue->decRefApi();
    return tracingScope.exit(CL_SUCCESS);
}

cl_int CL_API_CALL clGetCommandQueueInfo(cl_command_queue commandQueue,
                                         cl_command_queue_info paramName,
                                         size_t paramValueSize,
                                         void *paramValue,
                                         size_t *paramValueSizeRet) {
    TRACING_ENTER(ClGetCommandQueueInfo, &commandQueue, &paramName, &paramValueSize, &paramValue, &paramValueSizeRet);
    auto [retVal, pCommandQueue] = NEO::LEO::validateAndCast(std::make_tuple(commandQueue));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    return tracingScope.exit(pCommandQueue->getCmdQInfo(paramName, paramValueSize, paramValue, paramValueSizeRet));
}

cl_int CL_API_CALL clSetCommandQueueProperty(cl_command_queue commandQueue,
                                             cl_command_queue_properties properties,
                                             cl_bool enable,
                                             cl_command_queue_properties *oldProperties) {
    TRACING_ENTER(ClSetCommandQueueProperty, &commandQueue, &properties, &enable, &oldProperties);
    return tracingScope.exit(CL_INVALID_OPERATION);
}

cl_int CL_API_CALL clFlush(cl_command_queue commandQueue) {
    TRACING_ENTER(ClFlush, &commandQueue);
    auto [retVal, pCommandQueue] = NEO::LEO::validateAndCast(std::make_tuple(commandQueue));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    return tracingScope.exit(CL_SUCCESS);
}

cl_int CL_API_CALL clFinish(cl_command_queue commandQueue) {
    TRACING_ENTER(ClFinish, &commandQueue);
    auto [retVal, pCommandQueue] = NEO::LEO::validateAndCast(std::make_tuple(commandQueue));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    return tracingScope.exit(L0ToClResultMapper(pCommandQueue->finish()));
}

CL_API_ENTRY cl_command_queue CL_API_CALL
clCreatePerfCountersCommandQueueINTEL(
    cl_context context,
    cl_device_id device,
    cl_command_queue_properties properties,
    cl_uint configuration,
    cl_int *errcodeRet) {
    ErrorCodeHelper err(errcodeRet, CL_SUCCESS);

    auto [retVal, pContext, pDevice] = NEO::LEO::validateAndCast(std::make_tuple(context, device));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        err.set(retVal);
        return nullptr;
    }

    if (!pDevice->getHardwareInfo().capabilityTable.instrumentationEnabled) {
        err.set(CL_INVALID_DEVICE);
        return nullptr;
    }

    if ((properties & CL_QUEUE_PROFILING_ENABLE) == 0 ||
        (properties & CL_QUEUE_ON_DEVICE) != 0 ||
        (properties & CL_QUEUE_ON_DEVICE_DEFAULT) != 0) {
        err.set(CL_INVALID_QUEUE_PROPERTIES);
        return nullptr;
    }

    if (configuration != 0) {
        err.set(CL_INVALID_OPERATION);
        return nullptr;
    }

    cl_command_queue commandQueue = clCreateCommandQueue(context, device, properties, errcodeRet);
    if (commandQueue == nullptr) {
        return nullptr;
    }
    return enablePerfCounters(commandQueue, err);
}
