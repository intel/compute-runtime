/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/helpers/bit_helpers.h"
#include "shared/source/helpers/debug_helpers.h"
#include "shared/source/helpers/get_info.h"
#include "shared/source/helpers/ptr_math.h"
#include "shared/source/memory_manager/graphics_allocation.h"
#include "shared/source/memory_manager/unified_memory_manager.h"
#include "shared/source/utilities/stackvec.h"

#include "level_zero/api/opencl/source/api/leo_api.h"
#include "level_zero/api/opencl/source/api/leo_api_internal.h"
#include "level_zero/api/opencl/source/command_queue/leo_command_queue.h"
#include "level_zero/api/opencl/source/context/leo_context.h"
#include "level_zero/api/opencl/source/event/leo_event.h"
#include "level_zero/api/opencl/source/helpers/image_enqueue_helpers.h"
#include "level_zero/api/opencl/source/helpers/l0_to_cl_return_types_mapper.h"
#include "level_zero/api/opencl/source/helpers/leo_base_object.h"
#include "level_zero/api/opencl/source/helpers/leo_cl_validators.h"
#include "level_zero/api/opencl/source/helpers/leo_copy_region_helpers.h"
#include "level_zero/api/opencl/source/kernel/leo_kernel.h"
#include "level_zero/api/opencl/source/l0_dispatch/leo_l0_dispatch.h"
#include "level_zero/api/opencl/source/mem_obj/leo_buffer.h"
#include "level_zero/api/opencl/source/mem_obj/leo_image.h"
#include "level_zero/api/opencl/source/tracing/leo_tracing_notify.h"
#include "level_zero/core/source/cmdlist/cmdlist.h"
#include "level_zero/core/source/cmdlist/cmdlist_memory_copy_params.h"
#include "level_zero/core/source/device/device.h"
#include "level_zero/core/source/event/event.h"
#include "level_zero/core/source/image/image_imp.h"
#include "level_zero/core/source/image/internal_core_image_ext.h"
#include "level_zero/core/source/kernel/kernel.h"
#include <level_zero/ze_api.h>

#include "CL/cl.h"

#include <algorithm>
#include <array>

