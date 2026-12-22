/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/source/built_ins/built_in_ops_base.h"
#include "shared/source/command_container/cmdcontainer.h"
#include "shared/source/command_stream/preemption_mode.h"
#include "shared/source/command_stream/queue_throttle.h"
#include "shared/source/command_stream/stream_properties.h"
#include "shared/source/command_stream/thread_arbitration_policy.h"
#include "shared/source/helpers/bit_helpers.h"
#include "shared/source/helpers/cache_policy.h"
#include "shared/source/helpers/definitions/command_encoder_args.h"
#include "shared/source/helpers/engine_group_types.h"
#include "shared/source/helpers/heap_base_address_model.h"
#include "shared/source/helpers/in_order_cmd_helpers.h"
#include "shared/source/helpers/private_allocs_to_reuse_container.h"
#include "shared/source/host_function/host_function.h"
#include "shared/source/memory_manager/graphics_allocation.h"
#include "shared/source/memory_manager/prefetch_manager.h"
#include "shared/source/unified_memory/unified_memory.h"
#include "shared/source/utilities/mockable_virtual_defaults.h"
#include "shared/source/utilities/software_tags.h"
#include "shared/source/utilities/stackvec.h"

#include "level_zero/core/source/cmdlist/cmdlist_signal_event_parameters.h"
#include "level_zero/core/source/cmdlist/cmdlist_wait_event_parameters.h"
#include "level_zero/core/source/cmdlist/command_to_patch.h"
#include "level_zero/core/source/device/bcs_split_params.h"
#include "level_zero/core/source/helpers/api_handle_helper.h"
#include "level_zero/core/source/semaphore/external_semaphore_operation_data.h"
#include "level_zero/include/level_zero/driver_experimental/zex_cmdlist.h"
#include "level_zero/include/level_zero/driver_experimental/zex_visit.h"
#include "level_zero/include/level_zero/ze_intel_gpu.h"
#include <level_zero/ze_api.h>
#include <level_zero/zet_api.h>

#include "copy_offload_mode.h"

#include <array>
#include <list>
#include <map>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

namespace NEO {
struct BlitProperties;
} // namespace NEO

struct _ze_command_list_handle_t : BaseHandle {};
static_assert(IsCompliantWithDdiHandlesExt<_ze_command_list_handle_t>);

namespace NEO {
class ScratchSpaceController;
class TagNodeBase;
struct EncodeDispatchKernelArgs;
class CommandStreamReceiver;
class GraphicsAllocation;
class PerformanceCounters;
struct HostFunction;
struct ArgDescriptor;
enum class TransferDirection;
} // namespace NEO

namespace L0 {
struct Device;
struct EventPool;
struct Event;
struct Kernel;
struct KernelImp;
struct CommandListExecutionInternalOptions;
struct CommandQueue;
struct CmdListKernelLaunchParams;
struct CmdListNonUniformLaunchArgs;
struct CmdListMemoryCopyParams;
struct CmdListHostFunctionParameters;
struct CmdListCustomOperationParams;
struct MemAllocInfo;
struct Graph;
struct RecordedApiCommands;
struct CommandList;
enum class CaptureApi;

template <CaptureApi api, typename... TArgs>
ze_result_t captureCommand(CommandList &srcCmdList, Graph *&graphCaptureTarget, RecordedApiCommands *flatCaptureTarget, TArgs... apiArgs);

struct CmdListReturnPoint {
    NEO::StreamProperties configSnapshot;
    uint64_t gpuAddress = 0;
    NEO::GraphicsAllocation *currentCmdBuffer = nullptr;
};

struct MemAdviseOperation {
    ze_device_handle_t hDevice;
    const void *ptr;
    const size_t size;
    ze_memory_advice_t advice;
};

using AppendedMemAdviseOperations = std::vector<MemAdviseOperation>;

struct CommandList : _ze_command_list_handle_t {
    static constexpr uint32_t defaultNumIddsPerBlock = 64u;
    static constexpr uint32_t commandListimmediateIddsPerBlock = 1u;

    static bool isUsingSystemAllocation(const NEO::AllocationType &allocType) {
        return ((allocType == NEO::AllocationType::bufferHostMemory) ||
                (allocType == NEO::AllocationType::svmCpu) ||
                (allocType == NEO::AllocationType::svmZeroCopy) ||
                (allocType == NEO::AllocationType::externalHostPtr) ||
                (allocType == NEO::AllocationType::printfSurface));
    }

    static bool containsSystemAllocation(const NEO::ResidencyContainer &residencyContainer);

    static bool isUsingSystemMemory(const void *argValue, const NEO::GraphicsAllocation *allocation, bool sharedSystemAllocationsAllowed) {
        return (allocation != nullptr && isUsingSystemAllocation(allocation->getAllocationType())) ||
               (sharedSystemAllocationsAllowed && argValue != nullptr && allocation == nullptr);
    }

    static bool isKernelUsingSystemMemory(const KernelImp &kernel, bool sharedSystemAllocationsAllowed);

    CommandList() = delete;
    CommandList(uint32_t numIddsPerBlock);

    template <typename Type>
    struct Allocator {
        static CommandList *allocate(uint32_t numIddsPerBlock) { return new Type(numIddsPerBlock); }
    };

    using CommandsToPatch = StackVec<CommandToPatchOnQueue, 16>;
    using CmdListReturnPoints = StackVec<CmdListReturnPoint, 32>;

