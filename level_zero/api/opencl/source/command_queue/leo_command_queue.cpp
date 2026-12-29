/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/api/opencl/source/command_queue/leo_command_queue.h"

#include "shared/source/command_stream/command_stream_receiver.h"
#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/device/device.h"
#include "shared/source/gmm_helper/gmm.h"
#include "shared/source/gmm_helper/resource_info.h"
#include "shared/source/helpers/engine_node_helper.h"
#include "shared/source/os_interface/os_context.h"
#include "shared/source/os_interface/performance_counters.h"
#include "shared/source/os_interface/product_helper.h"

#include "level_zero/api/internal/l0_cmdlist.h"
#include "level_zero/api/opencl/extensions/public/cl_ext_private.h"
#include "level_zero/api/opencl/source/api/leo_dispatch.h"
#include "level_zero/api/opencl/source/event/leo_event.h"
#include "level_zero/api/opencl/source/helpers/cl_to_l0_handles.h"
#include "level_zero/api/opencl/source/helpers/l0_to_cl_return_types_mapper.h"
#include "level_zero/api/opencl/source/helpers/leo_cl_validators.h"
#include "level_zero/api/opencl/source/helpers/leo_info_writer.h"
#include "level_zero/api/opencl/source/l0_dispatch/leo_l0_dispatch.h"
#include "level_zero/api/opencl/source/mem_obj/leo_mem_obj.h"
#include "level_zero/core/source/cmdlist/cmdlist.h"
#include "level_zero/core/source/cmdqueue/internal_queue_throttle_ext.h"
#include "level_zero/core/source/event/event.h"

#include <algorithm>
#include <limits>
#include <memory>
#include <span>

