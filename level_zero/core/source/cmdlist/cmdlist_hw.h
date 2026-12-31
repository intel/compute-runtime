/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/source/helpers/debug_helpers.h"
#include "shared/source/helpers/hw_mapper.h"
#include "shared/source/helpers/non_copyable_or_moveable.h"
#include "shared/source/helpers/pause_on_gpu_properties.h"
#include "shared/source/helpers/pipe_control_args.h"
#include "shared/source/helpers/vec.h"
#include "shared/source/utilities/mockable_virtual_defaults.h"

#include "level_zero/core/source/cmdlist/cmdlist.h"

#include <type_traits>

namespace NEO {
enum class ImageType;
enum class MemoryPool;
enum class TransferDirection;
struct BlitProperties;
struct EncodeDispatchKernelArgs;
struct KernelDescriptor;

} // namespace NEO

namespace L0 {
enum class BufferBuiltIn : uint32_t;

struct Event;
struct EventPool;
struct Image;
struct CmdListHostFunctionParameters;
template <typename GfxFamily>
class SWTagScope;

#pragma pack(1)
struct EventData {
    uint64_t address;
    uint64_t packetsInUse;
    uint64_t timestampSizeInDw;
};
#pragma pack()

static_assert(sizeof(EventData) == (3 * sizeof(uint64_t)),
              "This structure is consumed by GPU and has to follow specific restrictions for padding and size");

struct ResolveAlignedAllocationFlags {
    bool sharedSystemEnabled = false;
    bool hostCopyAllowed = false;
    bool copyOffload = false;
    bool checkRemoteRead = false;
};

struct AlignedAllocationData {
    NEO::SvmAllocationData *svmAllocData = nullptr;
    uintptr_t alignedAllocationPtr = 0u;
    size_t offset = 0u;
    NEO::GraphicsAllocation *alloc = nullptr;
    bool needsFlush = false;

    static AlignedAllocationData invalid() {
        return {};
    }

    static AlignedAllocationData forSystemPointer(uintptr_t alignPtr, size_t offset) {
        return {nullptr, alignPtr, offset, nullptr, true};
    }

    static AlignedAllocationData fromAllocation(NEO::SvmAllocationData *svmAllocData, uintptr_t alignedAllocationPtr, size_t offset, NEO::GraphicsAllocation *alloc, bool needsFlush) {
        return {svmAllocData, alignedAllocationPtr, offset, alloc, needsFlush};
    }
};

struct CmdListFillKernelArguments {
    size_t mainOffset = 0;
    size_t mainGroupSize = 0;
    size_t groups = 0;
    size_t rightOffset = 0;
    size_t patternOffsetRemainder = 0;
    uint32_t leftRemainingBytes = 0;
    uint32_t rightRemainingBytes = 0;
    uint32_t patternSizeInEls = 0;
};

struct CmdListEventOperation {
    size_t operationOffset = 0;
    size_t completionFieldOffset = 0;
    uint32_t operationCount = 0;
    bool workPartitionOperation = false;
    bool isTimestmapEvent = false;
};

struct CmdListHandleInOrderDependencyParams {
    bool nonWalkerInOrderCmdsChaining = false;
    bool copyOffloadOperation = false;
    bool apiRequiredExternalGraphEvent = false;
    bool userKernelOperation = false;
};

struct CmdListPrepareAppendParams {
    Event *signalEvent = nullptr;
    uint32_t numWaitEvents = 0;
    ze_event_handle_t *phWaitEvents = nullptr;
    bool synchronizedDispatch = true;
    bool requestFullSynchronizedDispatch = false;
    bool skipAddingSignalEventToResidency = false;
};

struct CmdListInOrderOperationParams {
    bool signalInOrderCounter = true;
    bool copyOffloadOperation = false;
    bool stall = false;
    bool skipAggregatedEventSignaling = false;
    bool nonWalkerInOrderCmdsChaining = false;
    bool apiRequiredExternalGraphEvent = false;
    bool userKernelOperation = false;
};

template <GFXCORE_FAMILY gfxCoreFamily>
struct CommandListCoreFamily : public CommandList {
    using GfxFamily = typename NEO::GfxFamilyMapper<gfxCoreFamily>::GfxFamily;

    using CommandList::CommandList;
    ze_result_t initialize(Device *device, NEO::EngineGroupType engineGroupType, ze_command_list_flags_t flags) override;
    void programL3(bool isSLMused);
    ~CommandListCoreFamily() override;