    virtual ze_result_t close() = 0;
    virtual ze_result_t destroy();
    virtual ze_result_t appendEventReset(ze_event_handle_t hEvent) = 0;
    virtual ze_result_t appendBarrier(ze_event_handle_t hSignalEvent, uint32_t numWaitEvents,
                                      ze_event_handle_t *phWaitEvents,
                                      CmdListWaitEventParameters &waitEventsParameters,
                                      CmdListSignalEventParameters &signalEventParameters) = 0;
    virtual ze_result_t appendCustomOperation(const void *pNext,
                                              ze_event_handle_t hSignalEvent,
                                              uint32_t numWaitEvents,
                                              ze_event_handle_t *phWaitEvents) = 0;
    virtual ze_result_t appendMemoryRangesBarrier(uint32_t numRanges, const size_t *pRangeSizes,
                                                  const void **pRanges,
                                                  ze_event_handle_t hSignalEvent,
                                                  uint32_t numWaitEvents,
                                                  ze_event_handle_t *phWaitEvents,
                                                  CmdListWaitEventParameters &waitEventParams) = 0;
    virtual ze_result_t appendImageCopyFromMemory(ze_image_handle_t hDstImage, const void *srcptr,
                                                  const ze_image_region_t *pDstRegion,
                                                  ze_event_handle_t hEvent, uint32_t numWaitEvents,
                                                  ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams) = 0;
    virtual ze_result_t appendImageCopyToMemory(void *dstptr, ze_image_handle_t hSrcImage,
                                                const ze_image_region_t *pSrcRegion,
                                                ze_event_handle_t hEvent, uint32_t numWaitEvents,
                                                ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams) = 0;
    virtual ze_result_t appendImageCopyFromMemoryExt(ze_image_handle_t hDstImage, const void *srcptr,
                                                     const ze_image_region_t *pDstRegion,
                                                     uint32_t srcRowPitch, uint32_t srcSlicePitch,
                                                     ze_event_handle_t hEvent, uint32_t numWaitEvents,
                                                     ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams) = 0;
    virtual ze_result_t appendImageCopyToMemoryExt(void *dstptr, ze_image_handle_t hSrcImage,
                                                   const ze_image_region_t *pSrcRegion,
                                                   uint32_t destRowPitch, uint32_t destSlicePitch,
                                                   ze_event_handle_t hEvent, uint32_t numWaitEvents,
                                                   ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams) = 0;
    virtual ze_result_t appendImageCopyRegion(ze_image_handle_t hDstImage, ze_image_handle_t hSrcImage,
                                              const ze_image_region_t *pDstRegion, const ze_image_region_t *pSrcRegion,
                                              ze_event_handle_t hSignalEvent, uint32_t numWaitEvents,
                                              ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams) = 0;
    virtual ze_result_t appendImageCopy(ze_image_handle_t hDstImage, ze_image_handle_t hSrcImage,
                                        ze_event_handle_t hEvent, uint32_t numWaitEvents,
                                        ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams) = 0;
    virtual ze_result_t appendLaunchKernel(ze_kernel_handle_t kernelHandle, const ze_group_count_t &threadGroupDimensions,
                                           ze_event_handle_t hEvent, uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents,
                                           CmdListKernelLaunchParams &launchParams) = 0;
    virtual ze_result_t appendLaunchKernelIndirect(ze_kernel_handle_t kernelHandle,
                                                   const ze_group_count_t &pDispatchArgumentsBuffer,
                                                   ze_event_handle_t hEvent, uint32_t numWaitEvents,
                                                   ze_event_handle_t *phWaitEvents, bool relaxedOrderingDispatch) = 0;
    virtual ze_result_t appendLaunchKernelNonUniform(ze_kernel_handle_t kernelHandle,
                                                     const CmdListNonUniformLaunchArgs &launchArgs,
                                                     ze_event_handle_t hEvent, uint32_t numWaitEvents,
                                                     ze_event_handle_t *phWaitEvents, bool relaxedOrderingDispatch) = 0;
    virtual ze_result_t appendLaunchMultipleKernelsIndirect(uint32_t numKernels, const ze_kernel_handle_t *kernelHandles,
                                                            const uint32_t *pNumLaunchArguments,
                                                            const ze_group_count_t *pLaunchArgumentsBuffer, ze_event_handle_t hEvent,
                                                            uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents, bool relaxedOrderingDispatch) = 0;
    virtual ze_result_t appendLaunchKernelWithArguments(ze_kernel_handle_t hKernel,
                                                        const ze_group_count_t groupCounts,
                                                        const ze_group_size_t groupSizes,

                                                        void **pArguments,
                                                        const void *pNext,
                                                        ze_event_handle_t hSignalEvent,
                                                        uint32_t numWaitEvents,
                                                        ze_event_handle_t *phWaitEvents) = 0;

    virtual ze_result_t appendLaunchKernelWithParameters(ze_kernel_handle_t hKernel,
                                                         const ze_group_count_t *pGroupCounts,
                                                         const void *pNext,
                                                         ze_event_handle_t hSignalEvent,
                                                         uint32_t numWaitEvents,
                                                         ze_event_handle_t *phWaitEvents) = 0;

    virtual ze_result_t appendMemAdvise(ze_device_handle_t hDevice, const void *ptr, size_t size,
                                        ze_memory_advice_t advice) = 0;
    virtual ze_result_t executeMemAdvise(ze_device_handle_t hDevice,
                                         const void *ptr, size_t size,
                                         ze_memory_advice_t advice) = 0;
    virtual ze_result_t appendMemoryCopy(void *dstptr, const void *srcptr, size_t size,
                                         ze_event_handle_t hSignalEvent, uint32_t numWaitEvents,
                                         ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams) = 0;
    virtual ze_result_t appendMemoryCopyWithParameters(void *dstptr, const void *srcptr, size_t size,
                                                       const void *pNext,
                                                       ze_event_handle_t hSignalEvent, uint32_t numWaitEvents,
                                                       ze_event_handle_t *phWaitEvents,
                                                       CmdListMemoryCopyParams &memoryCopyParams) = 0;
    virtual ze_result_t appendPageFaultCopy(NEO::GraphicsAllocation *dstptr, NEO::GraphicsAllocation *srcptr, size_t size, bool flushHost, size_t offset) = 0;
    virtual ze_result_t appendMemoryCopyRegion(void *dstPtr,
                                               const ze_copy_region_t *dstRegion,
                                               uint32_t dstPitch,
                                               uint32_t dstSlicePitch,
                                               const void *srcPtr,
                                               const ze_copy_region_t *srcRegion,
                                               uint32_t srcPitch,
                                               uint32_t srcSlicePitch,
                                               ze_event_handle_t hSignalEvent,
                                               uint32_t numWaitEvents,
                                               ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams) = 0;
    virtual ze_result_t appendMemoryFill(void *ptr, const void *pattern,
                                         size_t patternSize, size_t size, ze_event_handle_t hSignalEvent,
                                         uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams) = 0;
    virtual ze_result_t appendMemoryFillWithParameters(void *ptr, const void *pattern,
                                                       size_t patternSize, size_t size, const void *pNext, ze_event_handle_t hSignalEvent,
                                                       uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams) = 0;
    virtual ze_result_t appendMemoryPrefetch(const void *ptr, size_t count) = 0;
    virtual ze_result_t appendSignalEvent(ze_event_handle_t hEvent, CmdListSignalEventParameters &signalEventParameters) = 0;
    virtual ze_result_t appendWaitOnEvents(uint32_t numEvents, ze_event_handle_t *phEvent, CmdListWaitEventParameters &waitEventParams) = 0;
    virtual ze_result_t appendWriteGlobalTimestamp(uint64_t *dstptr, ze_event_handle_t hSignalEvent,
                                                   uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents,
                                                   CmdListWaitEventParameters &waitEventParams) = 0;
    virtual ze_result_t appendMemoryCopyFromContext(void *dstptr, ze_context_handle_t hContextSrc,
                                                    const void *srcptr, size_t size, ze_event_handle_t hSignalEvent,
                                                    uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents,
                                                    CmdListMemoryCopyParams &memoryCopyParams) = 0;