namespace NEO {
namespace LEO {

namespace {

ze_result_t synchronizeIfBlocking(CommandQueue &commandQueue, cl_bool blocking, ze_result_t result, std::unique_lock<std::recursive_mutex> &lock) {
    if (blocking && result == ZE_RESULT_SUCCESS) {
        lock.unlock();
        return commandQueue.finish();
    }
    return result;
}

cl_int appendBarrier(CommandQueue &commandQueue, ze_event_handle_t hSignalEvent, EventHandleSpan &waitEvents) {
    return L0ToClResultMapper(zeCommandListAppendBarrier(commandQueue.getL0Handle(), hSignalEvent, waitEvents.size(), waitEvents.data()));
}

void migrateToQueue(Image &image, CommandQueue &commandQueue, EventHandleSpan &waitEvents) {
    image.migrateTo(commandQueue.getL0Handle(), commandQueue.getDevice()->getRootDeviceIndex(), commandQueue.isOutOfOrder(), waitEvents.size(), waitEvents.data());
}

void makeKernelArgsResident(Kernel &kernel, CommandQueue &commandQueue, EventHandleSpan &waitEvents) {
    for (const auto &[argIndex, pImage] : kernel.getImageArgs()) {
        migrateToQueue(*pImage, commandQueue, waitEvents);
    }
    if (kernel.hasExecInfoAllocations()) [[unlikely]] {
        kernel.addExecInfoAllocationsToResidency(commandQueue.getL0Handle(), commandQueue.getDevice()->getRootDeviceIndex());
    }
}

bool hasSvmDeviceStorage(const SvmAllocationData *svmData) {
    return svmData && svmData->cpuAllocation && (svmData->gpuAllocations.getAllocationType() != AllocationType::svmZeroCopy);
}

template <typename Operation>
ze_result_t appendBetweenWaitAndSignal(ze_command_list_handle_t cmdList, EventHandleSpan &waitEvents, ze_event_handle_t hSignalEvent, Operation &&operation) {
    if (waitEvents.size() > 0) {
        if (auto ret = zeCommandListAppendWaitOnEvents(cmdList, waitEvents.size(), waitEvents.data()); ret != ZE_RESULT_SUCCESS) [[unlikely]] {
            return ret;
        }
    }
    if (auto ret = operation(); ret != ZE_RESULT_SUCCESS) [[unlikely]] {
        return ret;
    }
    return hSignalEvent ? zeCommandListAppendSignalEvent(cmdList, hSignalEvent) : ZE_RESULT_SUCCESS;
}

cl_int enqueueBarrier(CommandQueue &commandQueue, cl_uint numEventsInWaitList, const cl_event *eventWaitList, cl_event *event, cl_command_type commandType) {
    if (!areEventsInContext({eventWaitList, numEventsInWaitList}, commandQueue.getContext())) {
        return CL_INVALID_CONTEXT;
    }

    return Event::appendWithEvents(numEventsInWaitList, eventWaitList, event, commandType, &commandQueue, [&](std::unique_lock<std::recursive_mutex> &, EventHandleSpan &waitEvents, ze_event_handle_t hSignalEvent) -> cl_int {
        return appendBarrier(commandQueue, hSignalEvent, waitEvents);
    });
}

cl_int enqueueWriteBuffer(CommandQueue &commandQueue,
                          Buffer &buffer,
                          cl_bool blockingWrite,
                          size_t offset,
                          size_t cb,
                          const void *ptr,
                          cl_uint numEventsInWaitList,
                          const cl_event *eventWaitList,
                          cl_event *event,
                          cl_command_type commandType) {
    if (buffer.writeMemObjFlagsInvalid()) [[unlikely]] {
        return CL_INVALID_OPERATION;
    }

    return Event::appendWithEvents(numEventsInWaitList, eventWaitList, event, commandType, &commandQueue, [&](std::unique_lock<std::recursive_mutex> &lock, EventHandleSpan &waitEvents, ze_event_handle_t hSignalEvent) -> cl_int {
        ze_result_t ret = commandQueue.appendHostMemoryCopy(ptrOffset(buffer.getUsmPtr(), offset),
                                                            ptr,
                                                            cb,
                                                            hSignalEvent,
                                                            waitEvents.size(),
                                                            waitEvents.data());
        ret = synchronizeIfBlocking(commandQueue, blockingWrite, ret, lock);

        return L0ToClResultMapper(ret);
    });
}

cl_int enqueueWriteImage(CommandQueue &commandQueue,
                         Image &image,
                         cl_bool blockingWrite,
                         const size_t *origin,
                         const size_t *region,
                         size_t inputRowPitch,
                         size_t inputSlicePitch,
                         const void *ptr,
                         cl_uint numEventsInWaitList,
                         const cl_event *eventWaitList,
                         cl_event *event,
                         cl_command_type commandType) {
    if (image.writeMemObjFlagsInvalid()) [[unlikely]] {
        return CL_INVALID_OPERATION;
    }

    if (auto retVal = validateYuvOperationIfPacked(image.getOriginalFormat(), origin, region); retVal != CL_SUCCESS) {
        return retVal;
    }

    return Event::appendWithEvents(numEventsInWaitList, eventWaitList, event, commandType, &commandQueue, [&](std::unique_lock<std::recursive_mutex> &lock, EventHandleSpan &waitEvents, ze_event_handle_t hSignalEvent) -> cl_int {
        auto mipDesc = createZeImageRegionWithMipLevel(&image, origin, region);
        auto l0Image = image.getL0Object();
        resolveHostPitchesForCustomPitchImage(l0Image->hasCustomPitch(), l0Image->getImageInfo().surfaceFormat->imageElementSizeInBytes, region, inputRowPitch, inputSlicePitch);

        UNRECOVERABLE_IF(!fitsInUint32(inputRowPitch) || !fitsInUint32(inputSlicePitch));

        migrateToQueue(image, commandQueue, waitEvents);
        ze_result_t ret = commandQueue.appendHostImageCopyFromMemory(image.getL0Handle(commandQueue.getDevice()->getRootDeviceIndex()),
                                                                     ptr,
                                                                     &mipDesc,
                                                                     getL0ImageRowPitch(image.getClObjectType(), inputRowPitch, inputSlicePitch),
                                                                     static_cast<uint32_t>(inputSlicePitch),
                                                                     hSignalEvent,
                                                                     waitEvents.size(),
                                                                     waitEvents.data());
        ret = synchronizeIfBlocking(commandQueue, blockingWrite, ret, lock);

        return L0ToClResultMapper(ret);
    });
}

cl_int enqueueNDRangeKernel(CommandQueue &commandQueue,
                            Kernel &kernel,
                            cl_uint workDim,
                            const size_t *globalWorkOffset,
                            const size_t *globalWorkSize,
                            const size_t *localWorkSize,
                            cl_uint numEventsInWaitList,
                            const cl_event *eventWaitList,
                            cl_event *event,
                            cl_command_type commandType) {
    if (0u == workDim || workDim > commandQueue.getDevice()->getDeviceInfo().maxWorkItemDimensions) [[unlikely]] {
        return CL_INVALID_WORK_DIMENSION;
    }

    auto kernelHandle = kernel.getL0Handle(commandQueue.getDevice()->getRootDeviceIndex());
    ze_result_t ret = ZE_RESULT_SUCCESS;

    auto kernelLock = kernel.takeOwnership();

    if (!kernel.areAllArgsSet()) [[unlikely]] {
        return CL_INVALID_KERNEL_ARGS;
    }

    if (kernel.getExecutionType() != NEO::KernelExecutionType::defaultType) [[unlikely]] {
        return CL_INVALID_KERNEL;
    }

    if (kernel.isUsingSharedObjArgs()) [[unlikely]] {
        kernel.resetSharedObjectsPatchAddresses();
    }

    auto cmdlistHandle = commandQueue.getL0Handle();

    if (!globalWorkSize || globalWorkSize[0] == 0) [[unlikely]] {
        return Event::appendWithEvents(numEventsInWaitList, eventWaitList, event, commandType, &commandQueue, [&](std::unique_lock<std::recursive_mutex> &, EventHandleSpan &waitEvents, ze_event_handle_t hSignalEvent) -> cl_int {
            kernelLock.unlock();
            return appendBarrier(commandQueue, hSignalEvent, waitEvents);
        });
    }

    auto lock = commandQueue.takeOwnership();

    ze_group_count_t wgc{};
    std::optional<L0::CmdListNonUniformLaunchArgs> nonUniformLaunchArgs;
    cl_int setupRetVal = kernel.setupDispatch(*commandQueue.getDevice(), workDim, globalWorkOffset, globalWorkSize, localWorkSize, wgc, &nonUniformLaunchArgs);
    if (setupRetVal != CL_SUCCESS) [[unlikely]] {
        return setupRetVal;
    }

    Event::WithoutTracingScope withoutTracingScope;
    return Event::appendWithEvents(withoutTracingScope, lock, numEventsInWaitList, eventWaitList, event, commandType, &commandQueue, [&](std::unique_lock<std::recursive_mutex> &, EventHandleSpan &waitEvents, ze_event_handle_t hSignalEvent) -> cl_int {
        if (commandQueue.isPerfCountersEnabled() && event) [[unlikely]] {
            auto pEvent = castToObject<Event>(*event);
            auto perfCounterNode = pEvent->getHwPerfCounterNode();
            auto perfCounters = commandQueue.getPerfCounters();

            if (perfCounterNode && perfCounters) {
                auto l0Event = L0::Event::fromHandle(hSignalEvent);
                l0Event->setPerfCounterNode(perfCounterNode);
            }
        }

        makeKernelArgsResident(kernel, commandQueue, waitEvents);

        if (nonUniformLaunchArgs.has_value()) [[unlikely]] {
            ret = commandQueue.getL0Object()->appendLaunchKernelNonUniform(kernelHandle, *nonUniformLaunchArgs, hSignalEvent, static_cast<uint32_t>(waitEvents.size()), waitEvents.data(), false);
        } else {
            ret = zeCommandListAppendLaunchKernel(cmdlistHandle, kernelHandle, &wgc, hSignalEvent, waitEvents.size(), waitEvents.data());
        }
        return L0ToClResultMapper(ret);
    });
}

cl_int enqueueMemFill(CommandQueue &commandQueue,
                      void *dstPtr,
                      const void *pattern,
                      size_t patternSize,
                      size_t size,
                      cl_uint numEventsInWaitList,
                      const cl_event *eventWaitList,
                      cl_event *event,
                      cl_command_type commandType) {
    return Event::appendWithEvents(numEventsInWaitList, eventWaitList, event, commandType, &commandQueue, [&](std::unique_lock<std::recursive_mutex> &, EventHandleSpan &waitEvents, ze_event_handle_t hSignalEvent) -> cl_int {
        return L0ToClResultMapper(zeCommandListAppendMemoryFill(commandQueue.getL0Handle(),
                                                                dstPtr,
                                                                pattern,
                                                                patternSize,
                                                                size,
                                                                hSignalEvent,
                                                                waitEvents.size(),
                                                                waitEvents.data()));
    });
}

cl_int enqueueMemcpy(CommandQueue &commandQueue,
                     cl_bool blocking,
                     void *dstPtr,
                     const void *srcPtr,
                     size_t size,
                     cl_uint numEventsInWaitList,
                     const cl_event *eventWaitList,
                     cl_event *event,
                     cl_command_type commandType) {
    const auto dstStart = reinterpret_cast<uintptr_t>(dstPtr);
    const auto srcStart = reinterpret_cast<uintptr_t>(srcPtr);
    if ((srcStart < dstStart + size) && (dstStart < srcStart + size)) [[unlikely]] {
        return CL_MEM_COPY_OVERLAP;
    }

    return Event::appendWithEvents(numEventsInWaitList, eventWaitList, event, commandType, &commandQueue, [&](std::unique_lock<std::recursive_mutex> &lock, EventHandleSpan &waitEvents, ze_event_handle_t hSignalEvent) -> cl_int {
        ze_result_t ret = commandQueue.appendHostMemoryCopy(dstPtr,
                                                            srcPtr,
                                                            size,
                                                            hSignalEvent,
                                                            waitEvents.size(),
                                                            waitEvents.data());
        ret = synchronizeIfBlocking(commandQueue, blocking, ret, lock);

        return L0ToClResultMapper(ret);
    });
}

cl_int enqueueSvmMap(CommandQueue &commandQueue,
                     cl_bool blockingMap,
                     cl_map_flags mapFlags,
                     void *svmPtr,
                     size_t size,
                     cl_uint numEventsInWaitList,
                     const cl_event *eventWaitList,
                     cl_event *event,
                     cl_command_type commandType) {
    auto svmAllocsManager = commandQueue.getContext()->getSvmAllocsManager();
    auto svmData = svmAllocsManager->getSVMAlloc(svmPtr);

    return Event::appendWithEvents(numEventsInWaitList, eventWaitList, event, commandType, &commandQueue, [&](std::unique_lock<std::recursive_mutex> &lock, EventHandleSpan &waitEvents, ze_event_handle_t hSignalEvent) -> cl_int {
        ze_result_t ret = ZE_RESULT_SUCCESS;

        if (hasSvmDeviceStorage(svmData) && svmAllocsManager->getSvmMapOperation(svmPtr) == nullptr) {
            auto cpuAllocation = svmData->cpuAllocation;
            auto svmBasePtr = cpuAllocation->getUnderlyingBuffer();
            const size_t svmOffset = ptrDiff(svmPtr, svmBasePtr);
            L0::CmdListMemoryCopyParams memoryCopyParams{};
            memoryCopyParams.dstAllocInfo.explicitAlloc = cpuAllocation;
            auto dstPtr = reinterpret_cast<void *>(cpuAllocation->getGpuAddress() + svmOffset);

            ret = commandQueue.getL0Object()->appendMemoryCopy(dstPtr, svmPtr, size, hSignalEvent,
                                                               waitEvents.size(), waitEvents.data(),
                                                               memoryCopyParams);
            svmAllocsManager->insertSvmMapOperation(svmPtr, size, svmBasePtr, svmOffset, mapFlags == CL_MAP_READ);
        } else {
            ret = zeCommandListAppendBarrier(commandQueue.getL0Handle(), hSignalEvent, waitEvents.size(), waitEvents.data());
        }

        ret = synchronizeIfBlocking(commandQueue, blockingMap, ret, lock);

        return L0ToClResultMapper(ret);
    });
}

cl_int enqueueSvmUnmap(CommandQueue &commandQueue,
                       void *svmPtr,
                       cl_uint numEventsInWaitList,
                       const cl_event *eventWaitList,
                       cl_event *event,
                       cl_command_type commandType) {
    auto svmAllocsManager = commandQueue.getContext()->getSvmAllocsManager();
    auto svmData = svmAllocsManager->getSVMAlloc(svmPtr);

    return Event::appendWithEvents(numEventsInWaitList, eventWaitList, event, commandType, &commandQueue, [&](std::unique_lock<std::recursive_mutex> &, EventHandleSpan &waitEvents, ze_event_handle_t hSignalEvent) -> cl_int {
        ze_result_t ret = ZE_RESULT_SUCCESS;

        auto mapOperation = hasSvmDeviceStorage(svmData) ? svmAllocsManager->getSvmMapOperation(svmPtr) : nullptr;
        if (mapOperation && !mapOperation->readOnlyMap) {
            auto cpuAllocation = svmData->cpuAllocation;
            cpuAllocation->setAubWritable(true, NEO::GraphicsAllocation::defaultBank);
            cpuAllocation->setTbxWritable(true, NEO::GraphicsAllocation::defaultBank);
            L0::CmdListMemoryCopyParams memoryCopyParams{};
            memoryCopyParams.srcAllocInfo.explicitAlloc = cpuAllocation;
            auto srcPtr = reinterpret_cast<const void *>(cpuAllocation->getGpuAddress() + mapOperation->offset);

            ret = commandQueue.getL0Object()->appendMemoryCopy(svmPtr, srcPtr, mapOperation->regionSize, hSignalEvent,
                                                               waitEvents.size(), waitEvents.data(),
                                                               memoryCopyParams);
        } else {
            ret = zeCommandListAppendBarrier(commandQueue.getL0Handle(), hSignalEvent, waitEvents.size(), waitEvents.data());
        }
        if (mapOperation) {
            svmAllocsManager->removeSvmMapOperation(svmPtr);
        }

        return L0ToClResultMapper(ret);
    });
}

} // namespace

extern "C" {

cl_int CL_API_CALL clEnqueueReadBuffer(cl_command_queue commandQueue,
                                       cl_mem buffer,
                                       cl_bool blockingRead,
                                       size_t offset,
                                       size_t cb,
                                       void *ptr,
                                       cl_uint numEventsInWaitList,
                                       const cl_event *eventWaitList,
                                       cl_event *event) {
    TRACING_ENTER(ClEnqueueReadBuffer, &commandQueue, &buffer, &blockingRead, &offset, &cb, &ptr, &numEventsInWaitList, &eventWaitList, &event);
    auto [retVal, pCommandQueue, pBuffer] = NEO::LEO::validateAndCast(
        std::make_tuple(commandQueue, NEO::LEO::BufferObj{buffer}),
        std::make_tuple(ptr, NEO::LEO::EventWaitList{eventWaitList, numEventsInWaitList}));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    if (pBuffer->readMemObjFlagsInvalid()) [[unlikely]] {
        return tracingScope.exit(CL_INVALID_OPERATION);
    }

    return NEO::LEO::Event::appendWithEvents(tracingScope, numEventsInWaitList, eventWaitList, event, CL_COMMAND_READ_BUFFER, pCommandQueue, [&, pCommandQueue = pCommandQueue, pBuffer = pBuffer](std::unique_lock<std::recursive_mutex> &lock, NEO::LEO::EventHandleSpan &waitEvents, ze_event_handle_t hSignalEvent) -> cl_int {
        ze_result_t ret = pCommandQueue->appendHostMemoryCopy(ptr,
                                                              ptrOffset(pBuffer->getUsmPtr(), offset),
                                                              cb,
                                                              hSignalEvent,
                                                              waitEvents.size(),
                                                              waitEvents.data());
        ret = synchronizeIfBlocking(*pCommandQueue, blockingRead, ret, lock);

        return tracingScope.exit(L0ToClResultMapper(ret));
    });
}

cl_int CL_API_CALL clEnqueueReadBufferRect(cl_command_queue commandQueue,
                                           cl_mem buffer,
                                           cl_bool blockingRead,
                                           const size_t *bufferOrigin,
                                           const size_t *hostOrigin,
                                           const size_t *region,
                                           size_t bufferRowPitch,
                                           size_t bufferSlicePitch,
                                           size_t hostRowPitch,
                                           size_t hostSlicePitch,
                                           void *ptr,
                                           cl_uint numEventsInWaitList,
                                           const cl_event *eventWaitList,
                                           cl_event *event) {
    TRACING_ENTER(ClEnqueueReadBufferRect, &commandQueue, &buffer, &blockingRead, &bufferOrigin, &hostOrigin, &region, &bufferRowPitch, &bufferSlicePitch, &hostRowPitch, &hostSlicePitch, &ptr, &numEventsInWaitList, &eventWaitList, &event);
    auto [retVal, pCommandQueue, pBuffer] = NEO::LEO::validateAndCast(
        std::make_tuple(commandQueue, NEO::LEO::BufferObj{buffer}),
        std::make_tuple(ptr, NEO::LEO::EventWaitList{eventWaitList, numEventsInWaitList}));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    if (pBuffer->readMemObjFlagsInvalid()) [[unlikely]] {
        return tracingScope.exit(CL_INVALID_OPERATION);
    }

    return NEO::LEO::Event::appendWithEvents(tracingScope, numEventsInWaitList, eventWaitList, event, CL_COMMAND_READ_BUFFER_RECT, pCommandQueue, [&, pCommandQueue = pCommandQueue, pBuffer = pBuffer](std::unique_lock<std::recursive_mutex> &lock, NEO::LEO::EventHandleSpan &waitEvents, ze_event_handle_t hSignalEvent) -> cl_int {
        ze_result_t ret = NEO::LEO::appendMemoryCopyRect(pCommandQueue->getL0Handle(),
                                                         ptr, {hostOrigin, hostRowPitch, hostSlicePitch},
                                                         pBuffer->getUsmPtr(), {bufferOrigin, bufferRowPitch, bufferSlicePitch},
                                                         region, hSignalEvent, waitEvents.size(), waitEvents.data());
        ret = synchronizeIfBlocking(*pCommandQueue, blockingRead, ret, lock);

        return tracingScope.exit(L0ToClResultMapper(ret));
    });
}

cl_int CL_API_CALL clEnqueueWriteBuffer(cl_command_queue commandQueue,
                                        cl_mem buffer,
                                        cl_bool blockingWrite,
                                        size_t offset,
                                        size_t cb,
                                        const void *ptr,
                                        cl_uint numEventsInWaitList,
                                        const cl_event *eventWaitList,
                                        cl_event *event) {
    TRACING_ENTER(ClEnqueueWriteBuffer, &commandQueue, &buffer, &blockingWrite, &offset, &cb, &ptr, &numEventsInWaitList, &eventWaitList, &event);
    auto [retVal, pCommandQueue, pBuffer] = NEO::LEO::validateAndCast(
        std::make_tuple(commandQueue, NEO::LEO::BufferObj{buffer}),
        std::make_tuple(ptr, NEO::LEO::EventWaitList{eventWaitList, numEventsInWaitList}));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    return tracingScope.exit(enqueueWriteBuffer(*pCommandQueue, *pBuffer, blockingWrite, offset, cb, ptr, numEventsInWaitList, eventWaitList, event, CL_COMMAND_WRITE_BUFFER));
}

cl_int CL_API_CALL clEnqueueWriteBufferRect(cl_command_queue commandQueue,
                                            cl_mem buffer,
                                            cl_bool blockingWrite,
                                            const size_t *bufferOrigin,
                                            const size_t *hostOrigin,
                                            const size_t *region,
                                            size_t bufferRowPitch,
                                            size_t bufferSlicePitch,
                                            size_t hostRowPitch,
                                            size_t hostSlicePitch,
                                            const void *ptr,
                                            cl_uint numEventsInWaitList,
                                            const cl_event *eventWaitList,
                                            cl_event *event) {
    TRACING_ENTER(ClEnqueueWriteBufferRect, &commandQueue, &buffer, &blockingWrite, &bufferOrigin, &hostOrigin, &region, &bufferRowPitch, &bufferSlicePitch, &hostRowPitch, &hostSlicePitch, &ptr, &numEventsInWaitList, &eventWaitList, &event);
    auto [retVal, pCommandQueue, pBuffer] = NEO::LEO::validateAndCast(
        std::make_tuple(commandQueue, NEO::LEO::BufferObj{buffer}),
        std::make_tuple(ptr, NEO::LEO::EventWaitList{eventWaitList, numEventsInWaitList}));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    if (pBuffer->writeMemObjFlagsInvalid()) [[unlikely]] {
        return tracingScope.exit(CL_INVALID_OPERATION);
    }

    return NEO::LEO::Event::appendWithEvents(tracingScope, numEventsInWaitList, eventWaitList, event, CL_COMMAND_WRITE_BUFFER_RECT, pCommandQueue, [&, pCommandQueue = pCommandQueue, pBuffer = pBuffer](std::unique_lock<std::recursive_mutex> &lock, NEO::LEO::EventHandleSpan &waitEvents, ze_event_handle_t hSignalEvent) -> cl_int {
        ze_result_t ret = NEO::LEO::appendMemoryCopyRect(pCommandQueue->getL0Handle(),
                                                         pBuffer->getUsmPtr(), {bufferOrigin, bufferRowPitch, bufferSlicePitch},
                                                         ptr, {hostOrigin, hostRowPitch, hostSlicePitch},
                                                         region, hSignalEvent, waitEvents.size(), waitEvents.data());
        ret = synchronizeIfBlocking(*pCommandQueue, blockingWrite, ret, lock);

        return tracingScope.exit(L0ToClResultMapper(ret));
    });
}

cl_int CL_API_CALL clEnqueueFillBuffer(cl_command_queue commandQueue,
                                       cl_mem buffer,
                                       const void *pattern,
                                       size_t patternSize,
                                       size_t offset,
                                       size_t size,
                                       cl_uint numEventsInWaitList,
                                       const cl_event *eventWaitList,
                                       cl_event *event) {
    TRACING_ENTER(ClEnqueueFillBuffer, &commandQueue, &buffer, &pattern, &patternSize, &offset, &size, &numEventsInWaitList, &eventWaitList, &event);
    auto [retVal, pCommandQueue, pBuffer] = NEO::LEO::validateAndCast(
        std::make_tuple(commandQueue, NEO::LEO::BufferObj{buffer}),
        std::make_tuple(pattern, NEO::LEO::EventWaitList{eventWaitList, numEventsInWaitList}));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    return NEO::LEO::Event::appendWithEvents(tracingScope, numEventsInWaitList, eventWaitList, event, CL_COMMAND_FILL_BUFFER, pCommandQueue, [&, pCommandQueue = pCommandQueue, pBuffer = pBuffer](std::unique_lock<std::recursive_mutex> &, NEO::LEO::EventHandleSpan &waitEvents, ze_event_handle_t hSignalEvent) -> cl_int {
        cl_int tracingRetVal = L0ToClResultMapper(zeCommandListAppendMemoryFill(pCommandQueue->getL0Handle(),
                                                                                ptrOffset(pBuffer->getUsmPtr(), offset),
                                                                                pattern,
                                                                                patternSize,
                                                                                size,
                                                                                hSignalEvent,
                                                                                waitEvents.size(),
                                                                                waitEvents.data()));
        return tracingScope.exit(tracingRetVal);
    });
}

cl_int CL_API_CALL clEnqueueCopyBuffer(cl_command_queue commandQueue,
                                       cl_mem srcBuffer,
                                       cl_mem dstBuffer,
                                       size_t srcOffset,
                                       size_t dstOffset,
                                       size_t cb,
                                       cl_uint numEventsInWaitList,
                                       const cl_event *eventWaitList,
                                       cl_event *event) {
    TRACING_ENTER(ClEnqueueCopyBuffer, &commandQueue, &srcBuffer, &dstBuffer, &srcOffset, &dstOffset, &cb, &numEventsInWaitList, &eventWaitList, &event);
    auto [retVal, pCommandQueue, pSrcBuffer, pDstBuffer] = NEO::LEO::validateAndCast(
        std::make_tuple(commandQueue, NEO::LEO::BufferObj{srcBuffer}, NEO::LEO::BufferObj{dstBuffer}),
        std::make_tuple(NEO::LEO::EventWaitList{eventWaitList, numEventsInWaitList}));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    return NEO::LEO::Event::appendWithEvents(tracingScope, numEventsInWaitList, eventWaitList, event, CL_COMMAND_COPY_BUFFER, pCommandQueue, [&, pCommandQueue = pCommandQueue, pSrcBuffer = pSrcBuffer, pDstBuffer = pDstBuffer](std::unique_lock<std::recursive_mutex> &, NEO::LEO::EventHandleSpan &waitEvents, ze_event_handle_t hSignalEvent) -> cl_int {
        cl_int tracingRetVal = L0ToClResultMapper(zeCommandListAppendMemoryCopy(pCommandQueue->getL0Handle(),
                                                                                ptrOffset(pDstBuffer->getUsmPtr(), dstOffset),
                                                                                ptrOffset(pSrcBuffer->getUsmPtr(), srcOffset),
                                                                                cb,
                                                                                hSignalEvent,
                                                                                waitEvents.size(),
                                                                                waitEvents.data()));
        return tracingScope.exit(tracingRetVal);
    });
}

cl_int CL_API_CALL clEnqueueCopyBufferRect(cl_command_queue commandQueue,
                                           cl_mem srcBuffer,
                                           cl_mem dstBuffer,
                                           const size_t *srcOrigin,
                                           const size_t *dstOrigin,
                                           const size_t *region,
                                           size_t srcRowPitch,
                                           size_t srcSlicePitch,
                                           size_t dstRowPitch,
                                           size_t dstSlicePitch,
                                           cl_uint numEventsInWaitList,
                                           const cl_event *eventWaitList,
                                           cl_event *event) {
    TRACING_ENTER(ClEnqueueCopyBufferRect, &commandQueue, &srcBuffer, &dstBuffer, &srcOrigin, &dstOrigin, &region, &srcRowPitch, &srcSlicePitch, &dstRowPitch, &dstSlicePitch, &numEventsInWaitList, &eventWaitList, &event);
    auto [retVal, pCommandQueue, pSrcBuffer, pDstBuffer] = NEO::LEO::validateAndCast(
        std::make_tuple(commandQueue, NEO::LEO::BufferObj{srcBuffer}, NEO::LEO::BufferObj{dstBuffer}),
        std::make_tuple(NEO::LEO::EventWaitList{eventWaitList, numEventsInWaitList}));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    return NEO::LEO::Event::appendWithEvents(tracingScope, numEventsInWaitList, eventWaitList, event, CL_COMMAND_COPY_BUFFER_RECT, pCommandQueue, [&, pCommandQueue = pCommandQueue, pSrcBuffer = pSrcBuffer, pDstBuffer = pDstBuffer](std::unique_lock<std::recursive_mutex> &, NEO::LEO::EventHandleSpan &waitEvents, ze_event_handle_t hSignalEvent) -> cl_int {
        ze_result_t ret = NEO::LEO::appendMemoryCopyRect(pCommandQueue->getL0Handle(),
                                                         pDstBuffer->getUsmPtr(), {dstOrigin, dstRowPitch, dstSlicePitch},
                                                         pSrcBuffer->getUsmPtr(), {srcOrigin, srcRowPitch, srcSlicePitch},
                                                         region, hSignalEvent, waitEvents.size(), waitEvents.data());

        return tracingScope.exit(L0ToClResultMapper(ret));
    });
}

cl_int CL_API_CALL clEnqueueReadImage(cl_command_queue commandQueue,
                                      cl_mem image,
                                      cl_bool blockingRead,
                                      const size_t *origin,
                                      const size_t *region,
                                      size_t rowPitch,
                                      size_t slicePitch,
                                      void *ptr,
                                      cl_uint numEventsInWaitList,
                                      const cl_event *eventWaitList,
                                      cl_event *event) {
    TRACING_ENTER(ClEnqueueReadImage, &commandQueue, &image, &blockingRead, &origin, &region, &rowPitch, &slicePitch, &ptr, &numEventsInWaitList, &eventWaitList, &event);
    auto [retVal, pCommandQueue, pImage] = NEO::LEO::validateAndCast(
        std::make_tuple(commandQueue, NEO::LEO::ImageObj{image}),
        std::make_tuple(ptr, NEO::LEO::EventWaitList{eventWaitList, numEventsInWaitList}));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    if (pImage->readMemObjFlagsInvalid()) [[unlikely]] {
        return tracingScope.exit(CL_INVALID_OPERATION);
    }

    retVal = NEO::LEO::validateYuvOperationIfPacked(pImage->getOriginalFormat(), origin, region);
    if (retVal != CL_SUCCESS) {
        return tracingScope.exit(retVal);
    }

    return NEO::LEO::Event::appendWithEvents(tracingScope, numEventsInWaitList, eventWaitList, event, CL_COMMAND_READ_IMAGE, pCommandQueue, [&, pCommandQueue = pCommandQueue, pImage = pImage](std::unique_lock<std::recursive_mutex> &lock, NEO::LEO::EventHandleSpan &waitEvents, ze_event_handle_t hSignalEvent) -> cl_int {
        auto mipDesc = createZeImageRegionWithMipLevel(pImage, origin, region);
        auto l0Image = pImage->getL0Object();
        resolveHostPitchesForCustomPitchImage(l0Image->hasCustomPitch(), l0Image->getImageInfo().surfaceFormat->imageElementSizeInBytes, region, rowPitch, slicePitch);

        UNRECOVERABLE_IF(!NEO::LEO::fitsInUint32(rowPitch) || !NEO::LEO::fitsInUint32(slicePitch));

        migrateToQueue(*pImage, *pCommandQueue, waitEvents);
        ze_result_t ret = pCommandQueue->appendHostImageCopyToMemory(ptr,
                                                                     pImage->getL0Handle(pCommandQueue->getDevice()->getRootDeviceIndex()),
                                                                     &mipDesc,
                                                                     getL0ImageRowPitch(pImage->getClObjectType(), rowPitch, slicePitch),
                                                                     static_cast<uint32_t>(slicePitch),
                                                                     hSignalEvent,
                                                                     waitEvents.size(),
                                                                     waitEvents.data());
        ret = synchronizeIfBlocking(*pCommandQueue, blockingRead, ret, lock);

        return tracingScope.exit(L0ToClResultMapper(ret));
    });
}

cl_int CL_API_CALL clEnqueueWriteImage(cl_command_queue commandQueue,
                                       cl_mem image,
                                       cl_bool blockingWrite,
                                       const size_t *origin,
                                       const size_t *region,
                                       size_t inputRowPitch,
                                       size_t inputSlicePitch,
                                       const void *ptr,
                                       cl_uint numEventsInWaitList,
                                       const cl_event *eventWaitList,
                                       cl_event *event) {
    TRACING_ENTER(ClEnqueueWriteImage, &commandQueue, &image, &blockingWrite, &origin, &region, &inputRowPitch, &inputSlicePitch, &ptr, &numEventsInWaitList, &eventWaitList, &event);
    auto [retVal, pCommandQueue, pImage] = NEO::LEO::validateAndCast(
        std::make_tuple(commandQueue, NEO::LEO::ImageObj{image}),
        std::make_tuple(ptr, NEO::LEO::EventWaitList{eventWaitList, numEventsInWaitList}));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    return tracingScope.exit(enqueueWriteImage(*pCommandQueue, *pImage, blockingWrite, origin, region, inputRowPitch, inputSlicePitch, ptr, numEventsInWaitList, eventWaitList, event, CL_COMMAND_WRITE_IMAGE));
}

cl_int CL_API_CALL clEnqueueFillImage(cl_command_queue commandQueue,
                                      cl_mem image,
                                      const void *fillColor,
                                      const size_t *origin,
                                      const size_t *region,
                                      cl_uint numEventsInWaitList,
                                      const cl_event *eventWaitList,
                                      cl_event *event) {
    TRACING_ENTER(ClEnqueueFillImage, &commandQueue, &image, &fillColor, &origin, &region, &numEventsInWaitList, &eventWaitList, &event);
    auto [retVal, pCommandQueue, pImage] = NEO::LEO::validateAndCast(
        std::make_tuple(commandQueue, NEO::LEO::ImageObj{image}),
        std::make_tuple(fillColor, NEO::LEO::EventWaitList{eventWaitList, numEventsInWaitList}));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    retVal = NEO::LEO::validateImageRegionAndOrigin(origin, region, pImage->getClImageDesc());
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    return NEO::LEO::Event::appendWithEvents(tracingScope, numEventsInWaitList, eventWaitList, event, CL_COMMAND_FILL_IMAGE, pCommandQueue, [&, pCommandQueue = pCommandQueue, pImage = pImage](std::unique_lock<std::recursive_mutex> &, NEO::LEO::EventHandleSpan &waitEvents, ze_event_handle_t hSignalEvent) -> cl_int {
        if (pImage->getClObjectType() != CL_MEM_OBJECT_IMAGE1D_BUFFER) {
            migrateToQueue(*pImage, *pCommandQueue, waitEvents);
        }
        ze_result_t ret = pImage->appendFill(pCommandQueue->getL0Handle(), pCommandQueue->getDevice(), fillColor, origin, region,
                                             hSignalEvent, static_cast<uint32_t>(waitEvents.size()), waitEvents.data());

        return tracingScope.exit(L0ToClResultMapper(ret));
    });
}

cl_int CL_API_CALL clEnqueueCopyImage(cl_command_queue commandQueue,
                                      cl_mem srcImage,
                                      cl_mem dstImage,
                                      const size_t *srcOrigin,
                                      const size_t *dstOrigin,
                                      const size_t *region,
                                      cl_uint numEventsInWaitList,
                                      const cl_event *eventWaitList,
                                      cl_event *event) {
    TRACING_ENTER(ClEnqueueCopyImage, &commandQueue, &srcImage, &dstImage, &srcOrigin, &dstOrigin, &region, &numEventsInWaitList, &eventWaitList, &event);
    auto [retVal, pCommandQueue, pSrcImage, pDstImage] = NEO::LEO::validateAndCast(
        std::make_tuple(commandQueue, NEO::LEO::ImageObj{srcImage}, NEO::LEO::ImageObj{dstImage}),
        std::make_tuple(NEO::LEO::EventWaitList{eventWaitList, numEventsInWaitList}));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    retVal = NEO::LEO::validateImageCopy(pSrcImage->getOriginalFormat(), pDstImage->getOriginalFormat(), srcOrigin, dstOrigin, region);
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    return NEO::LEO::Event::appendWithEvents(tracingScope, numEventsInWaitList, eventWaitList, event, CL_COMMAND_COPY_IMAGE, pCommandQueue, [&, pCommandQueue = pCommandQueue, pSrcImage = pSrcImage, pDstImage = pDstImage](std::unique_lock<std::recursive_mutex> &, NEO::LEO::EventHandleSpan &waitEvents, ze_event_handle_t hSignalEvent) -> cl_int {
        auto srcMipDesc = createZeImageRegionWithMipLevel(pSrcImage, srcOrigin, region);
        auto dstMipDesc = createZeImageRegionWithMipLevel(pDstImage, dstOrigin, region);

        const auto copyImageRootDeviceIndex = pCommandQueue->getDevice()->getRootDeviceIndex();
        migrateToQueue(*pSrcImage, *pCommandQueue, waitEvents);
        migrateToQueue(*pDstImage, *pCommandQueue, waitEvents);
        ze_result_t ret = zeCommandListAppendImageCopyRegion(pCommandQueue->getL0Handle(),
                                                             pDstImage->getL0Handle(copyImageRootDeviceIndex),
                                                             pSrcImage->getL0Handle(copyImageRootDeviceIndex),
                                                             &dstMipDesc,
                                                             &srcMipDesc,
                                                             hSignalEvent,
                                                             waitEvents.size(),
                                                             waitEvents.data());
        return tracingScope.exit(L0ToClResultMapper(ret));
    });
}

cl_int CL_API_CALL clEnqueueCopyImageToBuffer(cl_command_queue commandQueue,
                                              cl_mem srcImage,
                                              cl_mem dstBuffer,
                                              const size_t *srcOrigin,
                                              const size_t *region,
                                              const size_t dstOffset,
                                              cl_uint numEventsInWaitList,
                                              const cl_event *eventWaitList,
                                              cl_event *event) {
    TRACING_ENTER(ClEnqueueCopyImageToBuffer, &commandQueue, &srcImage, &dstBuffer, &srcOrigin, &region, &dstOffset, &numEventsInWaitList, &eventWaitList, &event);
    auto [retVal, pCommandQueue, pSrcImage, pDstBuffer] = NEO::LEO::validateAndCast(
        std::make_tuple(commandQueue, NEO::LEO::ImageObj{srcImage}, NEO::LEO::BufferObj{dstBuffer}),
        std::make_tuple(NEO::LEO::EventWaitList{eventWaitList, numEventsInWaitList}));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    retVal = NEO::LEO::validateYuvOperationIfPacked(pSrcImage->getOriginalFormat(), srcOrigin, region);
    if (retVal != CL_SUCCESS) {
        return tracingScope.exit(retVal);
    }

    return NEO::LEO::Event::appendWithEvents(tracingScope, numEventsInWaitList, eventWaitList, event, CL_COMMAND_COPY_IMAGE_TO_BUFFER, pCommandQueue, [&, pCommandQueue = pCommandQueue, pSrcImage = pSrcImage, pDstBuffer = pDstBuffer](std::unique_lock<std::recursive_mutex> &, NEO::LEO::EventHandleSpan &waitEvents, ze_event_handle_t hSignalEvent) -> cl_int {
        auto mipDesc = createZeImageRegionWithMipLevel(pSrcImage, srcOrigin, region);

        migrateToQueue(*pSrcImage, *pCommandQueue, waitEvents);
        ze_result_t ret = pCommandQueue->appendImageCopyToBuffer(ptrOffset(pDstBuffer->getUsmPtr(), dstOffset),
                                                                 pSrcImage->getL0Handle(pCommandQueue->getDevice()->getRootDeviceIndex()),
                                                                 &mipDesc,
                                                                 hSignalEvent,
                                                                 static_cast<uint32_t>(waitEvents.size()),
                                                                 waitEvents.data());

        return tracingScope.exit(L0ToClResultMapper(ret));
    });
}

cl_int CL_API_CALL clEnqueueCopyBufferToImage(cl_command_queue commandQueue,
                                              cl_mem srcBuffer,
                                              cl_mem dstImage,
                                              size_t srcOffset,
                                              const size_t *dstOrigin,
                                              const size_t *region,
                                              cl_uint numEventsInWaitList,
                                              const cl_event *eventWaitList,
                                              cl_event *event) {
    TRACING_ENTER(ClEnqueueCopyBufferToImage, &commandQueue, &srcBuffer, &dstImage, &srcOffset, &dstOrigin, &region, &numEventsInWaitList, &eventWaitList, &event);
    auto [retVal, pCommandQueue, pSrcBuffer, pDstImage] = NEO::LEO::validateAndCast(
        std::make_tuple(commandQueue, NEO::LEO::BufferObj{srcBuffer}, NEO::LEO::ImageObj{dstImage}),
        std::make_tuple(NEO::LEO::EventWaitList{eventWaitList, numEventsInWaitList}));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    retVal = NEO::LEO::validateYuvOperationIfPacked(pDstImage->getOriginalFormat(), dstOrigin, region);
    if (retVal != CL_SUCCESS) {
        return tracingScope.exit(retVal);
    }

    return NEO::LEO::Event::appendWithEvents(tracingScope, numEventsInWaitList, eventWaitList, event, CL_COMMAND_COPY_BUFFER_TO_IMAGE, pCommandQueue, [&, pCommandQueue = pCommandQueue, pSrcBuffer = pSrcBuffer, pDstImage = pDstImage](std::unique_lock<std::recursive_mutex> &, NEO::LEO::EventHandleSpan &waitEvents, ze_event_handle_t hSignalEvent) -> cl_int {
        auto mipDesc = createZeImageRegionWithMipLevel(pDstImage, dstOrigin, region);

        migrateToQueue(*pDstImage, *pCommandQueue, waitEvents);
        ze_result_t ret = pCommandQueue->appendBufferCopyToImage(pDstImage->getL0Handle(pCommandQueue->getDevice()->getRootDeviceIndex()),
                                                                 ptrOffset(pSrcBuffer->getUsmPtr(), srcOffset),
                                                                 &mipDesc,
                                                                 hSignalEvent,
                                                                 static_cast<uint32_t>(waitEvents.size()),
                                                                 waitEvents.data());

        return tracingScope.exit(L0ToClResultMapper(ret));
    });
}

void *CL_API_CALL clEnqueueMapBuffer(cl_command_queue commandQueue,
                                     cl_mem buffer,
                                     cl_bool blockingMap,
                                     cl_map_flags mapFlags,
                                     size_t offset,
                                     size_t cb,
                                     cl_uint numEventsInWaitList,
                                     const cl_event *eventWaitList,
                                     cl_event *event,
                                     cl_int *errcodeRet) {
    TRACING_ENTER(ClEnqueueMapBuffer, &commandQueue, &buffer, &blockingMap, &mapFlags, &offset, &cb, &numEventsInWaitList, &eventWaitList, &event, &errcodeRet);
    ErrorCodeHelper errcodeHelper(errcodeRet, CL_SUCCESS);

    auto [retVal, pCommandQueue, pBuffer] = NEO::LEO::validateAndCast(
        std::make_tuple(commandQueue, NEO::LEO::BufferObj{buffer}),
        std::make_tuple(NEO::LEO::EventWaitList{eventWaitList, numEventsInWaitList}));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        errcodeHelper.set(retVal);
        return tracingScope.exit(nullptr);
    }

    if (pBuffer->mapMemObjFlagsInvalid(mapFlags)) [[unlikely]] {
        errcodeHelper.set(CL_INVALID_OPERATION);
        return tracingScope.exit(nullptr);
    }

    if ((pBuffer->getCpuPtr() != pBuffer->getUsmPtr() && !pBuffer->isZeroCopy()) || pBuffer->getUsesSvm()) {
        if (!pBuffer->getCpuPtr()) {
            errcodeHelper.set(pBuffer->createMapAllocation());
            if (errcodeHelper.localErrcode != CL_SUCCESS) {
                return tracingScope.exit(nullptr);
            }
        }
        if (pBuffer->getUsesSvm()) {
            errcodeHelper.set(enqueueSvmMap(*pCommandQueue, false, mapFlags, ptrOffset(pBuffer->getCpuPtr(), offset), cb, numEventsInWaitList, eventWaitList, event, CL_COMMAND_MAP_BUFFER));
        } else if (NEO::isValueSet(mapFlags, CL_MAP_WRITE_INVALIDATE_REGION)) {
            errcodeHelper.set(enqueueBarrier(*pCommandQueue, numEventsInWaitList, eventWaitList, event, CL_COMMAND_MAP_BUFFER));
        } else {
            errcodeHelper.set(NEO::LEO::Event::appendWithEvents(numEventsInWaitList, eventWaitList, event, CL_COMMAND_MAP_BUFFER, pCommandQueue, [&, pCommandQueue = pCommandQueue, pBuffer = pBuffer](std::unique_lock<std::recursive_mutex> &, NEO::LEO::EventHandleSpan &waitEvents, ze_event_handle_t hSignalEvent) -> cl_int {
                return L0ToClResultMapper(pCommandQueue->appendHostMemoryCopy(ptrOffset(pBuffer->getCpuPtr(), offset),
                                                                              ptrOffset(pBuffer->getUsmPtr(), offset),
                                                                              cb,
                                                                              hSignalEvent,
                                                                              waitEvents.size(),
                                                                              waitEvents.data()));
            }));
        }
    } else {
        errcodeHelper.set(enqueueBarrier(*pCommandQueue, numEventsInWaitList, eventWaitList, event, CL_COMMAND_MAP_BUFFER));
    }

    if (errcodeHelper.localErrcode != CL_SUCCESS) {
        return tracingScope.exit(nullptr);
    }

    NEO::LEO::MemObjSizeArray sizes{cb, 0, 0};
    NEO::LEO::MemObjOffsetArray offsets{offset, 0, 0};
    if (!pBuffer->getMapOperationsHandler().add(ptrOffset(pBuffer->getCpuPtr(), offset), cb, mapFlags, sizes, offsets)) {
        errcodeHelper.set(CL_INVALID_OPERATION);
        return tracingScope.exit(nullptr);
    }

    if (blockingMap) {
        errcodeHelper.set(L0ToClResultMapper(pCommandQueue->finish()));
    }

    return tracingScope.exit(ptrOffset(pBuffer->getCpuPtr(), offset));
}

void *CL_API_CALL clEnqueueMapImage(cl_command_queue commandQueue,
                                    cl_mem image,
                                    cl_bool blockingMap,
                                    cl_map_flags mapFlags,
                                    const size_t *origin,
                                    const size_t *region,
                                    size_t *imageRowPitch,
                                    size_t *imageSlicePitch,
                                    cl_uint numEventsInWaitList,
                                    const cl_event *eventWaitList,
                                    cl_event *event,
                                    cl_int *errcodeRet) {
    TRACING_ENTER(ClEnqueueMapImage, &commandQueue, &image, &blockingMap, &mapFlags, &origin, &region, &imageRowPitch, &imageSlicePitch, &numEventsInWaitList, &eventWaitList, &event, &errcodeRet);
    ErrorCodeHelper errcodeHelper(errcodeRet, CL_SUCCESS);

    auto [retVal, pCommandQueue, pImage] = NEO::LEO::validateAndCast(
        std::make_tuple(commandQueue, NEO::LEO::ImageObj{image}),
        std::make_tuple(NEO::LEO::EventWaitList{eventWaitList, numEventsInWaitList}));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        errcodeHelper.set(retVal);
        return tracingScope.exit(nullptr);
    }