    ze_result_t close() override;
    ze_result_t appendEventReset(ze_event_handle_t hEvent) override;
    ze_result_t appendBarrier(ze_event_handle_t hSignalEvent, uint32_t numWaitEvents,
                              ze_event_handle_t *phWaitEvents, CmdListWaitEventParameters &waitEventsParameters,
                              CmdListSignalEventParameters &signalEventParameters) override;
    ze_result_t appendCustomOperation(const void *pNext,
                                      ze_event_handle_t hSignalEvent,
                                      uint32_t numWaitEvents,
                                      ze_event_handle_t *phWaitEvents) override;
    ze_result_t appendMemoryRangesBarrier(uint32_t numRanges,
                                          const size_t *pRangeSizes,
                                          const void **pRanges,
                                          ze_event_handle_t hSignalEvent,
                                          uint32_t numWaitEvents,
                                          ze_event_handle_t *phWaitEvents,
                                          CmdListWaitEventParameters &waitEventParams) override;
    ze_result_t appendImageCopyFromMemory(ze_image_handle_t hDstImage, const void *srcptr,
                                          const ze_image_region_t *pDstRegion,
                                          ze_event_handle_t hEvent,
                                          uint32_t numWaitEvents,
                                          ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams) override;
    ze_result_t appendImageCopyToMemory(void *dstptr, ze_image_handle_t hSrcImage,
                                        const ze_image_region_t *pSrcRegion, ze_event_handle_t hEvent,
                                        uint32_t numWaitEvents,
                                        ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams) override;
    ze_result_t appendImageCopyFromMemoryExt(ze_image_handle_t hDstImage, const void *srcptr,
                                             const ze_image_region_t *pDstRegion,
                                             uint32_t srcRowPitch, uint32_t srcSlicePitch,
                                             ze_event_handle_t hEvent,
                                             uint32_t numWaitEvents,
                                             ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams) override;
    ze_result_t appendImageCopyToMemoryExt(void *dstptr, ze_image_handle_t hSrcImage,
                                           const ze_image_region_t *pSrcRegion,
                                           uint32_t destRowPitch, uint32_t destSlicePitch,
                                           ze_event_handle_t hEvent, uint32_t numWaitEvents,
                                           ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams) override;
    ze_result_t appendImageCopyRegion(ze_image_handle_t hDstImage, ze_image_handle_t hSrcImage,
                                      const ze_image_region_t *pDstRegion, const ze_image_region_t *pSrcRegion,
                                      ze_event_handle_t hSignalEvent, uint32_t numWaitEvents,
                                      ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams) override;
    ze_result_t appendImageCopy(ze_image_handle_t hDstImage, ze_image_handle_t hSrcImage,
                                ze_event_handle_t hEvent, uint32_t numWaitEvents,
                                ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams) override;
    ze_result_t appendImageBufferCopy(Image *image, const void *memoryPtr, const AlignedAllocationData &memoryAllocation, const ze_image_region_t &region,
                                      bool copyToImage, ze_event_handle_t hEvent, uint32_t numWaitEvents,
                                      ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams);
    ze_result_t appendLaunchKernel(ze_kernel_handle_t kernelHandle,
                                   const ze_group_count_t &threadGroupDimensions,
                                   ze_event_handle_t hEvent, uint32_t numWaitEvents,
                                   ze_event_handle_t *phWaitEvents,
                                   CmdListKernelLaunchParams &launchParams) override;
    ze_result_t appendLaunchKernelIndirect(ze_kernel_handle_t kernelHandle,
                                           const ze_group_count_t &pDispatchArgumentsBuffer,
                                           ze_event_handle_t hEvent, uint32_t numWaitEvents,
                                           ze_event_handle_t *phWaitEvents, bool relaxedOrderingDispatch) override;
    ze_result_t appendLaunchKernelNonUniform(ze_kernel_handle_t kernelHandle,
                                             const CmdListNonUniformLaunchArgs &launchArgs,
                                             ze_event_handle_t hEvent, uint32_t numWaitEvents,
                                             ze_event_handle_t *phWaitEvents, bool relaxedOrderingDispatch) override;
    ze_result_t appendLaunchMultipleKernelsIndirect(uint32_t numKernels,
                                                    const ze_kernel_handle_t *kernelHandles,
                                                    const uint32_t *pNumLaunchArguments,
                                                    const ze_group_count_t *pLaunchArgumentsBuffer,
                                                    ze_event_handle_t hEvent,
                                                    uint32_t numWaitEvents,
                                                    ze_event_handle_t *phWaitEvents, bool relaxedOrderingDispatch) override;
    ze_result_t appendLaunchKernelWithArguments(ze_kernel_handle_t hKernel,
                                                const ze_group_count_t groupCounts,
                                                const ze_group_size_t groupSizes,

                                                void **pArguments,
                                                const void *pNext,
                                                ze_event_handle_t hSignalEvent,
                                                uint32_t numWaitEvents,
                                                ze_event_handle_t *phWaitEvents) override;

    ze_result_t appendLaunchKernelWithParameters(ze_kernel_handle_t hKernel,
                                                 const ze_group_count_t *pGroupCounts,
                                                 const void *pNext,
                                                 ze_event_handle_t hSignalEvent,
                                                 uint32_t numWaitEvents,
                                                 ze_event_handle_t *phWaitEvents) override;

    ze_result_t appendMemAdvise(ze_device_handle_t hDevice,
                                const void *ptr, size_t size,
                                ze_memory_advice_t advice) override;
    ze_result_t executeMemAdvise(ze_device_handle_t hDevice,
                                 const void *ptr, size_t size,
                                 ze_memory_advice_t advice) override;
    ze_result_t appendMemoryCopy(void *dstptr, const void *srcptr, size_t size,
                                 ze_event_handle_t hSignalEvent, uint32_t numWaitEvents,
                                 ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams) override;
    ze_result_t appendMemoryCopy(void *dstptr, const void *srcptr, size_t size,
                                 ze_event_handle_t hSignalEvent, uint32_t numWaitEvents,
                                 ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams,
                                 const MemAllocInfo *dstAllocInfo, const MemAllocInfo *srcAllocInfo);
    ze_result_t appendMemoryCopyWithParameters(void *dstptr, const void *srcptr, size_t size,
                                               const void *pNext,
                                               ze_event_handle_t hSignalEvent, uint32_t numWaitEvents,
                                               ze_event_handle_t *phWaitEvents,
                                               CmdListMemoryCopyParams &memoryCopyParams) override;
    ze_result_t appendPageFaultCopy(NEO::GraphicsAllocation *dstAllocation,
                                    NEO::GraphicsAllocation *srcAllocation,
                                    size_t size,
                                    bool flushHost,
                                    size_t offset) override;
    ze_result_t appendMemoryCopyRegion(void *dstPtr,
                                       const ze_copy_region_t *dstRegion,
                                       uint32_t dstPitch,
                                       uint32_t dstSlicePitch,
                                       const void *srcPtr,
                                       const ze_copy_region_t *srcRegion,
                                       uint32_t srcPitch,
                                       uint32_t srcSlicePitch,
                                       ze_event_handle_t hSignalEvent,
                                       uint32_t numWaitEvents,
                                       ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams) override;
    ze_result_t appendMemoryPrefetch(const void *ptr, size_t count) override;
    ze_result_t appendMemoryFill(void *ptr, const void *pattern,
                                 size_t patternSize, size_t size,
                                 ze_event_handle_t hSignalEvent,
                                 uint32_t numWaitEvents,
                                 ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams) override;
    ze_result_t appendMemoryFillWithParameters(void *ptr, const void *pattern,
                                               size_t patternSize, size_t size,
                                               const void *pNext,
                                               ze_event_handle_t hSignalEvent,
                                               uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents,
                                               CmdListMemoryCopyParams &memoryCopyParams) override;