    virtual void *asMutable() { return nullptr; };

    virtual ze_result_t reserveSpace(size_t size, void **ptr) = 0;
    virtual ze_result_t reset() = 0;

    virtual ze_result_t appendMetricMemoryBarrier();
    virtual ze_result_t appendMetricStreamerMarker(zet_metric_streamer_handle_t hMetricStreamer,
                                                   uint32_t value);
    virtual ze_result_t appendMetricMarker(zet_metric_group_handle_t hMetricGroup, uint32_t value);
    virtual ze_result_t appendMetricQueryBegin(zet_metric_query_handle_t hMetricQuery);
    virtual ze_result_t appendMetricQueryEnd(zet_metric_query_handle_t hMetricQuery, ze_event_handle_t hSignalEvent,
                                             uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents);

    virtual ze_result_t appendQueryKernelTimestamps(uint32_t numEvents, ze_event_handle_t *phEvents, void *dstptr,
                                                    const size_t *pOffsets, ze_event_handle_t hSignalEvent,
                                                    uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents,
                                                    CmdListWaitEventParameters &waitEventsParameters) = 0;

    virtual ze_result_t appendMIBBStart(uint64_t address, size_t predication, bool secondLevel) = 0;
    virtual ze_result_t appendMIBBEnd() = 0;
    virtual ze_result_t appendMINoop() = 0;
    virtual ze_result_t appendPipeControl(void *dstPtr, uint64_t value) = 0;
    virtual ze_result_t appendSoftwareTag(const char *data) = 0;
    virtual ze_result_t appendWaitOnMemory(void *desc, void *ptr, uint64_t data, ze_event_handle_t signalEventHandle, bool useQwordData) = 0;
    virtual ze_result_t appendWriteToMemory(void *desc, void *ptr,
                                            uint64_t data) = 0;
    virtual ze_result_t appendWaitExternalSemaphores(uint32_t numExternalSemaphores, const ze_external_semaphore_ext_handle_t *hSemaphores,
                                                     const ze_external_semaphore_wait_params_ext_t *params, ze_event_handle_t hSignalEvent,
                                                     uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents) = 0;
    virtual ze_result_t appendSignalExternalSemaphores(uint32_t numExternalSemaphores, const ze_external_semaphore_ext_handle_t *hSemaphores,
                                                       const ze_external_semaphore_signal_params_ext_t *params, ze_event_handle_t hSignalEvent,
                                                       uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents) = 0;
    virtual ze_result_t hostSynchronize(uint64_t timeout) = 0;

    MOCKABLE_VIRTUAL ze_result_t getDeviceHandle(ze_device_handle_t *phDevice);
    MOCKABLE_VIRTUAL ze_result_t getContextHandle(ze_context_handle_t *phContext);
    virtual uint32_t getOrdinal() const;
    ze_result_t getFlags(ze_command_list_flags_t *pFlags);
    virtual ze_result_t getImmediateIndex(uint32_t *pIndex);
    ze_result_t getImmediateFlags(ze_command_queue_flags_t *pFlags);
    ze_result_t getImmediateMode(ze_command_queue_mode_t *pMode);
    ze_result_t getImmediatePriority(ze_command_queue_priority_t *pPriority);
    virtual ze_result_t isImmediate(ze_bool_t *pIsImmediate);
    ze_result_t isMutableExp(ze_bool_t *pIsMutable);
    MOCKABLE_VIRTUAL ze_result_t visit(const ze_command_visit_ext_desc_t *desc);

    virtual ze_result_t appendCommandLists(uint32_t numCommandLists, ze_command_list_handle_t *phCommandLists,
                                           ze_event_handle_t hSignalEvent, uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents,
                                           CommandListExecutionInternalOptions &internalOptions) = 0;

    virtual ze_result_t appendHostFunction(ze_host_function_callback_t pHostFunction,
                                           void *pUserData,
                                           const void *pNext,
                                           ze_event_handle_t hSignalEvent,
                                           uint32_t numWaitEvents,
                                           ze_event_handle_t *phWaitEvents,
                                           CmdListHostFunctionParameters &parameters) = 0;

    static CommandList *create(Device *device, NEO::EngineGroupType engineGroupType,
                               ze_command_list_flags_t flags, ze_result_t &resultValue,
                               bool internalUsage) {
        return create(device, engineGroupType, flags, resultValue, internalUsage, 0u);
    }
    static CommandList *create(Device *device, NEO::EngineGroupType engineGroupType,
                               ze_command_list_flags_t flags, ze_result_t &resultValue,
                               bool internalUsage, uint32_t estimatedNumberOfCommands);
    static CommandList *createImmediate(Device *device,
                                        const ze_command_queue_desc_t *desc,
                                        bool internalUsage, NEO::EngineGroupType engineGroupType,
                                        ze_result_t &resultValue) {
        return createImmediate(device, desc, internalUsage, engineGroupType, resultValue, 0u);
    }
    static CommandList *createImmediate(Device *device,
                                        const ze_command_queue_desc_t *desc,
                                        bool internalUsage, NEO::EngineGroupType engineGroupType,
                                        ze_result_t &resultValue,
                                        uint8_t powerHint);

    static CommandList *createImmediate(Device *device,
                                        const ze_command_queue_desc_t *desc,
                                        bool internalUsage, NEO::EngineGroupType engineGroupType, NEO::CommandStreamReceiver *csr,
                                        ze_result_t &resultValue) {
        return createImmediate(device, desc, internalUsage, engineGroupType, csr, resultValue, 0u);
    }
    static CommandList *createImmediate(Device *device,
                                        const ze_command_queue_desc_t *desc,
                                        bool internalUsage, NEO::EngineGroupType engineGroupType, NEO::CommandStreamReceiver *csr,
                                        ze_result_t &resultValue,
                                        uint8_t powerHint);

    static CommandList *fromHandle(ze_command_list_handle_t handle) {
        return static_cast<CommandList *>(handle);
    }

    static bool isExternalHostPtrAlloc(NEO::GraphicsAllocation *alloc) {
        return alloc && alloc->getAllocationType() == NEO::AllocationType::externalHostPtr;
    }

    static ze_result_t setKernelState(Kernel *kernel, const ze_group_size_t groupSizes, void **arguments);
    static ze_result_t setKernelStateArgument(const NEO::ArgDescriptor &argDescriptor, void *argument, size_t argSize, const void *argValue);
    static bool isKernelStateArgumentSizeValid(const NEO::ArgDescriptor &argDescriptor, size_t argSize);
    static ze_result_t cloneAppendKernelExtensions(const ze_base_desc_t *desc, void *&outPnext);
    static void freeClonedAppendKernelExtensions(void *pNext);
    static ze_result_t cloneAppendMemoryCopyExtensions(const ze_base_desc_t *desc, void *&outPnext);
    static void freeClonedAppendMemoryCopyExtensions(void *pNext);
    static ze_result_t cloneAppendEventExtensions(const ze_base_desc_t *desc, void *&outPnext);
    static void freeClonedAppendEventExtensions(void *pNext);

