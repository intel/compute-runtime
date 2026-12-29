/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "level_zero/api/opencl/source/api/leo_cl_types.h"
#include "level_zero/api/opencl/source/context/leo_context.h"
#include "level_zero/api/opencl/source/helpers/leo_base_object.h"
#include "level_zero/api/opencl/source/helpers/leo_property_list.h"

#include <memory>
#include <vector>

namespace L0 {
struct CommandList;
} // namespace L0

namespace NEO {
class PerformanceCounters;
}

namespace NEO {
namespace LEO {

class CommandQueue;
class Event;
class EventHandleSpan;

template <>
struct OpenCLObjectMapper<_cl_command_queue> {
    using DerivedType = CommandQueue;
};

class CommandQueue : public BaseObject<_cl_command_queue> {
  public:
    static constexpr cl_ulong objectMagic = 0x1234567890987654LL;

    CommandQueue(Context *context, ClDevice *device, const cl_queue_properties *properties, ze_command_list_handle_t cmdListHandle);
    static std::unique_ptr<CommandQueue> create(Context *context, ClDevice *device, const cl_queue_properties *properties, ze_result_t &result);
    CommandQueue() = delete;
    ~CommandQueue() override;

    cl_int getCmdQInfo(cl_command_queue_info paramName,
                       size_t paramValueSize,
                       void *paramValue,
                       size_t *paramValueSizeRet);

    static cl_command_queue_properties getQueueFlags(const PropertyList<cl_queue_properties> &propertyList) {
        return propertyList.getOrZero<cl_command_queue_properties>(CL_QUEUE_PROPERTIES);
    }

    bool isProfilingEnabled() const { return this->profilingEnabled; }
    bool isOutOfOrder() const;
    bool isEventCacheFlushDeferralEnabled() const { return this->eventCacheFlushDeferralEnabled; }
    bool isPerfCountersEnabled() const { return this->perfCountersEnabled; }
    bool setPerfCountersEnabled();
    PerformanceCounters *getPerfCounters();
    Context *getContext() const { return this->context; }
    ClDevice *getDevice() const { return this->clDevice; }

    ze_command_list_handle_t getL0Handle() const { return this->cmdListHandle; }
    L0::CommandList *getL0Object() const;

    cl_int enqueueAcquireSharedObjects(cl_uint numObjects,
                                       const cl_mem *memObjects,
                                       cl_uint numEventsInWaitList,
                                       const cl_event *eventWaitList,
                                       cl_event *oclEvent,
                                       cl_uint cmdType);

    cl_int enqueueReleaseSharedObjects(cl_uint numObjects,
                                       const cl_mem *memObjects,
                                       cl_uint numEventsInWaitList,
                                       const cl_event *eventWaitList,
                                       cl_event *oclEvent,
                                       cl_uint cmdType);

    static bool isInPlaceSharingAcquireReleaseEnabled(cl_uint cmdType);

    EventHandleSpan storeDependencies(cl_uint numEvents, const cl_event *eventWaitList);
    uint64_t getDependenciesEnd();
    void releaseDependenciesUpTo(uint64_t dependenciesEnd);
    bool hasDependencies();
    ze_result_t appendHostMemoryCopy(void *dstPtr, const void *srcPtr, size_t size, ze_event_handle_t hSignalEvent,
                                     uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents);
    ze_result_t appendHostImageCopyToMemory(void *dstPtr, ze_image_handle_t hSrcImage, const ze_image_region_t *pSrcRegion,
                                            uint32_t destRowPitch, uint32_t destSlicePitch, ze_event_handle_t hSignalEvent,
                                            uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents);
    ze_result_t appendHostImageCopyFromMemory(ze_image_handle_t hDstImage, const void *srcPtr, const ze_image_region_t *pDstRegion,
                                              uint32_t srcRowPitch, uint32_t srcSlicePitch, ze_event_handle_t hSignalEvent,
                                              uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents);
    ze_result_t appendImageCopyToBuffer(void *dstPtr, ze_image_handle_t hSrcImage, const ze_image_region_t *pSrcRegion,
                                        ze_event_handle_t hSignalEvent, uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents);
    ze_result_t appendBufferCopyToImage(ze_image_handle_t hDstImage, const void *srcPtr, const ze_image_region_t *pDstRegion,
                                        ze_event_handle_t hSignalEvent, uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents);
    ze_result_t finish();

    enum class SharingOperation {
        acquire,
        release
    };

  protected:
    CommandQueue(Context *context, ClDevice *device, const cl_queue_properties *properties, ze_command_list_handle_t cmdListHandle, bool externalHandle);

    template <typename AppendFunc>
    ze_result_t appendWithHostMemory(AppendFunc &&appendFunc);
    template <typename AppendFunc>
    ze_result_t appendWithoutImageCopyOffload(AppendFunc &&appendFunc);

    template <SharingOperation operation>
    cl_int enqueueSharingOperation(cl_uint numObjects,
                                   const cl_mem *memObjects,
                                   cl_uint numEventsInWaitList,
                                   const cl_event *eventWaitList,
                                   cl_event *oclEvent,
                                   cl_uint cmdType);

    cl_int acquireSharedObjectsInPlace(cl_uint numObjects,
                                       const cl_mem *memObjects,
                                       cl_uint numEventsInWaitList,
                                       const cl_event *eventWaitList,
                                       cl_event *oclEvent,
                                       cl_uint cmdType);

    cl_int releaseSharedObjectsInPlace(cl_uint numObjects,
                                       const cl_mem *memObjects,
                                       cl_uint numEventsInWaitList,
                                       const cl_event *eventWaitList,
                                       cl_event *oclEvent,
                                       cl_uint cmdType);

    cl_int appendBarrierWithEvents(cl_uint numEventsInWaitList,
                                   const cl_event *eventWaitList,
                                   cl_event *oclEvent,
                                   std::unique_ptr<Event> signalEvent);

    const std::vector<cl_queue_properties> queueProperties;
    std::vector<NEO::LEO::Event *> dependencyEvents{};
    uint64_t releasedDependencies = 0u;
    ClDevice *const clDevice;
    Context *const context;
    const bool externalHandle;
    bool perfCountersEnabled = false;
    const bool profilingEnabled;
    const bool eventCacheFlushDeferralEnabled;

    ze_command_list_handle_t cmdListHandle = nullptr;
};

static_assert(NEO::NonCopyableAndNonMovable<CommandQueue>);

} // namespace LEO
} // namespace NEO