    ze_result_t appendMIBBStart(uint64_t address, size_t predication, bool secondLevel) override;
    ze_result_t appendMIBBEnd() override;
    ze_result_t appendMINoop() override;
    ze_result_t appendPipeControl(void *dstPtr, uint64_t value) override;
    ze_result_t appendSoftwareTag(const char *data) override;
    ze_result_t appendWaitOnMemory(void *desc, void *ptr, uint64_t data, ze_event_handle_t signalEventHandle, bool useQwordData) override;
    ze_result_t appendWriteToMemory(void *desc, void *ptr,
                                    uint64_t data) override;
    ze_result_t appendWriteToMemory(void *desc, void *ptr,
                                    uint64_t data, bool *requireTaskCountUpdate);

    ze_result_t appendWaitExternalSemaphores(uint32_t numExternalSemaphores, const ze_external_semaphore_ext_handle_t *hSemaphores,
                                             const ze_external_semaphore_wait_params_ext_t *params, ze_event_handle_t hSignalEvent,
                                             uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents) override;
    ze_result_t appendSignalExternalSemaphores(uint32_t numExternalSemaphores, const ze_external_semaphore_ext_handle_t *hSemaphores,
                                               const ze_external_semaphore_signal_params_ext_t *params, ze_event_handle_t hSignalEvent,
                                               uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents) override;

    ze_result_t appendQueryKernelTimestamps(uint32_t numEvents, ze_event_handle_t *phEvents, void *dstptr,
                                            const size_t *pOffsets, ze_event_handle_t hSignalEvent,
                                            uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents,
                                            CmdListWaitEventParameters &waitEventsParameters) override;
    ze_result_t hostSynchronize(uint64_t timeout) override;

    ze_result_t appendSignalEvent(ze_event_handle_t hEvent, CmdListSignalEventParameters &signalEventParameters) override;
    ze_result_t appendWaitOnEvents(uint32_t numEvents, ze_event_handle_t *phEvent, CmdListWaitEventParameters &waitEventParams) override;
    void appendWaitOnInOrderDependency(NEO::GraphicsAllocation *deviceCounterAlloc, uint64_t deviceBaseCounterGpuVa, uint32_t deviceCounterPartitionCount, CommandToPatchContainer *outListCommands,
                                       uint64_t waitValue, uint32_t offset, bool relaxedOrderingAllowed, bool implicitDependency,
                                       bool skipAddingWaitEventsToResidency, bool noopDispatch, bool dualStreamCopyOffloadOperation);
    void appendWaitOnPatchPreamble(NEO::InOrderExecEventHelper &eventInOrderHelper, CommandToPatchContainer *outListCommands, bool skipAddingWaitEventsToResidency, bool dualStreamCopyOffloadOperation);
    bool isResolveIoqDependencyWithBarrier(bool implicitDependency, bool copyOnlyWait, bool dualStreamCopyOffloadOperation) const;
    MOCKABLE_VIRTUAL void appendSignalInOrderDependencyCounter(Event *signalEvent, bool copyOffloadOperation, bool stall, bool textureFlushRequired, bool skipAggregatedEventSignaling);
    void handleInOrderDependencyCounter(Event *signalEvent, CmdListHandleInOrderDependencyParams &params);
    void handleInOrderCounterOverflow(bool copyOffloadOperation);
    ze_result_t prepareAppend(const CmdListPrepareAppendParams &params, CmdListWaitEventParameters &waitEventsParameters);
    template <typename SignalEventSetupT>
        requires std::is_invocable_v<SignalEventSetupT, Event &>
    ze_result_t prepareAppend(const CmdListPrepareAppendParams &params, CmdListWaitEventParameters &waitEventsParameters, SignalEventSetupT &&setupSignalEvent);
    template <typename SignalEventSetupT>
        requires std::is_invocable_v<SignalEventSetupT, Event &>
    ze_result_t prepareAppendAfterWaitEvents(const CmdListPrepareAppendParams &params, SignalEventSetupT &&setupSignalEvent);
    void finalizeInOrderOperation(Event *signalEvent, const CmdListInOrderOperationParams &params);
    void finalizeAppend(Event *signalEvent, const CmdListInOrderOperationParams &params);