    inline ze_command_list_handle_t toHandle() { return this; }

    uint32_t getCommandListPerThreadScratchSize(uint32_t slotId) const {
        return commandListPerThreadScratchSize[slotId];
    }

    MOCKABLE_VIRTUAL void setAdditionalDispatchKernelArgsFromLaunchParams(NEO::EncodeDispatchKernelArgs &dispatchKernelArgs, const CmdListKernelLaunchParams &launchParams) const;
    void setAdditionalDispatchKernelArgsFromKernel(NEO::EncodeDispatchKernelArgs &dispatchKernelArgs, const Kernel *kernel) const;
    MOCKABLE_VIRTUAL bool canSkipImplicitInOrderDependency(CmdListKernelLaunchParams &launchParams, const Kernel &kernel);
    bool isProgrammaticDependentLaunchEnabled() const;

    ze_result_t validateLaunchParams(const Kernel &kernel, const CmdListKernelLaunchParams &launchParams, const ze_group_count_t &threadGroupDimensions) const;

    void setAdditionalBlitPropertiesFromMemoryCopyParams(NEO::BlitProperties &blitProperties, const CmdListMemoryCopyParams &memoryCopyParams) const;

    void setOrdinal(uint32_t ord) { ordinal = ord; }
    NEO::QueueThrottle getQueueThrottle() const { return this->queueThrottle; }
    void setQueueThrottle(NEO::QueueThrottle throttle) { this->queueThrottle = throttle; }
    void setCommandListPerThreadScratchSize(uint32_t slotId, uint32_t size) {
        UNRECOVERABLE_IF(slotId > 1);
        commandListPerThreadScratchSize[slotId] = size;
    }

    NEO::ScratchSpaceController *getCommandListUsedScratchController() const {
        return usedScratchController;
    }

    void setCommandListUsedScratchController(NEO::ScratchSpaceController *scratchController) {
        usedScratchController = scratchController;
    }

    uint64_t getPatchedScratchAddress() const {
        return patchedScratchAddress;
    }

    void setPatchedScratchAddress(uint64_t scratchAddress) {
        patchedScratchAddress = scratchAddress;
    }

    uint32_t getCommandListSLMEnable() const {
        return commandListSLMEnabled;
    }

    void setCommandListSLMEnable(bool isSLMEnabled) {
        commandListSLMEnabled = isSLMEnabled;
    }

    NEO::PreemptionMode getCommandListPreemptionMode() const {
        return commandListPreemptionMode;
    }

    UnifiedMemoryControls getUnifiedMemoryControls() const {
        return unifiedMemoryControls;
    }

    bool hasIndirectAllocationsAllowed() const {
        return indirectAllocationsAllowed;
    }

    std::vector<std::weak_ptr<Kernel>> &getPrintfKernelContainer() {
        return this->printfKernelContainer;
    }

    void storePrintfKernel(Kernel *kernel);
    void removeDeallocationContainerData();
    void removeHostPtrAllocations();
    void removeMemoryPrefetchAllocations();
    void storeAppendResourcesForReuse();
    NEO::GraphicsAllocation *reserveQueryKernelTimestampsData(size_t size, size_t &offsetInAllocation);
    void eraseDeallocationContainerEntry(NEO::GraphicsAllocation *allocation);
    void eraseResidencyContainerEntry(NEO::GraphicsAllocation *allocation);
    bool isCopyOnly(bool copyOffloadOperation) const {
        return NEO::EngineHelper::isCopyOnlyEngineType(engineGroupType) || (copyOffloadOperation && this->isCopyOffloadEnabled());
    }
    bool isCopyOffloadEnabled() const { return copyOffloadMode != CopyOffloadModes::disabled; }
    CopyOffloadMode getCopyOffloadModeForOperation(bool offloadAllowed) const { return offloadAllowed ? copyOffloadMode : CopyOffloadModes::disabled; }

    bool isInternal() const {
        return internalUsage;
    }
    bool containsCooperativeKernels() const {
        return containsCooperativeKernelsFlag;
    }
    bool isMemoryPrefetchRequested() const {
        return performMemoryPrefetch;
    }

    enum class CommandListType : uint32_t {
        typeRegular = 0u,
        typeImmediate = 1u
    };

    virtual ze_result_t initialize(Device *device, NEO::EngineGroupType engineGroupType, ze_command_list_flags_t flags) = 0;
    virtual ~CommandList();

    bool getContainsStatelessUncachedResource() { return containsStatelessUncachedResource; }
    std::map<const void *, NEO::GraphicsAllocation *> &getHostPtrMap() {
        return hostPtrMap;
    };

    const NEO::StreamProperties &getRequiredStreamState() const {
        return requiredStreamState;
    }
    const NEO::StreamProperties &getFinalStreamState() const {
        return finalStreamState;
    }
    NEO::StreamProperties &getRequiredStreamState() {
        return requiredStreamState;
    }
    NEO::StreamProperties &getFinalStreamState() {
        return finalStreamState;
    }

    auto getCommandsToPatch() {
        return std::span(commandsToPatch.begin(), commandsToPatch.end());
    }

    CmdListReturnPoints &getReturnPoints() {
        return returnPoints;
    }

    uint32_t getReturnPointsSize() const {
        return static_cast<uint32_t>(returnPoints.size());
    }

    void migrateSharedAllocations();

    bool getSystolicModeSupport() const {
        return systolicModeSupport;
    }

    NEO::PrefetchContext &getPrefetchContext() {
        return prefetchContext;
    }

    AppendedMemAdviseOperations &getMemAdviseOperations() {
        return memAdviseOperations;
    }

    NEO::HeapAddressModel getCmdListHeapAddressModel() const {
        return this->cmdListHeapAddressModel;
    }

    void setCmdListContext(ze_context_handle_t contextHandle) {
        this->hContext = contextHandle;
    }

    ze_context_handle_t getCmdListContext() const {
        return this->hContext;
    }

    uint32_t getPartitionCount() const {
        return this->partitionCount;
    }

    void setStagingCopiesAllowed(bool allowed) {
        this->stagingCopiesAllowed = allowed;
    }

    void setImageCopyOffloadAllowed(bool allowed) {
        this->imageCopyOffloadAllowed = allowed;
    }

    bool isImmediateType() const {
        return (this->cmdListType == CommandListType::typeImmediate);
    }