    if (pImage->mapMemObjFlagsInvalid(mapFlags)) [[unlikely]] {
        errcodeHelper.set(CL_INVALID_OPERATION);
        return tracingScope.exit(nullptr);
    }

    const uint32_t mipLevel = getOclMipLevel(pImage, origin);
    if (mipLevel >= std::max(pImage->getL0Object()->getImageInfo().imgDesc.numMipLevels, 1u)) [[unlikely]] {
        errcodeHelper.set(CL_INVALID_MIP_LEVEL);
        return tracingScope.exit(nullptr);
    }

    retVal = NEO::LEO::validateYuvOperationIfPacked(pImage->getOriginalFormat(), origin, region);
    if (retVal != CL_SUCCESS) {
        errcodeHelper.set(retVal);
        return tracingScope.exit(nullptr);
    }
    {
        auto memObjLock = pImage->takeOwnership();
        if (!pImage->getCpuPtr()) {
            ze_relaxed_allocation_limits_exp_desc_t relaxedSizeDesc{ZE_STRUCTURE_TYPE_RELAXED_ALLOCATION_LIMITS_EXP_DESC, nullptr, ZE_RELAXED_ALLOCATION_LIMITS_EXP_FLAG_MAX_SIZE};
            ze_host_mem_alloc_desc_t hostDesc{ZE_STRUCTURE_TYPE_HOST_MEM_ALLOC_DESC, &relaxedSizeDesc, 0};
            void *cpuPtr = nullptr;
            errcodeHelper.set(L0ToClResultMapper(zeMemAllocHost(pCommandQueue->getL0Object()->getCmdListContext(),
                                                                &hostDesc,
                                                                pImage->getHostptrSize(),
                                                                1,
                                                                &cpuPtr)));
            pImage->setCpuPtr(cpuPtr);
            if (errcodeHelper.localErrcode != CL_SUCCESS) {
                return tracingScope.exit(nullptr);
            }
        }
    }