    ze_result_t appendWriteGlobalTimestamp(uint64_t *dstptr, ze_event_handle_t hSignalEvent,
                                           uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents,
                                           CmdListWaitEventParameters &waitEventParams) override;
    ze_result_t appendMemoryCopyFromContext(void *dstptr, ze_context_handle_t hContextSrc, const void *srcptr,
                                            size_t size, ze_event_handle_t hSignalEvent,
                                            uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams) override;
    void appendMultiPartitionPrologue(uint32_t partitionDataSize) override;
    void appendMultiPartitionEpilogue() override;
    void appendEventForProfilingAllWalkers(Event *event, void **syncCmdBuffer, CommandToPatchContainer *outTimeStampSyncCmds, bool beforeWalker, bool singlePacketEvent, bool skipAddingEventToResidency, bool copyOperation);
    void appendPerfCountersCommands(NEO::PerformanceCounters &perfCounters, NEO::TagNodeBase &perfCounterNode, bool begin);
    ze_result_t addEventsToCmdList(uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents, CmdListWaitEventParameters &waitEventsParameters);

    MOCKABLE_VIRTUAL void appendSynchronizedDispatchInitializationSection();
    MOCKABLE_VIRTUAL void appendSynchronizedDispatchCleanupSection();
    ze_result_t appendCommandLists(uint32_t numCommandLists, ze_command_list_handle_t *phCommandLists,
                                   ze_event_handle_t hSignalEvent, uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents,
                                   CommandListExecutionInternalOptions &internalOptions) override;
    ze_result_t appendHostFunction(ze_host_function_callback_t pHostFunction,
                                   void *pUserData,
                                   const void *pNext,
                                   ze_event_handle_t hSignalEvent,
                                   uint32_t numWaitEvents,
                                   ze_event_handle_t *phWaitEvents,
                                   CmdListHostFunctionParameters &parameters) override;
    ze_result_t reserveSpace(size_t size, void **ptr) override;
    ze_result_t reset() override;

    size_t getReserveSshSize();
    MOCKABLE_VIRTUAL bool handleCounterBasedEventOperations(Event *signalEvent, bool skipAddingEventToResidency);
    bool isCbEventBoundToCmdList(Event *event) const;
    bool kernelMemoryPrefetchEnabled() const override;
    bool isImplicitInOrderDependencyReplaceable(const CmdListKernelLaunchParams &launchParams) override;
    bool isProgrammaticWaitCounterReady(const CmdListKernelLaunchParams &launchParams) override;
    void setupProgrammaticWait(const CmdListKernelLaunchParams &launchParams, Kernel &kernel);
    void assignInOrderExecInfoToEvent(Event *event, bool apiRequiredExternalGraphEvent);
    bool hasInOrderDependencies() const;
    MOCKABLE_VIRTUAL void appendSignalEventPostWalker(Event *event, void **syncCmdBuffer, CommandToPatchContainer *outTimeStampSyncCmds, bool skipBarrierForEndProfiling, bool skipAddingEventToResidency, bool copyOperation);
    bool isUsingAdditionalBlitProperties() const { return useAdditionalBlitProperties; }
    bool useZeroedPatternInMemoryFill(CmdListMemoryCopyParams &memoryCopyParams) const;
    bool doParamsRequireCopyOnly(CmdListMemoryCopyParams &memoryCopyParams) const;

  protected:
    void setupEventParamsForInOrderBarrierSkip(ze_event_handle_t hSignalEvent, bool apiRequiredExternalGraphEvent);
    void dispatchHostFunction(ze_host_function_callback_t pHostFunction,
                              void *pUserData,
                              bool memorySynchronizationRequired) override;
    void addHostFunctionToPatchCommands(const NEO::HostFunction &hostFunction, bool memorySynchronizationRequired) override;

    MOCKABLE_VIRTUAL ze_result_t appendMemoryCopyKernelWithGA(uintptr_t dstPtr, NEO::GraphicsAllocation *dstPtrAlloc,
                                                              uint64_t dstOffset, uintptr_t srcPtr,
                                                              NEO::GraphicsAllocation *srcPtrAlloc,
                                                              uint64_t srcOffset, uint64_t size,
                                                              uint64_t elementSize, BufferBuiltIn builtin,
                                                              const NEO::BuiltIn::AddressingMode &builtInMode,
                                                              Event *signalEvent,
                                                              CmdListKernelLaunchParams &launchParams);

    COLD_SECTION void appendBlitPauseCommands(bool beforeBlit, bool copyOffloadOperation);
    NEO::PauseOnGpuProperties::PauseSelection selectBlitPauses(bool copyOffloadOperation) const;
    COLD_SECTION void programPauseOnEnqueueCommands(void *beforeWorkloadCommands, void *afterWorkloadCommands);

    MOCKABLE_VIRTUAL ze_result_t appendMemoryCopyBlit(uintptr_t dstPtr,
                                                      NEO::GraphicsAllocation *dstPtrAlloc,
                                                      uint64_t dstOffset, uintptr_t srcPtr,
                                                      NEO::GraphicsAllocation *srcPtrAlloc,
                                                      uint64_t srcOffset,
                                                      uint64_t size,
                                                      Event *signalEvent,
                                                      CmdListMemoryCopyParams &memoryCopyParams);

    MOCKABLE_VIRTUAL ze_result_t appendFrontEndCopy(NEO::GraphicsAllocation *dstAlloc, size_t dstOffset,
                                                    NEO::GraphicsAllocation *srcAlloc, size_t srcOffset,
                                                    size_t size, ze_event_handle_t hSignalEvent,
                                                    uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents,
                                                    CmdListMemoryCopyParams &memoryCopyParams);

    MOCKABLE_VIRTUAL ze_result_t appendMemoryCopyBlitRegion(AlignedAllocationData *srcAllocationData,
                                                            AlignedAllocationData *dstAllocationData,
                                                            ze_copy_region_t srcRegion,
                                                            ze_copy_region_t dstRegion, const Vec3<size_t> &copySize,
                                                            size_t srcRowPitch, size_t srcSlicePitch,
                                                            size_t dstRowPitch, size_t dstSlicePitch,
                                                            const Vec3<size_t> &srcSize, const Vec3<size_t> &dstSize,
                                                            Event *signalEvent,
                                                            uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams);