    bool isRequiredQueueUncachedMocs() const {
        return requiresQueueUncachedMocs;
    }

    Device *getDevice() const {
        return this->device;
    }

    NEO::CommandContainer &getCmdContainer() {
        DEBUG_BREAK_IF(isImmediateType() && this->cmdQImmediate == nullptr);
        return this->commandContainer;
    }

    void setEstimatedNumberOfCommands(uint32_t estimatedNumberOfCommands) {
        this->estimatedNumberOfCommands = estimatedNumberOfCommands;
    }

    NEO::CommandStreamReceiver *getCsr(bool copyOffload) const;
    NEO::CommandStreamReceiver *getCsr(bool copyOffload, ze_result_t &returnValue);
    TaskCountType getTaskCount(bool copyOffload) const;

    ze_result_t ensureImmediateResourcesInitialized() {
        if (!isImmediateType() || (this->cmdQImmediate != nullptr) || (this->immediateResourcesInitializationResult != ZE_RESULT_SUCCESS)) {
            return this->immediateResourcesInitializationResult;
        }
        this->immediateResourcesInitializationResult = initializeImmediateResources();
        return this->immediateResourcesInitializationResult;
    }

    bool hasKernelWithAssert() {
        return kernelWithAssertAppended;
    }

    bool hasMidThreadPreemptionKernel() const {
        return midThreadPreemptionKernelAppended;
    }

    bool hasExternalDependency() const {
        return externalDependencyProgrammed;
    }

    bool isHeaplessModeEnabled() const {
        return heaplessModeEnabled;
    }

    bool isInOrderCounterWaitRequired(const Event *event) const;

    bool getCmdListBatchBufferFlag() const {
        return dispatchCmdListBatchBufferAsPrimary;
    }

    bool getCmdListStateBaseAddressTracking() const {
        return stateBaseAddressTracking;
    }

    bool getCmdListScratchAddressPatchingEnabled() const {
        return scratchAddressPatchingEnabled;
    }
    bool isTaskCountUpdateFenceRequired() const {
        return taskCountUpdateFenceRequired;
    }

    bool isStatelessBuiltinsEnabled() const {
        return statelessBuiltinsEnabled;
    }

    bool areSharedSystemAllocationsAllowed() const {
        return sharedSystemAllocationsAllowed;
    }

    bool isTextureCacheFlushPending() const {
        return textureCacheFlushPending;
    }

    void setTextureCacheFlushPending(bool isPending) {
        textureCacheFlushPending = isPending;
    }

    bool consumeTextureCacheFlushPending() {
        bool wasPending = textureCacheFlushPending;
        textureCacheFlushPending = false;
        return wasPending;
    }

    NEO::EngineGroupType getEngineGroupType() const {
        return engineGroupType;
    }

    bool isClosed() const {
        return closedCmdList;
    }
    ze_result_t obtainLaunchParamsFromExtensions(const ze_base_desc_t *desc, CmdListKernelLaunchParams &launchParams) const;
    ze_result_t obtainMemoryCopyParamsFromExtensions(const ze_base_desc_t *desc, CmdListMemoryCopyParams &memoryCopyParams, bool writesOnly) const;
    ze_result_t obtainCustomOperationParamsFromExtensions(const ze_base_desc_t *desc, CmdListCustomOperationParams &customOperationParams) const;
    static ze_result_t obtainWaitEventParamsFromExtensions(const ze_base_desc_t *desc, CmdListWaitEventParameters &waitEventParams);
    static ze_result_t obtainSignalEventParamsFromExtensions(const ze_base_desc_t *desc, CmdListSignalEventParameters &signalEventParams);

    void setGraphCaptureTarget(Graph *graph) {
        this->graphCapture = graph;
    }

    Graph *getGraphCaptureTarget() const {
        return this->graphCapture;
    }

    bool isCapturingGraph() const {
        return this->graphCapture != nullptr;
    }

    void setIsGraphInstantiationTarget(bool value) {
        this->isGraphInstantiationTarget = value;
    }

    bool getIsGraphInstantiationTarget() const {
        return this->isGraphInstantiationTarget;
    }

    Graph *releaseGraphCaptureTarget() {
        return std::exchange(this->graphCapture, nullptr);
    }

    template <CaptureApi api, typename... TArgs>
    ze_result_t capture(TArgs... apiArgs) {
        auto ret = L0::captureCommand<api>(*this, this->graphCapture, this->flatCapture.get(), apiArgs...);
        if (ret == ZE_RESULT_ERROR_NOT_AVAILABLE) [[likely]] {
            // not captured, so the command is appended to this command list
            this->commandContainer.incrementNumAppendedCommands();
        }
        return ret;
    }

    inline bool getIsWalkerWithProfilingEnqueued() {
        return this->isWalkerWithProfilingEnqueued;
    }

    inline bool getAndClearIsWalkerWithProfilingEnqueued() {
        bool retVal = this->isWalkerWithProfilingEnqueued;
        this->isWalkerWithProfilingEnqueued = false;
        return retVal;
    }
    uint32_t getFrontEndPatchListCount() const {
        return frontEndPatchListCount;
    }

    uint32_t getHostFunctionWithMemorySynchronizationCount() const {
        return hostFunctionWithMemorySynchronizationCount;
    }

    uint32_t getHostFunctionWithoutMemorySynchronizationCount() const {
        return hostFunctionWithoutMemorySynchronizationCount;
    }

    size_t getTotalNoopSpace() const {
        return totalNoopSpace + this->getInOrderExecDeviceRequiredSize() + this->getInOrderExecHostRequiredSize();
    }

    void forceDisableInOrderWaits() { inOrderWaitsDisabled = true; }

    ze_command_list_flags_t getCmdListFlags() const {
        return flags;
    }

    void setPatchingPreamble(bool patching);
    void setFlushTagUpdateBeforeNextSubmission(bool value) { this->flushTagUpdateBeforeNextSubmission = value; }

    uint32_t getActiveScratchPatchElements() const {
        return activeScratchPatchElements;
    }
    uint32_t getActiveScratchSizePatchElements() const {
        return activeScratchSizePatchElements;
    }
    bool isDualStreamCopyOffloadOperation(bool offloadOperation) const { return (getCopyOffloadModeForOperation(offloadOperation) == CopyOffloadModes::dualStream); }
    bool isRegularDualStreamCopyOffloadOperation(bool offloadOperation) const { return !isImmediateType() && isDualStreamCopyOffloadOperation(offloadOperation); }
    CommandList *getCopyOffloadSubCmdList(size_t queueIndex) const { return copyOffloadStreamUsed[queueIndex] ? copyOffloadSubCmdLists[queueIndex] : nullptr; }
    bool isCopyOffloadStreamUsed() const;
    bool isResidencyBoundOnClose() const;
    void bindResidencyInDefaultContext();
    void saveLatestTagAndTaskCount(NEO::GraphicsAllocation *tagGpuAllocation, TaskCountType submittedTaskCount) {
        this->latesTagGpuAllocation = tagGpuAllocation;
        this->latestTaskCount = submittedTaskCount;
    }
    uint64_t getLatestTagGpuAddress() const {
        return this->latesTagGpuAllocation == nullptr ? 0 : this->latesTagGpuAllocation->getGpuAddress();
    }
    NEO::GraphicsAllocation *getLatestTagGpuAllocation() const {
        return this->latesTagGpuAllocation;
    }
    TaskCountType getLatestTaskCount() const {
        return this->latestTaskCount;
    }