    NEO::LEO::MemObjSizeArray sizes{region[0], region[1], region[2]};
    NEO::LEO::MemObjOffsetArray offsets{origin[0], origin[1], origin[2]};

    const auto mipLevelHostLayout = pImage->getMipLevelHostLayout(mipLevel);
    const size_t size = pImage->calculateHostPtrSizeForImage(sizes, mipLevelHostLayout);
    const size_t offset = pImage->calculateHostPtrOffsetForImage(offsets, mipLevelHostLayout);
    const size_t hostRowPitch = mipLevelHostLayout.rowPitch;
    const size_t hostSlicePitch = mipLevelHostLayout.slicePitch;

    if (NEO::isValueSet(mapFlags, CL_MAP_WRITE_INVALIDATE_REGION)) {
        errcodeHelper.set(enqueueBarrier(*pCommandQueue, numEventsInWaitList, eventWaitList, event, CL_COMMAND_MAP_IMAGE));
    } else {
        errcodeHelper.set(NEO::LEO::Event::appendWithEvents(numEventsInWaitList, eventWaitList, event, CL_COMMAND_MAP_IMAGE, pCommandQueue, [&, pCommandQueue = pCommandQueue, pImage = pImage](std::unique_lock<std::recursive_mutex> &lock, NEO::LEO::EventHandleSpan &waitEvents, ze_event_handle_t hSignalEvent) -> cl_int {
            auto mipDesc = createZeImageRegionWithMipLevel(pImage, origin, region);

            const auto mapRowPitch = static_cast<uint32_t>(hostRowPitch);
            const auto mapSlicePitch = static_cast<uint32_t>(hostSlicePitch);

            migrateToQueue(*pImage, *pCommandQueue, waitEvents);
            cl_int appendResult = L0ToClResultMapper(pCommandQueue->appendHostImageCopyToMemory(ptrOffset(pImage->getCpuPtr(), offset),
                                                                                                pImage->getL0Handle(pCommandQueue->getDevice()->getRootDeviceIndex()),
                                                                                                &mipDesc,
                                                                                                getL0ImageRowPitch(pImage->getClObjectType(), mapRowPitch, mapSlicePitch),
                                                                                                mapSlicePitch,
                                                                                                hSignalEvent,
                                                                                                waitEvents.size(),
                                                                                                waitEvents.data()));
            lock.unlock();
            if (blockingMap && appendResult == CL_SUCCESS) {
                appendResult = L0ToClResultMapper(pCommandQueue->finish());
            }
            return appendResult;
        }));
    }
    if (errcodeHelper.localErrcode != CL_SUCCESS) {
        return tracingScope.exit(nullptr);
    }