    MOCKABLE_VIRTUAL ze_result_t appendMemoryCopyKernel2d(AlignedAllocationData *dstAlignedAllocation, AlignedAllocationData *srcAlignedAllocation,
                                                          BufferBuiltIn builtin, const NEO::BuiltIn::AddressingMode &builtInMode,
                                                          const ze_copy_region_t *dstRegion,
                                                          uint32_t dstPitch, size_t dstOffset,
                                                          const ze_copy_region_t *srcRegion, uint32_t srcPitch,
                                                          size_t srcOffset, Event *signalEvent,
                                                          uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents,
                                                          CmdListWaitEventParameters &waitEventParamters);

    MOCKABLE_VIRTUAL ze_result_t appendMemoryCopyKernel3d(AlignedAllocationData *dstAlignedAllocation, AlignedAllocationData *srcAlignedAllocation,
                                                          BufferBuiltIn builtin, const NEO::BuiltIn::AddressingMode &builtInMode,
                                                          const ze_copy_region_t *dstRegion,
                                                          uint32_t dstPitch, uint32_t dstSlicePitch, size_t dstOffset,
                                                          const ze_copy_region_t *srcRegion, uint32_t srcPitch,
                                                          uint32_t srcSlicePitch, size_t srcOffset,
                                                          Event *signalEvent, uint32_t numWaitEvents,
                                                          ze_event_handle_t *phWaitEvents, CmdListWaitEventParameters &waitEventParamters);

    MOCKABLE_VIRTUAL ze_result_t appendBlitFill(void *ptr, const void *pattern,
                                                size_t patternSize, size_t size,
                                                Event *signalEvent,
                                                uint32_t numWaitEvents,
                                                ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams);

    MOCKABLE_VIRTUAL ze_result_t appendCopyImageBlit(uintptr_t srcPtr, NEO::GraphicsAllocation *src,
                                                     uintptr_t dstPtr, NEO::GraphicsAllocation *dst,
                                                     const Vec3<size_t> &srcOffsets, const Vec3<size_t> &dstOffsets,
                                                     size_t srcRowPitch, size_t srcSlicePitch,
                                                     size_t dstRowPitch, size_t dstSlicePitch,
                                                     size_t bytesPerPixel, const Vec3<size_t> &copySize,
                                                     const Vec3<size_t> &srcSize, const Vec3<size_t> &dstSize,
                                                     Event *signalEvent, uint32_t numWaitEvents,
                                                     ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams,
                                                     bool isImageFromBuffer);

    virtual ze_result_t appendLaunchKernelWithParams(Kernel *kernel,
                                                     const ze_group_count_t &threadGroupDimensions,
                                                     Event *event,
                                                     CmdListKernelLaunchParams &launchParams);
    MOCKABLE_VIRTUAL ze_result_t appendLaunchKernelSplit(Kernel *kernel,
                                                         const ze_group_count_t &threadGroupDimensions,
                                                         Event *event,
                                                         CmdListKernelLaunchParams &launchParams);

    ze_result_t appendUnalignedFillKernel(bool isStateless,
                                          uint32_t unalignedSize,
                                          const AlignedAllocationData &dstAllocation,
                                          const void *pattern,
                                          Event *signalEvent,
                                          CmdListKernelLaunchParams &launchParams);

    ze_result_t appendRecordedBcsSplit(void *dstptr, const void *srcptr, size_t size, ze_event_handle_t hSignalEvent, uint32_t numWaitEvents,
                                       ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams);

    ze_result_t appendQueryKernelTimestampsBlit(uint32_t numEvents, ze_event_handle_t *phEvents, void *dstptr,
                                                const size_t *pOffsets, ze_event_handle_t hSignalEvent,
                                                uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents,
                                                CmdListWaitEventParameters &waitEventsParameters);
    void appendCopyTimestampValueBlit(NEO::GraphicsAllocation *dstAllocation, uint64_t dstGpuAddress, NEO::GraphicsAllocation *srcAllocation, uint64_t srcGpuAddress, size_t timestampSizeInDw);
    size_t getQueryKernelTimestampsBlitCommandsSize(uint32_t numEvents) const;

    template <typename PatchSemaphoreType>
    void appendWaitOnSingleEvent(Event *event, CommandToPatchContainer *outWaitCmds, bool relaxedOrderingAllowed, bool dualStreamCopyOffload);
    void programCrossEngineTaskCountWait(NEO::CommandStreamReceiver *waitedCsr, TaskCountType taskCountToWait);

    void appendSdiInOrderCounterSignalling(uint64_t baseGpuVa, uint64_t signalValue, bool copyOffloadOperation);
    void appendSignalAggregatedEventAtomic(Event &event, bool dualStreamCopyOffload, uint64_t forceIncValue);

    ze_result_t prepareIndirectParams(const ze_group_count_t *threadGroupDimensions);
    void updateStreamPropertiesForRegularCommandLists(Kernel &kernel, bool isCooperative, const ze_group_count_t &threadGroupDimensions, bool isIndirect);
    void appendVfeStateCmdToPatch();
    void updateStreamPropertiesForFlushTaskDispatchFlags(Kernel &kernel, bool isCooperative, const ze_group_count_t &threadGroupDimensions, bool isIndirect);
    int32_t getKernelThreadArbitrationPolicy(const Kernel &kernel) const;
    void updateStreamProperties(Kernel &kernel, bool isCooperative, const ze_group_count_t &threadGroupDimensions, bool isIndirect);
    void clearCommandsToPatch();