    bool isInSynchronousMode() const {
        return this->isSyncModeQueue;
    }

    void addCleanupCallback(zex_command_list_cleanup_callback_fn_t callback, void *userData) {
        this->cleanupCallbacks.emplace_back(callback, userData);
    }

    void executeCleanupCallbacks();
    bool verifyMemory(const void *allocationPtr,
                      const void *expectedData,
                      size_t sizeOfComparison,
                      uint32_t comparisonMode);

    bool isBcsSplitEnabled() const { return (bcsSplitMode != BcsSplitParams::BcsSplitMode::disabled); }
    void setForSubCopyBcsSplit();
    bool isPatchPreambleEnabled() const { return patchPreambleEnabled; }
    void setupPatchPreambleEnabled(bool initValue);

    virtual void appendMultiPartitionPrologue(uint32_t partitionDataSize) = 0;
    virtual void appendMultiPartitionEpilogue() = 0;
    virtual bool kernelMemoryPrefetchEnabled() const = 0;
    virtual bool isImplicitInOrderDependencyReplaceable(const CmdListKernelLaunchParams &launchParams) = 0;
    virtual bool isProgrammaticWaitCounterReady(const CmdListKernelLaunchParams &launchParams) = 0;

    void setStreamPropertiesDefaultSettings(NEO::StreamProperties &streamProperties);
    void enableInOrderExecution();
    uint32_t getCopyOffloadHostCounterSlot();
    bool isInOrderExecutionEnabled() const { return inOrderExecInfo.get(); }
    bool isInOrderExecutionRequested() const { return NEO::isValueSet(flags, ZE_COMMAND_LIST_FLAG_IN_ORDER); }
    void storeReferenceTsToMappedEvents(bool clear);
    void addToMappedEventList(Event *event);
    const std::vector<Event *> &peekMappedEventList() { return mappedTsEventList; }
    void clearInOrderExecCounterAllocation();
    void enableSynchronizedDispatch(NEO::SynchronizedDispatchMode mode);
    NEO::SynchronizedDispatchMode getSynchronizedDispatchMode() const { return synchronizedDispatchMode; }
    void enableCopyOperationOffload();
    ze_command_queue_priority_t getImmediateQueuePriority() const { return immediateQueuePriority; }
    bool isCopyOffloadCmdQImmediate(const CommandQueue *cmdQ) const;
    void setInterruptEventsCsr(NEO::CommandStreamReceiver &csr);
    void addInterruptEvent(Event *event) { interruptEvents.push_back(event); }
    std::shared_ptr<NEO::InOrderExecInfo> &getInOrderExecInfo() { return inOrderExecInfo; }
    size_t getInOrderExecDeviceRequiredSize() const;
    uint64_t getInOrderExecDeviceGpuAddress() const;
    size_t getInOrderExecHostRequiredSize() const;
    size_t getInOrderExecHostSlotRequiredSize() const;
    uint64_t getInOrderExecHostGpuAddress(uint32_t hostCounterSlot) const;
    uint32_t getInOrderHostCounterSlot(bool copyOffloadOperation) {
        if (!isDualStreamCopyOffloadOperation(copyOffloadOperation) || !inOrderExecInfo->isHostStorageDuplicated()) [[likely]] {
            return DualStreamCopyOffload::mainStreamHostCounterSlot;
        }
        return getCopyOffloadHostCounterSlot();
    }
    void addInOrderHostCountersToResidency(NEO::CommandContainer &container) const;
    void enableBcsSplit();
    void storeEventsForBcsSplit(BcsSplitParams::SplitEventPackage *package);
    BcsSplitParams::CmdListsForSplitContainer getRegularCmdListsForSplit(size_t totalTransferSize, size_t perEngineMaxSize, size_t splitQueuesCount);
    const std::vector<CommandList *> &getSubCmdListsForRecordedBcsSplit() const { return subCmdListsForRecordedBcsSplit; }
    const std::vector<BcsSplitParams::SplitEventPackage *> &getEventsForRecordedBcsSplit() const { return eventsForRecordedBcsSplit; }

    void disableFlatCapture();

    RecordedApiCommands *getFlatCapture() {
        return flatCapture.get();
    }

    const RecordedApiCommands *getFlatCapture() const {
        return flatCapture.get();
    }

    void getPatchPreambleFullData(uint64_t &outCounterValue,
                                  uint64_t *&outHostAddress,
                                  uint64_t &outHostGpuAddress,
                                  NEO::GraphicsAllocation *&outHostNodeGraphicsAllocation,
                                  uint64_t &outDeviceGpuAddress,
                                  NEO::GraphicsAllocation *&outDeviceNodeGraphicsAllocation);
    uint32_t getImmediateQueuePartitionCount() const;
    bool isImmediateQueueWaitForPreambleSaved() const;

    virtual void handlePostSyncPrintfAndAssert(bool hangDetected) {};

    AsyncPatchContainer &getAsyncPatchContainer() {
        return asyncPatchContainer;
    }

    size_t getHostFunctionsPatchSize() const {
        return hostFunctionsPatchSize;
    }

    size_t getAsyncPatchlistPatchSize() const {
        return asyncPatchlistPatchSize;
    }
    void resetAsyncPatchlist() {
        asyncPatchContainer.clear();
        asyncPatchlistPatchSize = 0;
    }

    size_t getActiveScratchPatchElemsPatchSize() const {
        return activeScratchPatchElemsPatchSize;
    }

    size_t getFrontEndPatchSize() const {
        return frontEndPatchSize;
    }

    size_t getTotalNoopSpacePatchSize() const {
        return totalNoopSpacePatchSize;
    }

    bool disallowNoopDispatchForWaitEvents(bool noopDispatchPresent) {
        return noopDispatchPresent && this->allowCbWaitEventsNoopDispatch == false;
    }