namespace NEO {
namespace LEO {

namespace {
bool isAllocationDisplayable(const NEO::GraphicsAllocation &graphicsAllocation) {
    auto gmm = graphicsAllocation.getDefaultGmm();
    return (gmm != nullptr) && (gmm->gmmResourceInfo != nullptr) && gmm->gmmResourceInfo->isDisplayable();
}

cl_int validateSharedMemObjects(cl_uint numObjects, const cl_mem *memObjects) {
    const MemObjList memObjList{memObjects, numObjects};
    if (const auto listResult = validateObject(memObjList); listResult != CL_SUCCESS) {
        return listResult;
    }
    const bool allShared = std::ranges::all_of(memObjList, [](cl_mem object) {
        return castToObject<MemObj>(object)->peekSharingHandler() != nullptr;
    });
    return allShared ? CL_SUCCESS : CL_INVALID_MEM_OBJECT;
}

ze_command_queue_priority_t toL0Priority(cl_queue_priority_khr priority) {
    switch (priority) {
    case CL_QUEUE_PRIORITY_HIGH_KHR:
        return ZE_COMMAND_QUEUE_PRIORITY_PRIORITY_HIGH;
    case CL_QUEUE_PRIORITY_LOW_KHR:
        return ZE_COMMAND_QUEUE_PRIORITY_PRIORITY_LOW;
    default:
        return ZE_COMMAND_QUEUE_PRIORITY_NORMAL;
    }
}

NEO::QueueThrottle toQueueThrottle(cl_queue_throttle_khr throttle) {
    if (throttle & static_cast<cl_queue_throttle_khr>(CL_QUEUE_THROTTLE_LOW_KHR)) {
        return NEO::QueueThrottle::LOW;
    }
    if (throttle & static_cast<cl_queue_throttle_khr>(CL_QUEUE_THROTTLE_MED_KHR)) {
        return NEO::QueueThrottle::MEDIUM;
    }
    if (throttle & static_cast<cl_queue_throttle_khr>(CL_QUEUE_THROTTLE_HIGH_KHR)) {
        return NEO::QueueThrottle::HIGH;
    }
    return L0::ze_queue_throttle_ext_desc_t{}.throttle;
}

ze_result_t createImmediateCommandList(Context *context, ClDevice *device, const cl_queue_properties *properties, ze_command_list_handle_t &cmdListHandle) {
    const PropertyList propertyList{properties};
    ze_command_queue_flags_t cmdListFlags = ZE_COMMAND_QUEUE_FLAG_COPY_OFFLOAD_HINT;
    if (!(CommandQueue::getQueueFlags(propertyList) & static_cast<cl_command_queue_properties>(CL_QUEUE_OUT_OF_ORDER_EXEC_MODE_ENABLE))) {
        cmdListFlags |= ZE_COMMAND_QUEUE_FLAG_IN_ORDER;
    }

    ze_command_queue_desc_t cmdListDesc = {ZE_STRUCTURE_TYPE_COMMAND_QUEUE_DESC,
                                           nullptr,
                                           propertyList.getOrZero<cl_uint>(CL_QUEUE_FAMILY_INTEL),
                                           propertyList.getOrZero<cl_uint>(CL_QUEUE_INDEX_INTEL),
                                           cmdListFlags,
                                           ZE_COMMAND_QUEUE_MODE_ASYNCHRONOUS,
                                           toL0Priority(propertyList.getOrZero<cl_queue_priority_khr>(CL_QUEUE_PRIORITY_KHR))};

    L0::ze_queue_throttle_ext_desc_t throttleExtDesc;
    if (const auto throttle = propertyList.find<cl_queue_throttle_khr>(CL_QUEUE_THROTTLE_KHR)) {
        throttleExtDesc.throttle = toQueueThrottle(*throttle);
        cmdListDesc.pNext = &throttleExtDesc;
    }

    return zeCommandListCreateImmediate(context->getL0ContextHandle(), ConvertTo::zeDeviceHandle(device), &cmdListDesc, &cmdListHandle);
}

struct SharingUserData {
    uint32_t rootDeviceIndex;
    std::vector<cl_mem> memObjects;
};

template <CommandQueue::SharingOperation operation>
void ZE_CALLBACK runSharingOperation(void *userData) {
    const std::unique_ptr<SharingUserData> sharingUserData{static_cast<SharingUserData *>(userData)};
    for (const auto object : sharingUserData->memObjects) {
        auto memObject = castToObject<MemObj>(object);
        if constexpr (operation == CommandQueue::SharingOperation::acquire) {
            memObject->peekSharingHandler()->acquire(memObject, sharingUserData->rootDeviceIndex);
        } else {
            memObject->peekSharingHandler()->release(memObject, sharingUserData->rootDeviceIndex);
        }
    }
}
} // namespace

CommandQueue::CommandQueue(Context *context, ClDevice *device, const cl_queue_properties *properties, ze_command_list_handle_t cmdListHandle, bool externalHandle)
    : queueProperties(PropertyList{properties}.copy()),
      clDevice(device),
      context(context),
      externalHandle(externalHandle),
      profilingEnabled((getQueueFlags(PropertyList{properties}) & static_cast<cl_command_queue_properties>(CL_QUEUE_PROFILING_ENABLE)) != 0),
      eventCacheFlushDeferralEnabled((NEO::debugManager.flags.ExperimentalLeoDeferCacheFlushForOutOfOrderEvents.get() != 0) &&
                                     context->isSingleDeviceContext() &&
                                     device->getDevice().getProductHelper().isDcFlushAllowed()),
      cmdListHandle(cmdListHandle) {
    this->context->incRefInternal();
}

CommandQueue::CommandQueue(Context *context, ClDevice *device, const cl_queue_properties *properties, ze_command_list_handle_t cmdListHandle)
    : CommandQueue(context, device, properties, cmdListHandle, true) {}

std::unique_ptr<CommandQueue> CommandQueue::create(Context *context, ClDevice *device, const cl_queue_properties *properties, ze_result_t &result) {
    ze_command_list_handle_t cmdListHandle = nullptr;
    result = createImmediateCommandList(context, device, properties, cmdListHandle);
    if (result != ZE_RESULT_SUCCESS) {
        return nullptr;
    }
    return std::unique_ptr<CommandQueue>(new CommandQueue(context, device, properties, cmdListHandle, false));
}

CommandQueue::~CommandQueue() {
    if (this->hasDependencies()) {
        this->finish();
    }
    if (this->perfCountersEnabled) {
        this->getPerfCounters()->shutdown();
    }
    if (!this->externalHandle) {
        zeCommandListDestroy(this->cmdListHandle);
    }
    this->context->decRefInternal();
}

bool CommandQueue::setPerfCountersEnabled() {
    DEBUG_BREAK_IF(this->clDevice == nullptr);

    auto perfCounters = this->getPerfCounters();
    if (perfCounters == nullptr) {
        return false;
    }
    auto l0CmdList = this->getL0Object();
    l0CmdList->ensureImmediateResourcesInitialized();
    const auto csr = l0CmdList->getCsr(false);
    const bool isCcsEngine = (csr != nullptr) && NEO::EngineHelpers::isCcs(csr->getOsContext().getEngineType());

    this->perfCountersEnabled = perfCounters->enable(isCcsEngine);
    if (!this->perfCountersEnabled) {
        perfCounters->shutdown();
    }
    return this->perfCountersEnabled;
}

PerformanceCounters *CommandQueue::getPerfCounters() {
    return this->clDevice->getDevice().getPerformanceCounters();
}

cl_int CommandQueue::getCmdQInfo(cl_command_queue_info paramName, size_t paramValueSize, void *paramValue, size_t *paramValueSizeRet) {
    const InfoWriter infoWriter(paramValue, paramValueSize, paramValueSizeRet);
    const auto properties = this->queueProperties.data();

    switch (paramName) {
    case CL_QUEUE_CONTEXT:
        return infoWriter.writeValue<cl_context>(this->context);
    case CL_QUEUE_DEVICE:
        return infoWriter.writeValue<cl_device_id>(this->clDevice);
    case CL_QUEUE_REFERENCE_COUNT:
        return infoWriter.writeValue<cl_int>(this->getReference());
    case CL_QUEUE_PROPERTIES:
        return infoWriter.writeValue<cl_command_queue_properties>(getQueueFlags(PropertyList{properties}));
    case CL_QUEUE_DEVICE_DEFAULT:
        return infoWriter.writeValue<cl_command_queue>(nullptr);
    case CL_QUEUE_SIZE:
        return CL_INVALID_COMMAND_QUEUE;
    case CL_QUEUE_PROPERTIES_ARRAY:
        return infoWriter.writeBytes(properties, this->queueProperties.size() * sizeof(cl_queue_properties));
    case CL_QUEUE_FAMILY_INTEL:
        return infoWriter.writeValue<cl_uint>(PropertyList{properties}.getOrZero<cl_uint>(CL_QUEUE_FAMILY_INTEL));
    case CL_QUEUE_INDEX_INTEL:
        return infoWriter.writeValue<cl_uint>(PropertyList{properties}.getOrZero<cl_uint>(CL_QUEUE_INDEX_INTEL));
    case CL_QUEUE_L0_IMMEDIATE_CMD_LIST_HANDLE_INTEL:
        return infoWriter.writeValue(this->cmdListHandle);
    default:
        return CL_INVALID_VALUE;
    }
}

bool CommandQueue::isInPlaceSharingAcquireReleaseEnabled(cl_uint cmdType) {
    auto inPlaceMode = debugManager.flags.LeoInPlaceSharingAcquireRelease.get();
    if (inPlaceMode != -1) {
        return inPlaceMode != 0;
    }

    switch (cmdType) {
    case CL_COMMAND_ACQUIRE_GL_OBJECTS:
    case CL_COMMAND_RELEASE_GL_OBJECTS:
#if defined(_WIN32)
    case CL_COMMAND_ACQUIRE_D3D10_OBJECTS_KHR:
    case CL_COMMAND_RELEASE_D3D10_OBJECTS_KHR:
    case CL_COMMAND_ACQUIRE_D3D11_OBJECTS_KHR:
    case CL_COMMAND_RELEASE_D3D11_OBJECTS_KHR:
    case CL_COMMAND_ACQUIRE_DX9_MEDIA_SURFACES_KHR:
    case CL_COMMAND_RELEASE_DX9_MEDIA_SURFACES_KHR:
    case CL_COMMAND_ACQUIRE_DX9_OBJECTS_INTEL:
    case CL_COMMAND_RELEASE_DX9_OBJECTS_INTEL:
#endif
        return true;
    default:
        return false;
    }
}

cl_int CommandQueue::acquireSharedObjectsInPlace(cl_uint numObjects,
                                                 const cl_mem *memObjects,
                                                 cl_uint numEventsInWaitList,
                                                 const cl_event *eventWaitList,
                                                 cl_event *oclEvent,
                                                 cl_uint cmdType) {
    std::unique_ptr<Event> signalEvent;
    if (const auto result = Event::createIfRequested(oclEvent, cmdType, this, signalEvent); result != CL_SUCCESS) [[unlikely]] {
        return result;
    }

    const auto rootDeviceIndex = this->clDevice->getDevice().getRootDeviceIndex();
    for (const auto object : std::span{memObjects, numObjects}) {
        auto memObject = castToObject<MemObj>(object);
        auto result = memObject->peekSharingHandler()->acquire(memObject, rootDeviceIndex);
        if (result != CL_SUCCESS) {
            return result;
        }
        ++memObject->acquireCount;
    }

    return this->appendBarrierWithEvents(numEventsInWaitList, eventWaitList, oclEvent, std::move(signalEvent));
}

cl_int CommandQueue::releaseSharedObjectsInPlace(cl_uint numObjects,
                                                 const cl_mem *memObjects,
                                                 cl_uint numEventsInWaitList,
                                                 const cl_event *eventWaitList,
                                                 cl_event *oclEvent,
                                                 cl_uint cmdType) {
    std::unique_ptr<Event> signalEvent;
    if (const auto result = Event::createIfRequested(oclEvent, cmdType, this, signalEvent); result != CL_SUCCESS) [[unlikely]] {
        return result;
    }

    for (const auto clEvent : std::span{eventWaitList, numEventsInWaitList}) {
        auto eventObject = castToObject<Event>(clEvent);
        if (eventObject == nullptr) {
            return CL_INVALID_EVENT_WAIT_LIST;
        }
        if (eventObject->isUserEvent()) {
            continue;
        }

        auto result = eventObject->wait();
        if (result != ZE_RESULT_SUCCESS) {
            return L0ToClResultMapper(result);
        }
    }

    if (!this->isOutOfOrder()) {
        auto result = this->finish();
        if (result != ZE_RESULT_SUCCESS) {
            return L0ToClResultMapper(result);
        }
    }

    bool isImageReleased = false;
    bool isDisplayableReleased = false;
    const auto rootDeviceIndex = this->clDevice->getDevice().getRootDeviceIndex();
    for (const auto object : std::span{memObjects, numObjects}) {
        auto memObject = castToObject<MemObj>(object);
        auto graphicsAllocation = memObject->getGraphicsAllocation(rootDeviceIndex);
        if (graphicsAllocation != nullptr) {
            isImageReleased |= graphicsAllocation->getAllocationType() == NEO::AllocationType::sharedImage;
            isDisplayableReleased |= isAllocationDisplayable(*graphicsAllocation);
        }

        memObject->peekSharingHandler()->release(memObject, rootDeviceIndex);
        DEBUG_BREAK_IF(memObject->acquireCount == 0);
        --memObject->acquireCount;
    }

    if (isImageReleased || isDisplayableReleased) {
        auto csr = this->getL0Object()->getCsr(false);
        if (csr != nullptr && csr->isDirectSubmissionEnabled()) {
            csr->sendRenderStateCacheFlush();

            if (isDisplayableReleased) {
                auto result = this->finish();
                if (result != ZE_RESULT_SUCCESS) {
                    return L0ToClResultMapper(result);
                }
            }
        }
    }

    return this->appendBarrierWithEvents(numEventsInWaitList, eventWaitList, oclEvent, std::move(signalEvent));
}

cl_int CommandQueue::appendBarrierWithEvents(cl_uint numEventsInWaitList,
                                             const cl_event *eventWaitList,
                                             cl_event *oclEvent,
                                             std::unique_ptr<Event> signalEvent) {
    auto lock = this->takeOwnership();
    auto setup = NEO::LEO::Event::setupEventsWithSignalEvent(numEventsInWaitList, eventWaitList, oclEvent, std::move(signalEvent), this);
    return L0ToClResultMapper(zeCommandListAppendBarrier(this->cmdListHandle, setup.signalEvent, setup.waitEvents.size(), setup.waitEvents.data()));
}

cl_int CommandQueue::enqueueAcquireSharedObjects(cl_uint numObjects,
                                                 const cl_mem *memObjects,
                                                 cl_uint numEventsInWaitList,
                                                 const cl_event *eventWaitList,
                                                 cl_event *oclEvent,
                                                 cl_uint cmdType) {
    return this->enqueueSharingOperation<SharingOperation::acquire>(numObjects, memObjects, numEventsInWaitList, eventWaitList, oclEvent, cmdType);
}

cl_int CommandQueue::enqueueReleaseSharedObjects(cl_uint numObjects,
                                                 const cl_mem *memObjects,
                                                 cl_uint numEventsInWaitList,
                                                 const cl_event *eventWaitList,
                                                 cl_event *oclEvent,
                                                 cl_uint cmdType) {
    return this->enqueueSharingOperation<SharingOperation::release>(numObjects, memObjects, numEventsInWaitList, eventWaitList, oclEvent, cmdType);
}

template <CommandQueue::SharingOperation operation>
cl_int CommandQueue::enqueueSharingOperation(cl_uint numObjects,
                                             const cl_mem *memObjects,
                                             cl_uint numEventsInWaitList,
                                             const cl_event *eventWaitList,
                                             cl_event *oclEvent,
                                             cl_uint cmdType) {
    if (const auto validationResult = validateSharedMemObjects(numObjects, memObjects); validationResult != CL_SUCCESS) {
        return validationResult;
    }

    if (isInPlaceSharingAcquireReleaseEnabled(cmdType)) {
        if constexpr (operation == SharingOperation::acquire) {
            return this->acquireSharedObjectsInPlace(numObjects, memObjects, numEventsInWaitList, eventWaitList, oclEvent, cmdType);
        } else {
            return this->releaseSharedObjectsInPlace(numObjects, memObjects, numEventsInWaitList, eventWaitList, oclEvent, cmdType);
        }
    }

    return NEO::LEO::Event::appendWithEvents(numEventsInWaitList, eventWaitList, oclEvent, cmdType, this, [&](std::unique_lock<std::recursive_mutex> &, EventHandleSpan &waitEvents, ze_event_handle_t hSignalEvent) -> cl_int {
        const std::span memObjectList{memObjects, numObjects};
        for (const auto object : memObjectList) {
            auto &acquireCount = castToObject<MemObj>(object)->acquireCount;
            if constexpr (operation == SharingOperation::acquire) {
                ++acquireCount;
            } else {
                --acquireCount;
            }
        }

        auto sharingUserData = std::make_unique<SharingUserData>(SharingUserData{this->clDevice->getDevice().getRootDeviceIndex(),
                                                                                 {memObjectList.begin(), memObjectList.end()}});

        return L0ToClResultMapper(L0::zeCommandListAppendHostFunction(this->cmdListHandle,
                                                                      runSharingOperation<operation>,
                                                                      sharingUserData.release(),
                                                                      nullptr,
                                                                      hSignalEvent,
                                                                      waitEvents.size(),
                                                                      waitEvents.data()));
    });
}

EventHandleSpan CommandQueue::storeDependencies(cl_uint numEvents, const cl_event *eventWaitList) {
    EventHandleSpan waitEvents;
    if (numEvents == 0 || eventWaitList == nullptr) {
        return waitEvents;
    }

    waitEvents.reserve(numEvents);
    const bool deferredCacheFlushEnabled = this->isEventCacheFlushDeferralEnabled();
    bool externalDependencyPending = false;
    auto lock = this->takeOwnership();
    const NEO::CommandStreamReceiver *queueCsr = nullptr;
    for (const auto clEvent : std::span{eventWaitList, numEvents}) {
        auto event = castToObject<Event>(clEvent);
        event->incRefInternal();
        this->dependencyEvents.push_back(event);
        waitEvents.append(event->getL0Handle());
        if (deferredCacheFlushEnabled) {
            externalDependencyPending = externalDependencyPending || event->isPendingOutsideOf(this);
            auto l0Event = event->getL0Object();
            if (!l0Event->isCacheFlushDeferredToHostSync() || (l0Event->getCsrForCacheFlush() == nullptr)) {
                continue;
            }
            if (queueCsr == nullptr) {
                ze_result_t queueCsrResult = ZE_RESULT_SUCCESS;
                queueCsr = this->getL0Object()->getCsr(false, queueCsrResult);
            }
            TaskCountType signalTaskCount = 0;
            if (auto deferredCacheFlushCsr = l0Event->getCsrForCrossCsrCacheFlushWait(queueCsr, signalTaskCount)) {
                deferredCacheFlushCsr->flushTagUpdateIfRequired(signalTaskCount);
            }
        }
    }
    if (externalDependencyPending) {
        this->getL0Object()->setFlushTagUpdateBeforeNextSubmission(true);
    }
    return waitEvents;
}

uint64_t CommandQueue::getDependenciesEnd() {
    auto lock = this->takeOwnership();
    return this->releasedDependencies + this->dependencyEvents.size();
}

void CommandQueue::releaseDependenciesUpTo(uint64_t dependenciesEnd) {
    auto lock = this->takeOwnership();
    if (dependenciesEnd <= this->releasedDependencies) {
        return;
    }
    const auto releasedEnd = this->dependencyEvents.begin() + static_cast<ptrdiff_t>(dependenciesEnd - this->releasedDependencies);
    for (auto it = this->dependencyEvents.begin(); it != releasedEnd; ++it) {
        (*it)->decRefInternal();
    }
    this->dependencyEvents.erase(this->dependencyEvents.begin(), releasedEnd);
    this->releasedDependencies = dependenciesEnd;
}

bool CommandQueue::hasDependencies() {
    auto lock = this->takeOwnership();
    return !this->dependencyEvents.empty();
}

// A staging copy waits on the host inside the append, so behind a command gated by a user event that is not set yet it
// would block before the application can set the event. Callers hold queue ownership.
template <typename AppendFunc>
ze_result_t CommandQueue::appendWithHostMemory(AppendFunc &&appendFunc) {
    const bool userEventPending = std::any_of(this->dependencyEvents.begin(), this->dependencyEvents.end(), [](Event *pEvent) {
        return pEvent->isUserEvent() && pEvent->peekExecutionStatus() > CL_COMPLETE;
    });
    this->getL0Object()->setStagingCopiesAllowed(!userEventPending);
    auto result = appendFunc();
    this->getL0Object()->setStagingCopiesAllowed(true);
    return result;
}

ze_result_t CommandQueue::appendHostMemoryCopy(void *dstPtr, const void *srcPtr, size_t size, ze_event_handle_t hSignalEvent,
                                               uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents) {
    return this->appendWithHostMemory([&]() {
        return zeCommandListAppendMemoryCopy(this->cmdListHandle, dstPtr, srcPtr, size, hSignalEvent, numWaitEvents, phWaitEvents);
    });
}

ze_result_t CommandQueue::appendHostImageCopyToMemory(void *dstPtr, ze_image_handle_t hSrcImage, const ze_image_region_t *pSrcRegion,
                                                      uint32_t destRowPitch, uint32_t destSlicePitch, ze_event_handle_t hSignalEvent,
                                                      uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents) {
    return this->appendWithHostMemory([&]() {
        return zeCommandListAppendImageCopyToMemoryExt(this->cmdListHandle, dstPtr, hSrcImage, pSrcRegion, destRowPitch, destSlicePitch,
                                                       hSignalEvent, numWaitEvents, phWaitEvents);
    });
}

ze_result_t CommandQueue::appendHostImageCopyFromMemory(ze_image_handle_t hDstImage, const void *srcPtr, const ze_image_region_t *pDstRegion,
                                                        uint32_t srcRowPitch, uint32_t srcSlicePitch, ze_event_handle_t hSignalEvent,
                                                        uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents) {
    return this->appendWithHostMemory([&]() {
        return zeCommandListAppendImageCopyFromMemoryExt(this->cmdListHandle, hDstImage, srcPtr, pDstRegion, srcRowPitch, srcSlicePitch,
                                                         hSignalEvent, numWaitEvents, phWaitEvents);
    });
}

template <typename AppendFunc>
ze_result_t CommandQueue::appendWithoutImageCopyOffload(AppendFunc &&appendFunc) {
    this->getL0Object()->setImageCopyOffloadAllowed(false);
    auto result = appendFunc();
    this->getL0Object()->setImageCopyOffloadAllowed(true);
    return result;
}

ze_result_t CommandQueue::appendImageCopyToBuffer(void *dstPtr, ze_image_handle_t hSrcImage, const ze_image_region_t *pSrcRegion,
                                                  ze_event_handle_t hSignalEvent, uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents) {
    return this->appendWithoutImageCopyOffload([&]() {
        return zeCommandListAppendImageCopyToMemory(this->cmdListHandle, dstPtr, hSrcImage, pSrcRegion, hSignalEvent, numWaitEvents, phWaitEvents);
    });
}

ze_result_t CommandQueue::appendBufferCopyToImage(ze_image_handle_t hDstImage, const void *srcPtr, const ze_image_region_t *pDstRegion,
                                                  ze_event_handle_t hSignalEvent, uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents) {
    return this->appendWithoutImageCopyOffload([&]() {
        return zeCommandListAppendImageCopyFromMemory(this->cmdListHandle, hDstImage, srcPtr, pDstRegion, hSignalEvent, numWaitEvents, phWaitEvents);
    });
}

ze_result_t CommandQueue::finish() {
    const auto synchronizedDependenciesEnd = this->getDependenciesEnd();
    auto result = zeCommandListHostSynchronize(this->cmdListHandle, std::numeric_limits<uint64_t>::max());
    if (result == ZE_RESULT_SUCCESS) {
        this->releaseDependenciesUpTo(synchronizedDependenciesEnd);
    }
    return result;
}

bool CommandQueue::isOutOfOrder() const { return !this->getL0Object()->isInOrderExecutionRequested(); }

L0::CommandList *CommandQueue::getL0Object() const { return L0::CommandList::fromHandle(this->cmdListHandle); }

} // namespace LEO
} // namespace NEO