    size_t getTotalSizeForCopyRegion(const ze_copy_region_t *region, uint32_t pitch, uint32_t slicePitch);
    bool isAppendSplitNeeded(void *dstPtr, const void *srcPtr, size_t size, NEO::TransferDirection &directionOut);
    bool isAppendSplitNeeded(bool dstLocal, bool srcLocal, size_t size, NEO::TransferDirection &directionOut, bool dstRemote, bool srcRemote);
    bool isRemoteAlloc(NEO::SvmAllocationData *allocData) const;
    bool isPeerAccessRefused(const void *ptr, size_t size, const MemAllocInfo *allocInfo);
    bool isDstSystemOrRemoteAlloc(NEO::SvmAllocationData *allocData) const;
    bool isWriteSplitCandidate(const NEO::GraphicsAllocation *dstAlloc, NEO::SvmAllocationData *dstAllocData, bool copyOffloadOperation) const;
    static bool isRemoteReadDenied(const NEO::SvmAllocationData *allocData);
    bool isCopyOffloadWriteOutsideOfDevice(const NEO::GraphicsAllocation *explicitDstAlloc, NEO::SvmAllocationData *dstAllocData) const;

    void applyMemoryRangesBarrier(uint32_t numRanges, const size_t *pRangeSizes,
                                  const void **pRanges);

    ze_result_t programSyncBuffer(Kernel &kernel, NEO::Device &device, const ze_group_count_t &threadGroupDimensions, size_t &patchIndex);
    void appendWriteKernelTimestamp(Event *event, CommandToPatchContainer *outTimeStampSyncCmds, bool beforeWalker, bool maskLsb, bool workloadPartition, bool copyOperation);
    void adjustWriteKernelTimestamp(uint64_t address, uint64_t baseAddress, CommandToPatchContainer *outTimeStampSyncCmds, bool workloadPartition, bool copyOperation, bool globalTimestamp);
    void writeTimestamp(NEO::CommandContainer &container, uint32_t regOffset, uint64_t address, bool maskLsb, bool workloadPartition, void **postSyncCmdBuffer, bool copyOperation);
    void pushTimestampPatch(CommandToPatchContainer *container, uint64_t offset, void *pDestination);
    void writeKernelTimestamp(uint64_t baseAddr, Event *event, CommandToPatchContainer *outTimeStampSyncCmds, size_t offset, bool maskLsb, bool workloadPartition, bool copyOperation, bool isGlobalTimestamp);
    void appendEventForProfiling(Event *event, CommandToPatchContainer *outTimeStampSyncCmds, bool beforeWalker, bool skipBarrierForEndProfiling, bool skipAddingEventToResidency, bool copyOperation);
    void appendEventForProfilingCopyCommand(Event *event, bool beforeWalker);
    void programStateBaseAddress(NEO::CommandContainer &container, bool useSbaProperties);
    virtual void programStateBaseAddressHook(size_t cmdBufferOffset, bool surfaceBaseAddressModify) {
    }
    void appendComputeBarrierCommand();
    NEO::PipeControlArgs createBarrierFlags();
    void appendMultiTileBarrier(NEO::Device &neoDevice);
    void appendDispatchOffsetRegister(bool workloadPartitionEvent, bool beforeProfilingCmds);
    size_t estimateBufferSizeMultiTileBarrier(const NEO::RootDeviceEnvironment &rootDeviceEnvironment);
    uint64_t getInputBufferSize(NEO::ImageType imageType, uint32_t bufferRowPitch, uint64_t bufferSlicePitch, const ze_image_region_t *region, size_t pixelSize);
    void resolveImagePitchesAndBufferSize(Image *image, const ze_image_region_t *pRegion, uint32_t &rowPitch, uint64_t &slicePitch, uint64_t &bufferSize);
    MOCKABLE_VIRTUAL AlignedAllocationData resolveAlignedAllocation(Device *device, const void *buffer, uint64_t bufferSize, const MemAllocInfo *bufferAllocInfo, const ResolveAlignedAllocationFlags &flags);
    AlignedAllocationData alignSvmAllocationData(Device *device, NEO::SvmAllocationData *svmAlloc, const void *buffer, uint64_t bufferSize, uintptr_t sourcePtr, size_t sshAlignmentOffset);
    AlignedAllocationData alignImportedHostAllocationData(NEO::GraphicsAllocation *importedHostAlloc, void *ptr);
    AlignedAllocationData alignExplicitAllocationData(NEO::GraphicsAllocation *alloc, uintptr_t sourcePtr, size_t sshAlignmentOffset);
    AlignedAllocationData alignCachedHostAllocationData(NEO::GraphicsAllocation *cachedHostAlloc, uintptr_t sourcePtr, size_t sshAlignmentOffset);
    void addVirtualReservationToResidency(NEO::SvmAllocationData *svmAlloc, const void *buffer, uint64_t bufferSize);
    size_t getAllocationOffsetForAppendBlitFill(void *ptr, NEO::GraphicsAllocation &gpuAllocation);
    static uint64_t getOffsetFromAllocationBase(const AlignedAllocationData &allocationData);
    MOCKABLE_VIRTUAL size_t getRegionOffsetForAppendMemoryCopyBlitRegion(AlignedAllocationData *allocationData);
    void handlePostSubmissionState();
    void setupBlitQueueSwitchPoints(NEO::BlitProperties &blitProperties);

    MOCKABLE_VIRTUAL void setAdditionalBlitProperties(NEO::BlitProperties &blitProperties, Event *signalEvent, uint64_t forceAggregatedEventIncValue, bool useAdditionalTimestamp);
    bool arePostBlitWACmdsRequired() const;