  protected:
    CommandQueue *getImmediateQueue(bool copyOffload) const;
    bool isCopyOffloadWriteEngineAllowed(uint32_t copyEngineOrdinal) const;
    CommandQueue *createCopyOffloadCmdQImmediate(NEO::CommandStreamReceiver *copyCsr, uint32_t ordinal, bool queueOwnershipTaken);
    void initializeFlatCapture();
    void resetFlatCapture();

    using CleanupCallbackT = std::pair<zex_command_list_cleanup_callback_fn_t, void *>;

    ze_result_t initializeImmediateResources();
    NEO::CommandStreamReceiver *obtainCsrForImmediateCmdList(ze_result_t &returnValue, bool &queueOwnershipTaken);

    virtual void dispatchHostFunction(ze_host_function_callback_t pHostFunction,
                                      void *pUserData,
                                      bool memorySynchronizationRequired) = 0;

    virtual void addHostFunctionToPatchCommands(const NEO::HostFunction &hostFunction, bool memorySynchronizationRequired) = 0;

    static void NEO_HOST_FUNCTION_CALLBACK semaphoreWaitHostFunction(void *data);
    static void NEO_HOST_FUNCTION_CALLBACK semaphoreSignalHostFunction(void *data);

    NEO::GraphicsAllocation *getAllocationFromHostPtrMap(const void *buffer, uint64_t bufferSize, bool copyOffload);
    NEO::GraphicsAllocation *getAllocationFromHostPtrMap(const void *buffer, uint64_t bufferSize, bool copyOffload, bool *nonUsmHostPtrPartialOverlapFound);
    NEO::GraphicsAllocation *getAllocationFromHostPtrMap(const void *buffer, uint64_t bufferSize, bool copyOffload, bool *nonUsmHostPtrPartialOverlapFound, bool writableRequired);
    NEO::GraphicsAllocation *getHostPtrAlloc(const void *buffer, uint64_t bufferSize, bool hostCopyAllowed, bool copyOffload);
    bool setupTimestampEventForMultiTile(Event *signalEvent);
    bool isTimestampEventForMultiTile(Event *signalEvent);
    bool getDcFlushRequired(bool externalCondition) const {
        return externalCondition ? dcFlushSupport : false;
    }
    MOCKABLE_VIRTUAL void synchronizeEventList(uint32_t numWaitEvents, ze_event_handle_t *waitEventList);

    bool isNonDualStreamCopyOffloadOperation(bool offloadOperation) const { return offloadOperation && !isDualStreamCopyOffloadOperation(offloadOperation); }
    void registerWalkerWithProfilingEnqueued(Event *event);
    bool forceStateless(size_t size) const {
        return (this->cmdListHeapAddressModel == NEO::HeapAddressModel::globalStateless) || this->isStatelessBuiltinsEnabled() || size >= 4ull * MemoryConstants::gigaByte;
    }

    void ensureSubCmdLists(size_t count);
    void destroyRecordedBcsSplitResources();
    virtual void ensureCopyOffloadSubCmdList(size_t queueIndex);

    std::map<const void *, NEO::GraphicsAllocation *> hostPtrMap;
    NEO::PrivateAllocsToReuseContainer ownedPrivateAllocations;
    std::vector<NEO::GraphicsAllocation *> patternAllocations;
    std::vector<NEO::TagNodeBase *> patternTags;
    std::vector<NEO::GraphicsAllocation *> queryKernelTimestampsDataAllocations;
    std::vector<std::weak_ptr<Kernel>> printfKernelContainer;
    std::vector<CleanupCallbackT> cleanupCallbacks;
    std::vector<Event *> mappedTsEventList;
    std::vector<Event *> interruptEvents;
    std::vector<BcsSplitParams::SplitEventPackage *> eventsForRecordedBcsSplit;
    std::vector<CommandList *> subCmdListsForRecordedBcsSplit;
    std::array<CommandList *, DualStreamCopyOffload::numCopyOffloadQueues> copyOffloadSubCmdLists{}; // regular cmd list: copy engine streams for dual stream copy offload operations

    struct ExternalSemaphoreHostFunctionData {
        CommandList &cmdList;
        const ExternalSemaphoreOperationData operationData;
        std::list<ExternalSemaphoreHostFunctionData>::iterator self;
    };
    std::list<ExternalSemaphoreHostFunctionData> externalSemaphoreHostFunctionData;
    std::mutex externalSemaphoreHostFunctionDataMutex;

    std::shared_ptr<NEO::InOrderExecInfo> inOrderExecInfo;

    NEO::CommandContainer commandContainer;

    CmdListReturnPoints returnPoints;
    NEO::StreamProperties requiredStreamState{};
    NEO::StreamProperties finalStreamState{};
    CommandsToPatch commandsToPatch{};
    UnifiedMemoryControls unifiedMemoryControls;
    NEO::PrefetchContext prefetchContext;
    AppendedMemAdviseOperations memAdviseOperations;
    NEO::L1CachePolicy l1CachePolicyData{};
    NEO::EncodeDummyBlitWaArgs dummyBlitWa{};
    AsyncPatchContainer asyncPatchContainer{};

    int64_t currentSurfaceStateBaseAddress = NEO::StreamProperty64::initValue;
    int64_t currentDynamicStateBaseAddress = NEO::StreamProperty64::initValue;
    int64_t currentIndirectObjectBaseAddress = NEO::StreamProperty64::initValue;
    int64_t currentBindingTablePoolBaseAddress = NEO::StreamProperty64::initValue;

    TaskCountType latestTaskCount = 0;

    NEO::GraphicsAllocation *latesTagGpuAllocation = nullptr;
    ze_context_handle_t hContext = nullptr;
    CommandQueue *cmdQImmediate = nullptr;
    std::array<CommandQueue *, DualStreamCopyOffload::numCopyOffloadQueues> cmdQImmediateCopyOffload{};
    size_t activeCopyOffloadQueueIndex = DualStreamCopyOffload::copyOffloadReadIndex;
    size_t latestCopyOffloadQueueIndex = DualStreamCopyOffload::copyOffloadReadIndex;
    NEO::CommandStreamReceiver *preassignedImmediateCsr = nullptr;
    Device *device = nullptr;
    NEO::ScratchSpaceController *usedScratchController = nullptr;
    uint64_t patchedScratchAddress = 0;
    Graph *graphCapture = nullptr;                    // immediate cmdlist graph capturing
    std::unique_ptr<RecordedApiCommands> flatCapture; // regular cmdlist capturing
    bool isGraphInstantiationTarget = false;          // regular cmdlist used to replay recorded (immediate) graph commands

    size_t minimalSizeForBcsSplit = 4 * MemoryConstants::megaByte;
    size_t cmdListCurrentStartOffset = 0;
    size_t maxFillPatternSizeForCopyEngine = 0;
    size_t totalNoopSpace = 0;
    size_t hostFunctionsPatchSize = 0;
    size_t asyncPatchlistPatchSize = 0;
    size_t activeScratchPatchElemsPatchSize = 0;
    size_t frontEndPatchSize = 0;
    size_t totalNoopSpacePatchSize = 0;
    size_t queryKernelTimestampsDataUsedSize = 0;