    if (!pImage->getMapOperationsHandler().add(ptrOffset(pImage->getCpuPtr(), offset), size, mapFlags, sizes, offsets, mipLevel)) {
        errcodeHelper.set(CL_INVALID_OPERATION);
        return tracingScope.exit(nullptr);
    }

    if (imageRowPitch) {
        *imageRowPitch = hostRowPitch;
    }

    if (imageSlicePitch) {
        *imageSlicePitch = hostSlicePitch;
    }

    return tracingScope.exit(ptrOffset(pImage->getCpuPtr(), offset));
}

cl_int CL_API_CALL clEnqueueUnmapMemObject(cl_command_queue commandQueue,
                                           cl_mem memObj,
                                           void *mappedPtr,
                                           cl_uint numEventsInWaitList,
                                           const cl_event *eventWaitList,
                                           cl_event *event) {
    TRACING_ENTER(ClEnqueueUnmapMemObject, &commandQueue, &memObj, &mappedPtr, &numEventsInWaitList, &eventWaitList, &event);
    auto [retVal, pCommandQueue, pMemObj] = NEO::LEO::validateAndCast(
        std::make_tuple(commandQueue, memObj),
        std::make_tuple(NEO::LEO::EventWaitList{eventWaitList, numEventsInWaitList}));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    NEO::LEO::MapInfo mapInfo{};
    if (!pMemObj->getMapOperationsHandler().remove(mappedPtr, mapInfo)) [[unlikely]] {
        return tracingScope.exit(CL_INVALID_VALUE);
    }

    if (pMemObj->isImage()) {
        auto pImage = static_cast<NEO::LEO::Image *>(pMemObj);

        if (mapInfo.readOnly) {
            return tracingScope.exit(enqueueBarrier(*pCommandQueue, numEventsInWaitList, eventWaitList, event, CL_COMMAND_UNMAP_MEM_OBJECT));
        }

        size_t origin[4] = {mapInfo.offset[0], mapInfo.offset[1], mapInfo.offset[2], 0};
        size_t region[3] = {mapInfo.size[0], mapInfo.size[1], mapInfo.size[2]};

        if (mapInfo.mipLevel != 0) {
            origin[getMipLevelOriginIndex(pImage->getClObjectType())] = mapInfo.mipLevel;
        }

        const auto mipLevelHostLayout = pImage->getMipLevelHostLayout(mapInfo.mipLevel);
        return tracingScope.exit(enqueueWriteImage(*pCommandQueue,
                                                   *pImage,
                                                   false,
                                                   origin,
                                                   region,
                                                   mipLevelHostLayout.rowPitch,
                                                   mipLevelHostLayout.slicePitch,
                                                   mappedPtr,
                                                   numEventsInWaitList,
                                                   eventWaitList,
                                                   event,
                                                   CL_COMMAND_UNMAP_MEM_OBJECT));
    } else {
        auto pBuffer = static_cast<NEO::LEO::Buffer *>(pMemObj);

        if (pBuffer->getUsesSvm()) {
            return tracingScope.exit(enqueueSvmUnmap(*pCommandQueue, mappedPtr, numEventsInWaitList, eventWaitList, event, CL_COMMAND_UNMAP_MEM_OBJECT));
        } else if (pBuffer->getCpuPtr() != pBuffer->getUsmPtr() && !pBuffer->isZeroCopy() && !mapInfo.readOnly) {
            auto mappedOffset = mapInfo.offset[0];
            auto mappedSize = mapInfo.ptrLength;
            return tracingScope.exit(enqueueWriteBuffer(*pCommandQueue, *pBuffer, false, mappedOffset, mappedSize, mappedPtr, numEventsInWaitList, eventWaitList, event, CL_COMMAND_UNMAP_MEM_OBJECT));
        } else {
            return tracingScope.exit(enqueueBarrier(*pCommandQueue, numEventsInWaitList, eventWaitList, event, CL_COMMAND_UNMAP_MEM_OBJECT));
        }
    }
}

cl_int CL_API_CALL clEnqueueMigrateMemObjects(cl_command_queue commandQueue,
                                              cl_uint numMemObjects,
                                              const cl_mem *memObjects,
                                              cl_mem_migration_flags flags,
                                              cl_uint numEventsInWaitList,
                                              const cl_event *eventWaitList,
                                              cl_event *event) {
    TRACING_ENTER(ClEnqueueMigrateMemObjects, &commandQueue, &numMemObjects, &memObjects, &flags, &numEventsInWaitList, &eventWaitList, &event);
    auto [retVal, pCommandQueue] = NEO::LEO::validateAndCast(std::make_tuple(commandQueue), std::make_tuple(NEO::LEO::MemObjList{memObjects, numMemObjects}, NEO::LEO::EventWaitList{eventWaitList, numEventsInWaitList}));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    if (numMemObjects == 0) {
        return tracingScope.exit(CL_INVALID_VALUE);
    }

    constexpr cl_mem_migration_flags allValidFlags = CL_MIGRATE_MEM_OBJECT_CONTENT_UNDEFINED | CL_MIGRATE_MEM_OBJECT_HOST;

    if ((flags & (~allValidFlags)) != 0) [[unlikely]] {
        return tracingScope.exit(CL_INVALID_VALUE);
    }

    return NEO::LEO::Event::appendWithEvents(tracingScope, numEventsInWaitList, eventWaitList, event, CL_COMMAND_MIGRATE_MEM_OBJECTS, pCommandQueue, [&, pCommandQueue = pCommandQueue](std::unique_lock<std::recursive_mutex> &, NEO::LEO::EventHandleSpan &waitEvents, ze_event_handle_t hSignalEvent) -> cl_int {
        return tracingScope.exit(appendBarrier(*pCommandQueue, hSignalEvent, waitEvents));
    });
}

cl_int CL_API_CALL clEnqueueNDRangeKernel(cl_command_queue commandQueue,
                                          cl_kernel kernel,
                                          cl_uint workDim,
                                          const size_t *globalWorkOffset,
                                          const size_t *globalWorkSize,
                                          const size_t *localWorkSize,
                                          cl_uint numEventsInWaitList,
                                          const cl_event *eventWaitList,
                                          cl_event *event) {
    TRACING_ENTER(ClEnqueueNdRangeKernel, &commandQueue, &kernel, &workDim, &globalWorkOffset, &globalWorkSize, &localWorkSize, &numEventsInWaitList, &eventWaitList, &event);
    auto [retVal, pCommandQueue, pKernel] = NEO::LEO::validateAndCast(std::make_tuple(commandQueue, kernel), std::make_tuple(NEO::LEO::EventWaitList{eventWaitList, numEventsInWaitList}));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    return tracingScope.exit(enqueueNDRangeKernel(*pCommandQueue, *pKernel, workDim, globalWorkOffset, globalWorkSize, localWorkSize, numEventsInWaitList, eventWaitList, event, CL_COMMAND_NDRANGE_KERNEL));
}

cl_int CL_API_CALL clEnqueueWaitForEvents(cl_command_queue commandQueue,
                                          cl_uint numEvents,
                                          const cl_event *eventList) {
    TRACING_ENTER(ClEnqueueWaitForEvents, &commandQueue, &numEvents, &eventList);
    auto [retVal, pCommandQueue] = NEO::LEO::validateAndCast(std::make_tuple(commandQueue), std::make_tuple(NEO::LEO::EventWaitList{eventList, numEvents}));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    if (pCommandQueue->getContext()->isTerminated()) [[unlikely]] {
        return tracingScope.exit(CL_EXEC_STATUS_ERROR_FOR_EVENTS_IN_WAIT_LIST);
    }
    auto lock = pCommandQueue->takeOwnership();
    auto waitEvents = pCommandQueue->storeDependencies(numEvents, eventList);
    return tracingScope.exit(L0ToClResultMapper(zeCommandListAppendWaitOnEvents(pCommandQueue->getL0Handle(), waitEvents.size(), waitEvents.data())));
}

cl_int CL_API_CALL clEnqueueMarkerWithWaitList(cl_command_queue commandQueue,
                                               cl_uint numEventsInWaitList,
                                               const cl_event *eventWaitList,
                                               cl_event *event) {
    TRACING_ENTER(ClEnqueueMarkerWithWaitList, &commandQueue, &numEventsInWaitList, &eventWaitList, &event);
    auto [retVal, pCommandQueue] = NEO::LEO::validateAndCast(std::make_tuple(commandQueue), std::make_tuple(NEO::LEO::EventWaitList{eventWaitList, numEventsInWaitList}));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    return tracingScope.exit(enqueueBarrier(*pCommandQueue, numEventsInWaitList, eventWaitList, event, CL_COMMAND_MARKER));
}

cl_int CL_API_CALL clEnqueueBarrierWithWaitList(cl_command_queue commandQueue,
                                                cl_uint numEventsInWaitList,
                                                const cl_event *eventWaitList,
                                                cl_event *event) {
    TRACING_ENTER(ClEnqueueBarrierWithWaitList, &commandQueue, &numEventsInWaitList, &eventWaitList, &event);
    auto [retVal, pCommandQueue] = NEO::LEO::validateAndCast(std::make_tuple(commandQueue), std::make_tuple(NEO::LEO::EventWaitList{eventWaitList, numEventsInWaitList}));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    return tracingScope.exit(enqueueBarrier(*pCommandQueue, numEventsInWaitList, eventWaitList, event, CL_COMMAND_BARRIER));
}

cl_int CL_API_CALL clEnqueueSVMMigrateMem(cl_command_queue commandQueue,
                                          cl_uint numSvmPointers,
                                          const void **svmPointers,
                                          const size_t *sizes,
                                          const cl_mem_migration_flags flags,
                                          cl_uint numEventsInWaitList,
                                          const cl_event *eventWaitList,
                                          cl_event *event) {
    TRACING_ENTER(ClEnqueueSvmMigrateMem, &commandQueue, &numSvmPointers, &svmPointers, &sizes, &flags, &numEventsInWaitList, &eventWaitList, &event);
    auto [retVal, pCommandQueue] = NEO::LEO::validateAndCast(std::make_tuple(commandQueue), std::make_tuple(NEO::LEO::EventWaitList{eventWaitList, numEventsInWaitList}));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    return NEO::LEO::Event::appendWithEvents(tracingScope, numEventsInWaitList, eventWaitList, event, CL_COMMAND_SVM_MIGRATE_MEM, pCommandQueue, [&, pCommandQueue = pCommandQueue](std::unique_lock<std::recursive_mutex> &, NEO::LEO::EventHandleSpan &waitEvents, ze_event_handle_t hSignalEvent) -> cl_int {
        return tracingScope.exit(appendBarrier(*pCommandQueue, hSignalEvent, waitEvents));
    });
}

cl_int CL_API_CALL clEnqueueSVMFree(cl_command_queue commandQueue,
                                    cl_uint numSvmPointers,
                                    void *svmPointers[],
                                    void(CL_CALLBACK *pfnFreeFunc)(cl_command_queue queue,
                                                                   cl_uint numSvmPointers,
                                                                   void *svmPointers[],
                                                                   void *userData),
                                    void *userData,
                                    cl_uint numEventsInWaitList,
                                    const cl_event *eventWaitList,
                                    cl_event *event) {
    TRACING_ENTER(ClEnqueueSvmFree, &commandQueue, &numSvmPointers, &svmPointers, &pfnFreeFunc, &userData, &numEventsInWaitList, &eventWaitList, &event);
    auto [retVal, pCommandQueue] = NEO::LEO::validateAndCast(std::make_tuple(commandQueue), std::make_tuple(NEO::LEO::EventWaitList{eventWaitList, numEventsInWaitList}));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    if (numSvmPointers == 0 || svmPointers == nullptr) [[unlikely]] {
        return tracingScope.exit(CL_INVALID_VALUE);
    }

    cl_event evntForCallback = nullptr;
    bool ownsEventDeletion = false;
    if (event == nullptr) {
        ownsEventDeletion = true;
        event = &evntForCallback;
    }

    retVal = enqueueBarrier(*pCommandQueue, numEventsInWaitList, eventWaitList, event, CL_COMMAND_SVM_FREE);
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    struct ClEnqueueSVMFreeUserData {
        cl_command_queue commandQueue = nullptr;

        void(CL_CALLBACK *pfnFreeFunc)(cl_command_queue queue,
                                       cl_uint numSvmPointers,
                                       void *svmPointers[],
                                       void *userData) = nullptr;
        void *userData = nullptr;

        StackVec<void *, 8> svmPointers{};

        bool ownsEventDeletion = false;
    };
    auto clEnqueueSVMFreeUserData = new ClEnqueueSVMFreeUserData{commandQueue, pfnFreeFunc, userData,
                                                                 StackVec<void *, 8>(svmPointers, svmPointers + numSvmPointers),
                                                                 ownsEventDeletion};

    auto clEnqueueSVMFreeCallbackWrapper = [](cl_event event, cl_int, void *userData) {
        auto clEnqueueSVMFreeUserData = static_cast<ClEnqueueSVMFreeUserData *>(userData);

        auto pEvent = NEO::LEO::castToObject<NEO::LEO::Event>(event);

        if (clEnqueueSVMFreeUserData->pfnFreeFunc) {
            clEnqueueSVMFreeUserData->pfnFreeFunc(clEnqueueSVMFreeUserData->commandQueue, static_cast<cl_uint>(clEnqueueSVMFreeUserData->svmPointers.size()), clEnqueueSVMFreeUserData->svmPointers.begin(), clEnqueueSVMFreeUserData->userData);
        } else {
            for (auto svmPointer : clEnqueueSVMFreeUserData->svmPointers) {
                memFree(*pEvent->getContext(), svmPointer, false);
            }
        }

        if (clEnqueueSVMFreeUserData->ownsEventDeletion) {
            pEvent->decRefApi();
        }

        delete clEnqueueSVMFreeUserData;
    };

    return tracingScope.exit(setEventCallback(*NEO::LEO::castToObject<NEO::LEO::Event>(*event), CL_COMPLETE, clEnqueueSVMFreeCallbackWrapper, clEnqueueSVMFreeUserData));
}

CL_API_ENTRY cl_int CL_API_CALL clEnqueueMemsetINTEL(
    cl_command_queue commandQueue,
    void *dstPtr,
    cl_int value,
    size_t size,
    cl_uint numEventsInWaitList,
    const cl_event *eventWaitList,
    cl_event *event) {
    TRACING_ENTER(ClEnqueueMemsetINTEL, &commandQueue, &dstPtr, &value, &size, &numEventsInWaitList, &eventWaitList, &event);
    auto [retVal, pCommandQueue] = NEO::LEO::validateAndCast(std::make_tuple(commandQueue), std::make_tuple(dstPtr, NEO::LEO::EventWaitList{eventWaitList, numEventsInWaitList}));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    return NEO::LEO::Event::appendWithEvents(tracingScope, numEventsInWaitList, eventWaitList, event, CL_COMMAND_MEMSET_INTEL, pCommandQueue, [&, pCommandQueue = pCommandQueue](std::unique_lock<std::recursive_mutex> &, NEO::LEO::EventHandleSpan &waitEvents, ze_event_handle_t hSignalEvent) -> cl_int {
        cl_int tracingRetVal = L0ToClResultMapper(zeCommandListAppendMemoryFill(pCommandQueue->getL0Handle(),
                                                                                dstPtr,
                                                                                &value,
                                                                                1u,
                                                                                size,
                                                                                hSignalEvent,
                                                                                waitEvents.size(),
                                                                                waitEvents.data()));
        return tracingScope.exit(tracingRetVal);
    });
}

CL_API_ENTRY cl_int CL_API_CALL clEnqueueMemFillINTEL(
    cl_command_queue commandQueue,
    void *dstPtr,
    const void *pattern,
    size_t patternSize,
    size_t size,
    cl_uint numEventsInWaitList,
    const cl_event *eventWaitList,
    cl_event *event) {
    TRACING_ENTER(ClEnqueueMemFillINTEL, &commandQueue, &dstPtr, &pattern, &patternSize, &size, &numEventsInWaitList, &eventWaitList, &event);
    auto [retVal, pCommandQueue] = NEO::LEO::validateAndCast(std::make_tuple(commandQueue), std::make_tuple(dstPtr, pattern, NEO::LEO::EventWaitList{eventWaitList, numEventsInWaitList}));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    return tracingScope.exit(enqueueMemFill(*pCommandQueue, dstPtr, pattern, patternSize, size, numEventsInWaitList, eventWaitList, event, CL_COMMAND_MEMFILL_INTEL));
}

CL_API_ENTRY cl_int CL_API_CALL clEnqueueMemcpyINTEL(
    cl_command_queue commandQueue,
    cl_bool blocking,
    void *dstPtr,
    const void *srcPtr,
    size_t size,
    cl_uint numEventsInWaitList,
    const cl_event *eventWaitList,
    cl_event *event) {
    TRACING_ENTER(ClEnqueueMemcpyINTEL, &commandQueue, &blocking, &dstPtr, &srcPtr, &size, &numEventsInWaitList, &eventWaitList, &event);
    auto [retVal, pCommandQueue] = NEO::LEO::validateAndCast(std::make_tuple(commandQueue), std::make_tuple(dstPtr, srcPtr, NEO::LEO::EventWaitList{eventWaitList, numEventsInWaitList}));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    return tracingScope.exit(enqueueMemcpy(*pCommandQueue, blocking, dstPtr, srcPtr, size, numEventsInWaitList, eventWaitList, event, CL_COMMAND_MEMCPY_INTEL));
}

cl_int CL_API_CALL clEnqueueTask(cl_command_queue commandQueue,
                                 cl_kernel kernel,
                                 cl_uint numEventsInWaitList,
                                 const cl_event *eventWaitList,
                                 cl_event *event) {
    TRACING_ENTER(ClEnqueueTask, &commandQueue, &kernel, &numEventsInWaitList, &eventWaitList, &event);
    auto [retVal, pCommandQueue, pKernel] = NEO::LEO::validateAndCast(std::make_tuple(commandQueue, kernel), std::make_tuple(NEO::LEO::EventWaitList{eventWaitList, numEventsInWaitList}));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    const size_t globalWorkOffset = 0;
    const size_t globalWorkSize = 1u;
    const size_t localWorkSize = 1u;
    return tracingScope.exit(enqueueNDRangeKernel(*pCommandQueue, *pKernel, 1, &globalWorkOffset, &globalWorkSize, &localWorkSize, numEventsInWaitList, eventWaitList, event, CL_COMMAND_NDRANGE_KERNEL));
}

cl_int CL_API_CALL clEnqueueNativeKernel(cl_command_queue commandQueue,
                                         void(CL_CALLBACK *userFunc)(void *),
                                         void *args,
                                         size_t cbArgs,
                                         cl_uint numMemObjects,
                                         const cl_mem *memList,
                                         const void **argsMemLoc,
                                         cl_uint numEventsInWaitList,
                                         const cl_event *eventWaitList,
                                         cl_event *event) {
    TRACING_ENTER(ClEnqueueNativeKernel, &commandQueue, &userFunc, &args, &cbArgs, &numMemObjects, &memList, &argsMemLoc, &numEventsInWaitList, &eventWaitList, &event);
    return tracingScope.exit(CL_INVALID_OPERATION);
}

cl_int CL_API_CALL clEnqueueMarker(cl_command_queue commandQueue,
                                   cl_event *event) {
    TRACING_ENTER(ClEnqueueMarker, &commandQueue, &event);
    auto [retVal, pCommandQueue] = NEO::LEO::validateAndCast(std::make_tuple(commandQueue));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    return tracingScope.exit(enqueueBarrier(*pCommandQueue, 0, nullptr, event, CL_COMMAND_MARKER));
}

cl_int CL_API_CALL clEnqueueBarrier(cl_command_queue commandQueue) {
    TRACING_ENTER(ClEnqueueBarrier, &commandQueue);
    auto [retVal, pCommandQueue] = NEO::LEO::validateAndCast(std::make_tuple(commandQueue));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    return tracingScope.exit(enqueueBarrier(*pCommandQueue, 0, nullptr, nullptr, CL_COMMAND_BARRIER));
}

cl_int CL_API_CALL clEnqueueSVMMemcpy(cl_command_queue commandQueue,
                                      cl_bool blockingCopy,
                                      void *dstPtr,
                                      const void *srcPtr,
                                      size_t size,
                                      cl_uint numEventsInWaitList,
                                      const cl_event *eventWaitList,
                                      cl_event *event) {
    TRACING_ENTER(ClEnqueueSvmMemcpy, &commandQueue, &blockingCopy, &dstPtr, &srcPtr, &size, &numEventsInWaitList, &eventWaitList, &event);
    auto [retVal, pCommandQueue] = NEO::LEO::validateAndCast(std::make_tuple(commandQueue), std::make_tuple(dstPtr, srcPtr, NEO::LEO::EventWaitList{eventWaitList, numEventsInWaitList}));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    return tracingScope.exit(enqueueMemcpy(*pCommandQueue, blockingCopy, dstPtr, srcPtr, size, numEventsInWaitList, eventWaitList, event, CL_COMMAND_SVM_MEMCPY));
}

cl_int CL_API_CALL clEnqueueSVMMemFill(cl_command_queue commandQueue,
                                       void *svmPtr,
                                       const void *pattern,
                                       size_t patternSize,
                                       size_t size,
                                       cl_uint numEventsInWaitList,
                                       const cl_event *eventWaitList,
                                       cl_event *event) {
    TRACING_ENTER(ClEnqueueSvmMemFill, &commandQueue, &svmPtr, &pattern, &patternSize, &size, &numEventsInWaitList, &eventWaitList, &event);
    auto [retVal, pCommandQueue] = NEO::LEO::validateAndCast(std::make_tuple(commandQueue), std::make_tuple(svmPtr, pattern, NEO::LEO::EventWaitList{eventWaitList, numEventsInWaitList}));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    return tracingScope.exit(enqueueMemFill(*pCommandQueue, svmPtr, pattern, patternSize, size, numEventsInWaitList, eventWaitList, event, CL_COMMAND_SVM_MEMFILL));
}

cl_int CL_API_CALL clEnqueueSVMMap(cl_command_queue commandQueue,
                                   cl_bool blockingMap,
                                   cl_map_flags mapFlags,
                                   void *svmPtr,
                                   size_t size,
                                   cl_uint numEventsInWaitList,
                                   const cl_event *eventWaitList,
                                   cl_event *event) {
    TRACING_ENTER(ClEnqueueSvmMap, &commandQueue, &blockingMap, &mapFlags, &svmPtr, &size, &numEventsInWaitList, &eventWaitList, &event);
    auto [retVal, pCommandQueue] = NEO::LEO::validateAndCast(std::make_tuple(commandQueue), std::make_tuple(NEO::LEO::EventWaitList{eventWaitList, numEventsInWaitList}));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    return tracingScope.exit(enqueueSvmMap(*pCommandQueue, blockingMap, mapFlags, svmPtr, size, numEventsInWaitList, eventWaitList, event, CL_COMMAND_SVM_MAP));
}

cl_int CL_API_CALL clEnqueueSVMUnmap(cl_command_queue commandQueue,
                                     void *svmPtr,
                                     cl_uint numEventsInWaitList,
                                     const cl_event *eventWaitList,
                                     cl_event *event) {
    TRACING_ENTER(ClEnqueueSvmUnmap, &commandQueue, &svmPtr, &numEventsInWaitList, &eventWaitList, &event);
    auto [retVal, pCommandQueue] = NEO::LEO::validateAndCast(std::make_tuple(commandQueue), std::make_tuple(NEO::LEO::EventWaitList{eventWaitList, numEventsInWaitList}));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    return tracingScope.exit(enqueueSvmUnmap(*pCommandQueue, svmPtr, numEventsInWaitList, eventWaitList, event, CL_COMMAND_SVM_UNMAP));
}

CL_API_ENTRY cl_int CL_API_CALL clEnqueueVerifyMemoryINTEL(
    cl_command_queue commandQueue,
    const void *allocationPtr,
    const void *expectedData,
    size_t sizeOfComparison,
    cl_uint comparisonMode) {
    TRACING_ENTER(ClEnqueueVerifyMemoryINTEL, &commandQueue, &allocationPtr, &expectedData, &sizeOfComparison, &comparisonMode);

    if (sizeOfComparison == 0 || expectedData == nullptr || allocationPtr == nullptr) {
        return tracingScope.exit(CL_INVALID_VALUE);
    }

    auto [retVal, pCommandQueue] = NEO::LEO::validateAndCast(
        std::make_tuple(commandQueue),
        std::make_tuple());
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    auto l0CmdList = pCommandQueue->getL0Object();
    auto status = l0CmdList->verifyMemory(allocationPtr, expectedData, sizeOfComparison, comparisonMode);
    return tracingScope.exit(status ? CL_SUCCESS : CL_INVALID_VALUE);
}

CL_API_ENTRY cl_int CL_API_CALL clEnqueueMigrateMemINTEL(
    cl_command_queue commandQueue,
    const void *ptr,
    size_t size,
    cl_mem_migration_flags flags,
    cl_uint numEventsInWaitList,
    const cl_event *eventWaitList,
    cl_event *event) {
    TRACING_ENTER(ClEnqueueMigrateMemINTEL, &commandQueue, &ptr, &size, &flags, &numEventsInWaitList, &eventWaitList, &event);
    auto [retVal, pCommandQueue] = NEO::LEO::validateAndCast(std::make_tuple(commandQueue), std::make_tuple(NEO::LEO::EventWaitList{eventWaitList, numEventsInWaitList}));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    return NEO::LEO::Event::appendWithEvents(tracingScope, numEventsInWaitList, eventWaitList, event, CL_COMMAND_MIGRATEMEM_INTEL, pCommandQueue, [&, pCommandQueue = pCommandQueue](std::unique_lock<std::recursive_mutex> &, NEO::LEO::EventHandleSpan &waitEvents, ze_event_handle_t hSignalEvent) -> cl_int {
        auto cmdlistHandle = pCommandQueue->getL0Handle();

        const auto ret = appendBetweenWaitAndSignal(cmdlistHandle, waitEvents, hSignalEvent, [&] { return zeCommandListAppendMemoryPrefetch(cmdlistHandle, ptr, size); });
        return tracingScope.exit(L0ToClResultMapper(ret));
    });
}

CL_API_ENTRY cl_int CL_API_CALL clEnqueueMemAdviseINTEL(
    cl_command_queue commandQueue,
    const void *ptr,
    size_t size,
    cl_mem_advice_intel advice,
    cl_uint numEventsInWaitList,
    const cl_event *eventWaitList,
    cl_event *event) {
    TRACING_ENTER(ClEnqueueMemAdviseINTEL, &commandQueue, &ptr, &size, &advice, &numEventsInWaitList, &eventWaitList, &event);
    auto [retVal, pCommandQueue] = NEO::LEO::validateAndCast(std::make_tuple(commandQueue), std::make_tuple(NEO::LEO::EventWaitList{eventWaitList, numEventsInWaitList}));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    return NEO::LEO::Event::appendWithEvents(tracingScope, numEventsInWaitList, eventWaitList, event, CL_COMMAND_MEMADVISE_INTEL, pCommandQueue, [&, pCommandQueue = pCommandQueue](std::unique_lock<std::recursive_mutex> &, NEO::LEO::EventHandleSpan &waitEvents, ze_event_handle_t hSignalEvent) -> cl_int {
        auto cmdlistHandle = pCommandQueue->getL0Handle();
        auto deviceHandle = pCommandQueue->getDevice()->getL0Handle();

        const auto ret = appendBetweenWaitAndSignal(cmdlistHandle, waitEvents, hSignalEvent, [&] {
            return zeCommandListAppendMemAdvise(cmdlistHandle, deviceHandle, ptr, size, static_cast<ze_memory_advice_t>(advice));
        });
        return tracingScope.exit(L0ToClResultMapper(ret));
    });
}

CL_API_ENTRY cl_int CL_API_CALL clEnqueueNDCountKernelINTEL(
    cl_command_queue commandQueue,
    cl_kernel kernel,
    cl_uint workDim,
    const size_t *globalWorkOffset,
    const size_t *workgroupCount,
    const size_t *localWorkSize,
    cl_uint numEventsInWaitList,
    const cl_event *eventWaitList,
    cl_event *event) {
    TRACING_ENTER(ClEnqueueNDCountKernelINTEL, &commandQueue, &kernel, &workDim, &globalWorkOffset, &workgroupCount, &localWorkSize, &numEventsInWaitList, &eventWaitList, &event);
    auto [retVal, pCommandQueue, pKernel] = NEO::LEO::validateAndCast(std::make_tuple(commandQueue, kernel), std::make_tuple(NEO::LEO::EventWaitList{eventWaitList, numEventsInWaitList}));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    if (0u == workDim || workDim > pCommandQueue->getDevice()->getDeviceInfo().maxWorkItemDimensions) [[unlikely]] {
        return tracingScope.exit(CL_INVALID_WORK_DIMENSION);
    }

    auto kernelHandle = pKernel->getL0Handle(pCommandQueue->getDevice()->getRootDeviceIndex());

    auto kernelLock = pKernel->takeOwnership();

    if (!pKernel->areAllArgsSet()) [[unlikely]] {
        return tracingScope.exit(CL_INVALID_KERNEL_ARGS);
    }

    if (!workgroupCount) [[unlikely]] {
        return tracingScope.exit(CL_INVALID_VALUE);
    }

    const bool isConcurrent = pKernel->getExecutionType() == NEO::KernelExecutionType::concurrent;

    if (pKernel->isUsingSharedObjArgs()) {
        pKernel->resetSharedObjectsPatchAddresses();
    }

    auto cmdlistHandle = pCommandQueue->getL0Handle();
    auto lock = pCommandQueue->takeOwnership();

    const auto gwo = globalWorkOffset ? NEO::LEO::toUint32Dims(workDim, globalWorkOffset, 0u) : std::array<uint32_t, 3>{};
    zeKernelSetGlobalOffsetExp(kernelHandle, gwo[0], gwo[1], gwo[2]);

    const auto groupCounts = NEO::LEO::toUint32Dims(workDim, workgroupCount, 1u);
    ze_group_count_t wgc{groupCounts[0], groupCounts[1], groupCounts[2]};

    std::array<uint32_t, 3> lws = {1, 1, 1};
    ze_result_t ret = ZE_RESULT_SUCCESS;

    if (localWorkSize) {
        lws = NEO::LEO::toUint32Dims(workDim, localWorkSize, 1u);
    } else if (const auto &requiredWorkgroupSize = pKernel->getL0Object()->getKernelDescriptor().kernelAttributes.requiredWorkgroupSize; requiredWorkgroupSize[0]) {
        lws = NEO::LEO::toUint32Dims(workDim, requiredWorkgroupSize, 1u);
    } else {
        ret = zeKernelSuggestGroupSize(kernelHandle, wgc.groupCountX, wgc.groupCountY, wgc.groupCountZ, &lws[0], &lws[1], &lws[2]);
        if (ret != ZE_RESULT_SUCCESS) {
            return tracingScope.exit(L0ToClResultMapper(ret));
        }
    }

    ret = zeKernelSetGroupSize(kernelHandle, lws[0], lws[1], lws[2]);
    if (ret != ZE_RESULT_SUCCESS) [[unlikely]] {
        return tracingScope.exit(L0ToClResultMapper(ret));
    }

    if (isConcurrent) {
        const std::array<size_t, 3> resolvedLws = {lws[0], lws[1], lws[2]};
        size_t maximalNumberOfWorkgroupsAllowed = 0;
        auto countRet = pKernel->getMaxConcurrentWorkGroupCount(workDim, resolvedLws.data(), &maximalNumberOfWorkgroupsAllowed);
        if (countRet != CL_SUCCESS) [[unlikely]] {
            return tracingScope.exit(countRet);
        }
        size_t requestedNumberOfWorkgroups = 1;
        for (cl_uint i = 0; i < workDim; i++) {
            requestedNumberOfWorkgroups *= workgroupCount[i];
        }
        if (requestedNumberOfWorkgroups > maximalNumberOfWorkgroupsAllowed) [[unlikely]] {
            return tracingScope.exit(CL_INVALID_VALUE);
        }
    }

    return NEO::LEO::Event::appendWithEvents(tracingScope, lock, numEventsInWaitList, eventWaitList, event, CL_COMMAND_NDRANGE_KERNEL, pCommandQueue, [&, pCommandQueue = pCommandQueue, pKernel = pKernel](std::unique_lock<std::recursive_mutex> &, NEO::LEO::EventHandleSpan &waitEvents, ze_event_handle_t hSignalEvent) -> cl_int {
        makeKernelArgsResident(*pKernel, *pCommandQueue, waitEvents);

        ret = isConcurrent
                  ? zeCommandListAppendLaunchCooperativeKernel(cmdlistHandle, kernelHandle, &wgc, hSignalEvent, waitEvents.size(), waitEvents.data())
                  : zeCommandListAppendLaunchKernel(cmdlistHandle, kernelHandle, &wgc, hSignalEvent, waitEvents.size(), waitEvents.data());

        return tracingScope.exit(L0ToClResultMapper(ret));
    });
}

CL_API_ENTRY cl_int CL_API_CALL clEnqueueAcquireExternalMemObjectsKHR(
    cl_command_queue commandQueue,
    cl_uint numMemObjects,
    const cl_mem *memObjects,
    cl_uint numEventsInWaitList,
    const cl_event *eventWaitList,
    cl_event *event) {
    TRACING_ENTER(ClEnqueueAcquireExternalMemObjectsKHR, &commandQueue, &numMemObjects, &memObjects, &numEventsInWaitList, &eventWaitList, &event);
    return tracingScope.exit(CL_INVALID_OPERATION);
}

CL_API_ENTRY cl_int CL_API_CALL clEnqueueReleaseExternalMemObjectsKHR(
    cl_command_queue commandQueue,
    cl_uint numMemObjects,
    const cl_mem *memObjects,
    cl_uint numEventsInWaitList,
    const cl_event *eventWaitList,
    cl_event *event) {
    TRACING_ENTER(ClEnqueueReleaseExternalMemObjectsKHR, &commandQueue, &numMemObjects, &memObjects, &numEventsInWaitList, &eventWaitList, &event);
    return tracingScope.exit(CL_INVALID_OPERATION);
}

CL_API_ENTRY cl_int CL_API_CALL clEnqueueExternalMemObjectsKHR(
    cl_command_queue commandQueue,
    cl_uint numMemObjects,
    const cl_mem *memObjects,
    cl_uint numEventsInWaitList,
    const cl_event *eventWaitList,
    cl_event *event) {
    TRACING_ENTER(ClEnqueueExternalMemObjectsKHR, &commandQueue, &numMemObjects, &memObjects, &numEventsInWaitList, &eventWaitList, &event);
    return tracingScope.exit(CL_INVALID_OPERATION);
}

} // extern "C"

} // namespace LEO
} // namespace NEO