    void setupFillKernelArguments(size_t baseOffset,
                                  size_t patternSize,
                                  size_t dstSize,
                                  CmdListFillKernelArguments &outArguments,
                                  Kernel *kernel);
    bool compactL3FlushEvent(bool dcFlush) const {
        return this->compactL3FlushEventPacket && dcFlush;
    }
    bool eventSignalPipeControl(bool splitKernel, bool dcFlush) const {
        return splitKernel || compactL3FlushEvent(dcFlush);
    }
    MOCKABLE_VIRTUAL ze_result_t allocateOrReuseKernelPrivateMemory(Kernel *kernel, uint32_t sizePerHwThread, NEO::PrivateAllocsToReuseContainer &privateAllocsToReuse);
    virtual ze_result_t allocateOrReuseKernelPrivateMemoryIfNeeded(Kernel *kernel, uint32_t sizePerHwThread);
    CmdListEventOperation estimateEventPostSync(Event *event, uint32_t operations);
    void dispatchPostSyncCopy(uint64_t gpuAddress, uint32_t value, bool workloadPartition);
    void dispatchPostSyncCompute(uint64_t gpuAddress, uint32_t value, bool workloadPartition);
    void dispatchPostSyncCommands(const CmdListEventOperation &eventOperations, uint64_t gpuAddress, void **syncCmdBuffer, uint32_t value, bool useLastPipeControl, bool signalScope, bool skipPartitionOffsetProgramming, bool copyOperation);
    void dispatchEventRemainingPacketsPostSyncOperation(Event *event, bool copyOperation);
    void dispatchEventPostSyncOperation(Event *event, void **syncCmdBuffer, uint32_t value, bool omitFirstOperation, bool useLastPipeControl,
                                        bool skipPartitionOffsetProgramming, bool copyOperation);

    static constexpr bool checkIfAllocationImportedRequired();

    static bool containsExternalAllocation(const NEO::ResidencyContainer &residencyContainer);

    bool isKernelUncachedMocsRequired(bool kernelState);
    bool isStateCacheInvalidationWaRequired(KernelImp &kernel) const;

    void postInitComputeSetup();
    NEO::PreemptionMode obtainKernelPreemptionMode(Kernel *kernel);
    virtual bool isRelaxedOrderingDispatchAllowed(uint32_t numWaitEvents, bool copyOffload) { return false; }
    virtual void setupFlushMethod(const NEO::RootDeviceEnvironment &rootDeviceEnvironment) {}
    bool canSkipInOrderEventWait(Event &event, bool ignorCbEventBoundToCmdList) const;
    ze_result_t handleInOrderImplicitDependencies(bool relaxedOrderingAllowed, bool dualStreamCopyOffloadOperation, bool &inOrderDependenciesSent);
    bool isQwordInOrderCounter() const { return GfxFamily::isQwordInOrderCounter; }
    bool isInOrderNonWalkerSignalingRequired(const Event *event) const;
    bool isInOrderNonWalkerSignalingRequired(const Event *event, bool compactL3FlushSignal) const;
    bool isEventFlushRequiredForSignal(const Event *event) const;
    void appendFullSynchronizedDispatchInit();
    void addPatchScratchAddressInImplicitArgs(CommandsToPatch &commandsToPatch, NEO::EncodeDispatchKernelArgs &args, const NEO::KernelDescriptor &kernelDescriptor, bool kernelNeedsImplicitArgs);
    void addPatchScratchAddress(CommandsToPatch &commandsToPatch, NEO::EncodeDispatchKernelArgs &dispatchKernelArgs, const NEO::KernelDescriptor &kernelDescriptor, CmdListKernelLaunchParams &launchParams, bool kernelNeedsScratchSpace, bool kernelNeedsImplicitArgs);
    void addPatchScratchAddressInInlineData(CommandsToPatch &commandsToPatch, NEO::EncodeDispatchKernelArgs &dispatchKernelArgs, const NEO::KernelDescriptor &kernelDescriptor, CmdListKernelLaunchParams &launchParams);
    void addPatchScratchAddressInCrossThreadData(CommandsToPatch &commandsToPatch, NEO::EncodeDispatchKernelArgs &dispatchKernelArgs, const NEO::KernelDescriptor &kernelDescriptor, CmdListKernelLaunchParams &launchParams);
    void setupFlushL3Flags(bool &isFlushL3ForExternalAllocationRequired, bool &isFlushL3ForHostUsmRequired, bool isFlushL3AfterPostSync, bool isKernelUsingExternalAllocation, bool isKernelUsingSystemAllocation);
    uint64_t getInOrderIncrementValue() const;
    uint64_t getInOrderAtomicSignallingValue(bool executedByEachPartition) const;
    bool isInOrderCounterSignalPending() const;
    bool isSkippingInOrderBarrierAllowed(ze_event_handle_t hSignalEvent, uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents, bool apiRequestForGraphExternal) const;
    void encodeMiFlush(uint64_t immediateDataGpuAddress, uint64_t immediateData, NEO::MiFlushArgs &args);