    static constexpr bool cmdListDefaultDisableOverdispatch = true;
    static constexpr bool cmdListDefaultPipelineSelectModeSelected = true;

    uint32_t commandListPerThreadScratchSize[2]{};

    ze_command_queue_desc_t immediateCmdListQueueDesc = {};
    std::optional<int> immediateQueuePriorityLevel = std::nullopt;
    ze_command_queue_priority_t immediateQueuePriority = ZE_COMMAND_QUEUE_PRIORITY_NORMAL;
    NEO::SynchronizedDispatchMode requestedSynchronizedDispatchMode = NEO::SynchronizedDispatchMode::disabled;
    ze_result_t immediateResourcesInitializationResult = ZE_RESULT_SUCCESS;

    ze_command_list_flags_t flags = 0u;
    NEO::PreemptionMode commandListPreemptionMode = NEO::PreemptionMode::Initial;
    NEO::EngineGroupType engineGroupType = NEO::EngineGroupType::maxEngineGroups;
    NEO::HeapAddressModel cmdListHeapAddressModel = NEO::HeapAddressModel::privateHeaps;
    std::optional<uint32_t> ordinal = std::nullopt;

    CommandListType cmdListType = CommandListType::typeRegular;
    CopyOffloadMode copyOffloadMode = CopyOffloadModes::disabled;
    BcsSplitParams::BcsSplitMode bcsSplitMode = BcsSplitParams::BcsSplitMode::disabled;
    NEO::SynchronizedDispatchMode synchronizedDispatchMode = NEO::SynchronizedDispatchMode::disabled;
    uint32_t partitionCount = 1;
    uint32_t defaultMocsIndex = 0;
    int32_t defaultPipelinedThreadArbitrationPolicy = NEO::ThreadArbitrationPolicy::NotPresent;
    uint32_t maxLocalSubRegionSize = 0;
    uint32_t frontEndPatchListCount = 0;
    uint32_t activeScratchPatchElements = 0;
    uint32_t activeScratchSizePatchElements = 0;
    uint32_t hostFunctionWithMemorySynchronizationCount = 0;
    uint32_t hostFunctionWithoutMemorySynchronizationCount = 0;
    uint32_t openMetricQueryCount = 0;
    uint32_t syncDispatchQueueId = std::numeric_limits<uint32_t>::max();
    size_t minMiddleSizeForBuiltinBufferCopyWith8ByteAccess = std::numeric_limits<size_t>::max();
    size_t minMiddleSizeForBuiltinBufferCopyWithMaxGroupSize = std::numeric_limits<size_t>::max();
    uint32_t estimatedNumberOfCommands = 0;
    NEO::BuiltIn::AddressingMode defaultBuiltInMode;
    NEO::QueueThrottle queueThrottle = NEO::QueueThrottle::MEDIUM;
    NEO::SWTags::CounterContext swTagCounters{};

    uint8_t powerHint = 0u;
    bool isSyncModeQueue = false;
    bool isTbxMode = false;
    bool flushTagUpdateBeforeNextSubmission = false;
    bool csrReassignmentAllowed = false;
    bool commandListSLMEnabled = false;
    bool requiresQueueUncachedMocs = false;
    bool immediateCmdListHeapSharing = false;
    bool sharedHeapReservationsValid = false;
    bool indirectAllocationsAllowed = false;
    bool internalUsage = false;
    bool containsCooperativeKernelsFlag = false;
    bool containsStatelessUncachedResource = false;
    bool performMemoryPrefetch = false;
    bool frontEndStateTracking = false;
    bool dcFlushSupport = false;
    bool crossEngineCacheFlushRequired = false;
    bool systolicModeSupport = false;
    bool pipelineSelectStateTracking = false;
    bool stateComputeModeTracking = false;
    bool stateBaseAddressTracking = false;
    bool doubleSbaWa = false;
    bool containsAnyKernel = false;
    bool compactL3FlushEventPacket = false;
    bool dynamicHeapRequired = false;
    bool kernelWithAssertAppended = false;
    bool midThreadPreemptionKernelAppended = false;
    bool externalDependencyProgrammed = false;
    bool dispatchCmdListBatchBufferAsPrimary = false;
    bool copyThroughLockedPtrEnabled = false;
    bool stagingCopiesAllowed = true;
    bool imageCopyOffloadAllowed = true;
    bool isSmallBarConfigPresent = false;
    bool useOnlyGlobalTimestamps = false;
    bool heaplessModeEnabled = false;
    bool scratchAddressPatchingEnabled = false;
    bool taskCountUpdateFenceRequired = false;
    bool statelessBuiltinsEnabled = false;
    bool l3FlushAfterPostSyncEnabled = false;
    bool systemMemoryFenceInPostSyncRequired = false;
    bool sharedSystemAllocationsAllowed = false;
    bool textureCacheFlushPending = false;
    bool closedCmdList = false;
    bool isWalkerWithProfilingEnqueued = false;
    bool shouldRegisterEnqueuedWalkerWithProfiling = false;
    bool programmaticDependentLaunchEnabled = false;
    bool inOrderWaitsDisabled = false;
    bool swTagsEnabled = false;
    bool swTagScopeActive = false;
    bool patchPreambleEnabled = false;
    bool frontEndControllerEnabled = false;
    bool copyOffloadWriteEngineSupported = false;
    bool copyOffloadHintRequested = false;
    std::array<bool, DualStreamCopyOffload::numCopyOffloadQueues> copyOffloadStreamUsed{};
    bool copyOffloadWriteStreamAllowed = false;
    bool copyOffloadStreamRecordingActive = false;
    bool useInternalCopyEngine = false;
    bool debuggerQueueNotified = false;
    bool allowCbWaitEventsNoopDispatch = false;
};

using CommandListAllocatorFn = CommandList *(*)(uint32_t);
extern CommandListAllocatorFn commandListFactory[];
extern CommandListAllocatorFn commandListFactoryImmediate[];

template <uint32_t gfxCoreFamily, typename CommandListType>
struct CommandListPopulateFactory {
    CommandListPopulateFactory() {
        commandListFactory[gfxCoreFamily] = CommandList::Allocator<CommandListType>::allocate;
    }
};

template <uint32_t gfxCoreFamily, typename CommandListType>
struct CommandListImmediatePopulateFactory {
    CommandListImmediatePopulateFactory() {
        commandListFactoryImmediate[gfxCoreFamily] = CommandList::Allocator<CommandListType>::allocate;
    }
};

} // namespace L0