    void appendCopyOperationFence(Event *signalEvent, NEO::GraphicsAllocation *srcAllocation, NEO::GraphicsAllocation *dstAllocation, bool copyEngineOperation);
    bool isDeviceToHostCopyEventFenceRequired(Event *signalEvent) const;
    bool isDeviceToHostBcsCopy(NEO::GraphicsAllocation *srcAllocation, NEO::GraphicsAllocation *dstAllocation, bool copyEngineOperation) const;
    bool singleEventPacketRequired(bool inputSinglePacketEventRequest) const;
    virtual ze_result_t flushInOrderCounterSignal() { return ZE_RESULT_SUCCESS; };
    bool isCopyOffloadAllowed(const NEO::GraphicsAllocation *srcAllocation, const NEO::GraphicsAllocation *dstAllocation, bool remoteCopy, bool localToLocalAllowed, uint32_t mipLevel) const;
    bool isSharedSystemEnabled() const;
    void emitMemAdviseForSystemCopy(const AlignedAllocationData &allocationStruct, size_t size);
    void dispatchInOrderPostOperationBarrier(Event *signalOperation, bool dcFlushRequired, bool copyOperation);
    NEO::GraphicsAllocation *getDeviceCounterAllocForResidency(NEO::GraphicsAllocation *counterDeviceAlloc);
    bool isHighPriorityImmediateCmdList() const;
    bool areBlitQueueSwitchPointsPossible() const;
    void prefetchKernelMemory(NEO::LinearStream &cmdStream, const Kernel &kernel, const NEO::GraphicsAllocation *iohAllocation, size_t iohOffset, CommandToPatchContainer *outListCommands,
                              uint64_t cmdId, size_t estimateSizeForPrefetch);
    virtual uint64_t getPrefetchCmdId() const { return std::numeric_limits<uint64_t>::max(); }
    virtual uint32_t getIohSizeForPrefetch(const Kernel &kernel, uint32_t reserveExtraSpace) const;
    std::pair<NEO::GraphicsAllocation *, size_t> getIohAllocationAndOffsetForPrefetch(const Kernel &kernel, uint32_t reserveExtraSpace, bool isThreadDataMapAllowed, bool &outThreadDataCacheHit, uint64_t &outThreadDataHash, bool &outIsThreadDataHashValid);
    virtual size_t ensureCmdBufferSpaceForPrefetch(const NEO::GraphicsAllocation &iohAllocation, size_t iohOffset) { return 0; }
    ze_result_t patchKernelProperties(CmdListKernelLaunchParams &launchParams, Kernel &kernel, const ze_group_count_t &threadGroupDimensions);
    bool transferDirectionRequiresBcsSplit(NEO::TransferDirection direction, bool isRemoteRead) const;
    std::optional<SWTagScope<GfxFamily>> emplaceSWTagScope(const char *callName, NEO::SWTags::CounterType counterType = NEO::SWTags::CounterType::none);
    size_t getDefaultMinBcsSplitSize() const;
    void calculateHostFunctionsPatchSize();
    void calculateAsyncPatchlistPatchSize();
    void calculateActiveScratchPatchElemsPatchSize();
    void calculateFrontEndPatchSize();
    void calculateTotalNoopSpacePatchSize();

    template <typename Container>
    void addResidency(const Container &allocs) {
        for (auto alloc : allocs) {
            this->commandContainer.addToResidencyContainer(alloc);
        }
    }
    template <typename... T>
        requires(std::convertible_to<T, NEO::GraphicsAllocation *> && ...)
    void addResidency(T... alloc) {
        (this->commandContainer.addToResidencyContainer(alloc), ...);
    }

    bool isCopyOffloadForFillOrStagingPreferred(bool isWriteToImageFromBuffer) const;
    bool isCopyOffloadForFillPreferred(size_t size) const;
    ze_result_t ensureDualStreamCsrInitialized(bool copyOffload) const;
    bool canUseCopyEngineForImageTransfer(Image *image) const;

    void setupFlagsForBcsSplit(CmdListMemoryCopyParams &memoryCopyParams, bool &hasStallingCmds, bool &copyOffloadFlush, const void *srcPtr, void *dstPtr, size_t srcSize, size_t dstSize);

    void signalInOrderCounterForCrossEngineWait(bool forceSignal);
    bool beginCopyOffloadStreamRecording(bool copyOffloadOperation, bool writeOutsideOfDevice);
    void endCopyOffloadStreamRecording();
    void appendWaitOnCopyOffloadStreamCompletion();

    // Regular cmd list records dual stream copy offload operations into separate copy engine command stream
    class CopyOffloadStreamScope : NEO::NonCopyableAndNonMovableClass {
      public:
        CopyOffloadStreamScope(CommandListCoreFamily &cmdList, CmdListMemoryCopyParams &memoryCopyParams, bool writeOutsideOfDevice);
        ~CopyOffloadStreamScope() {
            if (active) {
                cmdList.endCopyOffloadStreamRecording();
            }
        }

      protected:
        CommandListCoreFamily &cmdList;
        const bool active;
    };

    NEO::PauseOnGpuProperties::PendingSubmissionPauses pendingSubmissionPauses{};
    std::vector<EventData> queryKernelTimestampsHostData;
    std::optional<std::pair<uint64_t, uint32_t>> latestOperationProgrammaticWaitCounter;
    bool latestOperationSignaledOutsideInOrderCounter = false;
    bool latestOperationRequiredNonWalkerInOrderCmdsChaining = false;
    bool latestOperationIsUserKernel = false;
    bool duplicatedInOrderCounterStorageEnabled = false;
    bool inOrderAtomicSignalingEnabled = false;
    bool copyOperationFenceSupported = false;
    bool implicitSynchronizedDispatchForCooperativeKernelsAllowed = false;
    bool implicitCounterBasedEventPromotionAllowed = false;
    bool useAdditionalBlitProperties = false;
    bool isPostImageWriteFlushRequired = false;
    bool isPreImageReadFlushRequired = false;
    bool latestFlushIsDualCopyOffload = false;
    bool implicitDependencyOnPreviousCsrPending = false;
    bool isWalkerPostSyncSkipEnabled = false;
    bool postSyncRequiredForAllWalkers = false;
};

} // namespace L0
