/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/source/command_stream/csr_definitions.h"
#include "shared/source/command_stream/task_count_helper.h"
#include "shared/source/helpers/debug_helpers.h"
#include "shared/source/utilities/mockable_virtual_defaults.h"

#include "level_zero/core/source/cmdlist/cmdlist_hw.h"
#include "level_zero/core/source/cmdlist/cmdlist_memory_copy_params.h"

#include <array>
#include <atomic>
#include <limits>
#include <mutex>
#include <optional>
#include <type_traits>
#include <utility>
#include <vector>

namespace NEO {
struct SvmAllocationData;
struct CompletionStamp;
struct StagingTransferStatus;
class LinearStream;
enum class WaitStatus;
} // namespace NEO

namespace L0 {
using CsrMutex = std::recursive_mutex;
using MutexLock = std::unique_lock<CsrMutex>;

struct EventPool;
struct Event;
inline constexpr size_t commonImmediateCommandSize = 4 * MemoryConstants::kiloByte;

struct CmdListImmediateAppendParams {
    ze_event_handle_t hSignalEvent = nullptr;
    uint32_t numWaitEvents = 0;
    bool hasStallingCmds = true;
};

struct CpuMemCopyInfo {
    void *const dstPtr;
    void *const srcPtr;
    const size_t size;
    MemAllocInfo dstAllocInfo{};
    MemAllocInfo srcAllocInfo{};
    bool dstIsImportedHostPtr = false;
    bool srcIsImportedHostPtr = false;
    bool dstIsPartialOverlapNonUsmHostPtr = false;
    bool srcIsPartialOverlapNonUsmHostPtr = false;

    CpuMemCopyInfo(void *dstPtr, void *srcPtr, size_t size) : dstPtr(dstPtr), srcPtr(srcPtr), size(size) {}

    void forEachCachedHostAlloc(void (NEO::GraphicsAllocation::*action)()) const {
        auto dstCachedHostAlloc = this->dstAllocInfo.cachedHostAlloc;
        auto srcCachedHostAlloc = this->srcAllocInfo.cachedHostAlloc;
        if (dstCachedHostAlloc) {
            (dstCachedHostAlloc->*action)();
        }
        if (srcCachedHostAlloc && srcCachedHostAlloc != dstCachedHostAlloc) {
            (srcCachedHostAlloc->*action)();
        }
    }
};

template <GFXCORE_FAMILY gfxCoreFamily>
struct CommandListCoreFamilyImmediate : public CommandListCoreFamily<gfxCoreFamily> {
    using GfxFamily = typename NEO::GfxFamilyMapper<gfxCoreFamily>::GfxFamily;
    using BaseClass = CommandListCoreFamily<gfxCoreFamily>;
    using BaseClass::assignInOrderExecInfoToEvent;
    using BaseClass::BaseClass;
    using BaseClass::copyThroughLockedPtrEnabled;
    using BaseClass::getCopyOffloadModeForOperation;
    using BaseClass::getCsr;
    using BaseClass::isCopyOffloadEnabled;
    using BaseClass::isCopyOnly;
    using BaseClass::isDualStreamCopyOffloadOperation;
    using BaseClass::isInOrderExecutionEnabled;
    using BaseClass::isSkippingInOrderBarrierAllowed;
    using BaseClass::isTbxMode;
    using BaseClass::patternAllocations;

    using ComputeFlushMethodType = NEO::CompletionStamp (CommandListCoreFamilyImmediate<gfxCoreFamily>::*)(NEO::LinearStream &, size_t, bool, bool, NEO::AppendOperations, bool);

    CommandListCoreFamilyImmediate(uint32_t numIddsPerBlock);

    HOT_SECTION ze_result_t appendLaunchKernel(ze_kernel_handle_t kernelHandle,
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

    ze_result_t appendBarrier(ze_event_handle_t hSignalEvent,
                              uint32_t numWaitEvents,
                              ze_event_handle_t *phWaitEvents,
                              CmdListWaitEventParameters &waitEventsParameters, CmdListSignalEventParameters &signalEventParameters) override;

    ze_result_t appendMemoryCopy(void *dstptr,
                                 const void *srcptr,
                                 size_t size,
                                 ze_event_handle_t hSignalEvent,
                                 uint32_t numWaitEvents,
                                 ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams) override;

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

    ze_result_t appendMemoryFill(void *ptr, const void *pattern,
                                 size_t patternSize, size_t size,
                                 ze_event_handle_t hSignalEvent,
                                 uint32_t numWaitEvents,
                                 ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams) override;

    ze_result_t appendSignalEvent(ze_event_handle_t hEvent, CmdListSignalEventParameters &signalEventParameters) override;

    ze_result_t appendEventReset(ze_event_handle_t hEvent) override;

    ze_result_t appendPageFaultCopy(NEO::GraphicsAllocation *dstAllocation,
                                    NEO::GraphicsAllocation *srcAllocation,
                                    size_t size, bool flushHost, size_t offset) override;

    ze_result_t appendWaitOnEvents(uint32_t numEvents, ze_event_handle_t *phEvent, CmdListWaitEventParameters &waitEventParams) override;

    ze_result_t appendMetricMemoryBarrier() override;
    ze_result_t appendMetricStreamerMarker(zet_metric_streamer_handle_t hMetricStreamer, uint32_t value) override;
    ze_result_t appendMetricQueryBegin(zet_metric_query_handle_t hMetricQuery) override;
    ze_result_t appendMetricQueryEnd(zet_metric_query_handle_t hMetricQuery, ze_event_handle_t hSignalEvent,
                                     uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents) override;

    ze_result_t appendWriteGlobalTimestamp(uint64_t *dstptr, ze_event_handle_t hSignalEvent,
                                           uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents,
                                           CmdListWaitEventParameters &waitEventParams) override;

    ze_result_t appendQueryKernelTimestamps(uint32_t numEvents, ze_event_handle_t *phEvents, void *dstptr,
                                            const size_t *pOffsets, ze_event_handle_t hSignalEvent,
                                            uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents,
                                            CmdListWaitEventParameters &waitEventsParameters) override;

    ze_result_t appendMemoryCopyFromContext(void *dstptr, ze_context_handle_t hContextSrc, const void *srcptr,
                                            size_t size, ze_event_handle_t hSignalEvent,
                                            uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams) override;

    ze_result_t appendImageCopyFromMemoryExt(ze_image_handle_t hDstImage,
                                             const void *srcPtr,
                                             const ze_image_region_t *pDstRegion,
                                             uint32_t srcRowPitch,
                                             uint32_t srcSlicePitch,
                                             ze_event_handle_t hEvent,
                                             uint32_t numWaitEvents,
                                             ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams) override;

    ze_result_t appendImageCopyToMemoryExt(void *dstPtr,
                                           ze_image_handle_t hSrcImage,
                                           const ze_image_region_t *pSrcRegion,
                                           uint32_t destRowPitch,
                                           uint32_t destSlicePitch,
                                           ze_event_handle_t hEvent,
                                           uint32_t numWaitEvents,
                                           ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams) override;

    ze_result_t appendImageCopy(ze_image_handle_t dst, ze_image_handle_t src,
                                ze_event_handle_t hEvent,
                                uint32_t numWaitEvents,
                                ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams) override;

    ze_result_t appendImageCopyRegion(ze_image_handle_t hDstImage,
                                      ze_image_handle_t hSrcImage,
                                      const ze_image_region_t *pDstRegion,
                                      const ze_image_region_t *pSrcRegion,
                                      ze_event_handle_t hEvent,
                                      uint32_t numWaitEvents,
                                      ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams) override;

    ze_result_t appendMemoryRangesBarrier(uint32_t numRanges,
                                          const size_t *pRangeSizes,
                                          const void **pRanges,
                                          ze_event_handle_t hSignalEvent,
                                          uint32_t numWaitEvents,
                                          ze_event_handle_t *phWaitEvents,
                                          CmdListWaitEventParameters &waitEventParams) override;

    ze_result_t appendWaitOnMemory(void *desc, void *ptr, uint64_t data, ze_event_handle_t signalEventHandle, bool useQwordData) override;

    ze_result_t appendWriteToMemory(void *desc, void *ptr,
                                    uint64_t data) override;

    ze_result_t appendWaitExternalSemaphores(uint32_t numExternalSemaphores, const ze_external_semaphore_ext_handle_t *hSemaphores,
                                             const ze_external_semaphore_wait_params_ext_t *params, ze_event_handle_t hSignalEvent,
                                             uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents) override;

    ze_result_t hostSynchronize(uint64_t timeout) override;

    ze_result_t close() override {
        return ZE_RESULT_SUCCESS;
    }

    MOCKABLE_VIRTUAL ze_result_t executeCommandListImmediateWithFlushTask(bool performMigration, bool hasStallingCmds, bool hasRelaxedOrderingDependencies, NEO::AppendOperations appendOperation,
                                                                          bool copyOffloadSubmission, bool requireTaskCountUpdate,
                                                                          MutexLock *outerLock,
                                                                          std::unique_lock<std::mutex> *outerLockForIndirect);
    ze_result_t executeCommandListImmediateWithFlushTaskImpl(bool performMigration, bool hasStallingCmds, bool hasRelaxedOrderingDependencies, NEO::AppendOperations appendOperation,
                                                             bool requireTaskCountUpdate,
                                                             CommandQueue *cmdQ,
                                                             MutexLock *outerLock,
                                                             std::unique_lock<std::mutex> *outerLockForIndirect);
    ze_result_t appendCommandLists(uint32_t numCommandLists, ze_command_list_handle_t *phCommandLists,
                                   ze_event_handle_t hSignalEvent, uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents,
                                   CommandListExecutionInternalOptions &internalOptions) override;
    ze_result_t appendHostFunction(
        ze_host_function_callback_t pHostFunction,
        void *pUserData,
        const void *pNext,
        ze_event_handle_t hSignalEvent,
        uint32_t numWaitEvents,
        ze_event_handle_t *phWaitEvents,
        CmdListHostFunctionParameters &parameters) override;

    NEO::CompletionStamp flushRegularTask(NEO::LinearStream &cmdStreamTask, size_t taskStartOffset, bool hasStallingCmds, bool hasRelaxedOrderingDependencies, NEO::AppendOperations appendOperation, bool requireTaskCountUpdate);
    NEO::CompletionStamp flushImmediateRegularTask(NEO::LinearStream &cmdStreamTask, size_t taskStartOffset, bool hasStallingCmds, bool hasRelaxedOrderingDependencies, NEO::AppendOperations appendOperation, bool requireTaskCountUpdate);
    NEO::CompletionStamp flushImmediateRegularTaskHeapless(NEO::LinearStream &cmdStreamTask, size_t taskStartOffset, bool hasStallingCmds, bool hasRelaxedOrderingDependencies, NEO::AppendOperations appendOperation, bool requireTaskCountUpdate);
    NEO::CompletionStamp flushBcsTask(NEO::LinearStream &cmdStreamTask, size_t taskStartOffset, bool hasStallingCmds, bool hasRelaxedOrderingDependencies, bool requireTaskCountUpdate, NEO::AppendOperations appendOperation, NEO::CommandStreamReceiver *csr);

    template <bool streamStatesSupported>
    void handleHeapsAndResidencyForImmediateRegularTask(void *&sshCpuBaseAddress);
    void handleDebugSurfaceStateUpdate(NEO::IndirectHeap *ssh);

    ze_result_t checkAvailableSpace(uint32_t numEvents, bool hasRelaxedOrderingDependencies, size_t commandSize, bool requestCommandBufferInLocalMem) {
        return this->checkAvailableSpace(numEvents, hasRelaxedOrderingDependencies, commandSize, requestCommandBufferInLocalMem, false);
    }
    MOCKABLE_VIRTUAL ze_result_t checkAvailableSpace(uint32_t numEvents, bool hasRelaxedOrderingDependencies, size_t commandSize, bool requestCommandBufferInLocalMem, bool copyOperation);
    template <typename AppendFunctionT>
        requires std::is_invocable_r_v<ze_result_t, AppendFunctionT>
    ze_result_t appendAndFlush(const CmdListImmediateAppendParams &params, AppendFunctionT &&append);
    template <typename AppendMetricCommandsFunctionT>
    ze_result_t appendMetricCommandsAndFlush(AppendMetricCommandsFunctionT &&appendMetricCommands, ze_event_handle_t hSignalEvent,
                                             uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents);
    void updateDispatchFlagsWithRequiredStreamState(NEO::DispatchFlags &dispatchFlags);

    MOCKABLE_VIRTUAL ze_result_t flushImmediate(ze_result_t inputRet, bool performMigration, bool hasStallingCmds, bool hasRelaxedOrderingDependencies,
                                                NEO::AppendOperations appendOperation, bool copyOffloadSubmission, ze_event_handle_t hSignalEvent, bool requireTaskCountUpdate,
                                                MutexLock *outerLock,
                                                std::unique_lock<std::mutex> *outerLockForIndirect);

    ze_result_t appendBarrierWithCopyOffloadSynchronization(ze_event_handle_t hSignalEvent, uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents,
                                                            CmdListWaitEventParameters &waitEventsParameters, bool isStallingOperation);

    bool preferCopyThroughLockedPtr(CpuMemCopyInfo &cpuMemCopyInfo, ze_event_handle_t hSignalEvent, uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents);
    bool isSuitableUSMHostAlloc(NEO::SvmAllocationData *alloc);
    bool isSuitableUSMDeviceAlloc(NEO::SvmAllocationData *alloc);
    bool isSuitableUSMSharedAlloc(NEO::SvmAllocationData *alloc);
    ze_result_t performCpuMemcpy(const CpuMemCopyInfo &cpuMemCopyInfo, ze_event_handle_t hSignalEvent, uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents);
    void *obtainLockedPtrFromDevice(NEO::SvmAllocationData *alloc, void *ptr, bool &lockingFailed);
    TransferType getTransferType(const CpuMemCopyInfo &cpuMemCopyInfo);
    size_t getCpuCopyThreshold(TransferType transferType, bool isHostPtrStaged);
    bool isBarrierRequired();
    bool hasPendingInOrderWork() const;
    bool hasPendingStagingDependency() const;
    bool areTaskCountsReady(TaskCountType mainTaskCount, TaskCountType copyOffloadTaskCount) const;
    void recordStagingDependency();
    bool isRelaxedOrderingDispatchAllowed(uint32_t numWaitEvents, bool copyOffload) override;
    void handlePostSyncPrintfAndAssert(bool hangDetected) final;

  protected:
    using BaseClass::inOrderExecInfo;

    void printKernelsPrintfOutput(bool hangDetected);
    ze_result_t flushInOrderCounterSignal() override;
    MOCKABLE_VIRTUAL ze_result_t synchronizeInOrderExecution(uint64_t timeout, bool copyOffloadSync) const;
    ze_result_t hostSynchronize(uint64_t timeout, bool handlePostWaitOperations);
    bool isOnBatteryForHostSynchronize(NEO::CommandStreamReceiver *csr, TaskCountType taskCountToWait) const;
    NEO::WaitStatus waitForQueueCompletion(CommandQueue *queue, NEO::CommandStreamReceiver *csr, TaskCountType taskCountToWait, uint64_t timeoutNs, bool batteryAwareWait) const;
    void tryReassignCsrAtSafeTransitionPoint();
    bool isCsrReassignmentSafe() const;
    void releasePreviousCsrCompletionTarget();
    bool hasStallingCmdsForRelaxedOrdering(uint32_t numWaitEvents, bool relaxedOrderingDispatch) const;
    void setupFlushMethod(const NEO::RootDeviceEnvironment &rootDeviceEnvironment) override;
    ze_result_t allocateOrReuseKernelPrivateMemoryIfNeeded(Kernel *kernel, uint32_t sizePerHwThread) override;
    CommandQueue *getCmdQImmediate(CopyOffloadMode copyOffloadMode) const;
    size_t selectCopyOffloadQueueIndex(const void *dstPtr, size_t dstSize, const NEO::GraphicsAllocation *explicitDstAlloc, std::optional<NEO::SvmAllocationData *> &dstSvmAlloc) const;

    class CopyOffloadQueueSelectionScope : NEO::NonCopyableAndNonMovableClass {
      public:
        CopyOffloadQueueSelectionScope(CommandListCoreFamilyImmediate &cmdList, const void *dstPtr, size_t dstSize, const NEO::GraphicsAllocation *explicitDstAlloc) : cmdList(cmdList) {
            this->cmdList.activeCopyOffloadQueueIndex = this->cmdList.selectCopyOffloadQueueIndex(dstPtr, dstSize, explicitDstAlloc, this->dstSvmAlloc);
        }
        ~CopyOffloadQueueSelectionScope() {
            this->cmdList.activeCopyOffloadQueueIndex = DualStreamCopyOffload::copyOffloadReadIndex;
        }
        const std::optional<NEO::SvmAllocationData *> &getDstSvmAlloc() const { return this->dstSvmAlloc; }

      protected:
        CommandListCoreFamilyImmediate &cmdList;
        std::optional<NEO::SvmAllocationData *> dstSvmAlloc;
    };

    NEO::LinearStream *getOptionalEpilogueCmdStream(NEO::LinearStream *taskCmdStream, NEO::AppendOperations appendOperation);

    bool hasDependenciesForStaging(uint32_t numWaitEvents) const;
    bool isValidForStagingTransfer(const CpuMemCopyInfo &cpuMemCopyInfo, uint32_t numWaitEvents);
    bool isStagingAllowedForCopy(const CpuMemCopyInfo &cpuMemCopyInfo);
    bool isHostPtrStagedForCopy(const CpuMemCopyInfo &cpuMemCopyInfo, const void *hostPtr, uint32_t numWaitEvents);
    bool isValidForStagingImageTransfer(const void *ptr, size_t size, uint32_t numWaitEvents);
    MOCKABLE_VIRTUAL ze_result_t appendStagingMemoryCopy(const CpuMemCopyInfo &cpuMemCopyInfo, ze_event_handle_t hSignalEvent, CmdListMemoryCopyParams &memoryCopyParams);
    MOCKABLE_VIRTUAL ze_result_t appendStagingImageTransfer(ze_image_handle_t hImage, const void *ptr, const ze_image_region_t *pRegion, size_t rowPitch, size_t slicePitch, bool isRead, ze_event_handle_t hSignalEvent, CmdListMemoryCopyParams &memoryCopyParams);
    bool tryAppendStagingImageTransfer(ze_image_handle_t hImage, const void *ptr, const ze_image_region_t *&pRegion, ze_image_region_t &tmpRegion, uint32_t rowPitch, uint64_t slicePitch, bool isRead, uint32_t numWaitEvents, ze_event_handle_t hSignalEvent, CmdListMemoryCopyParams &memoryCopyParams, ze_result_t &result);
    ze_result_t handlePostStagingTransferSync(Event *event, bool isSingleTransfer, ze_event_handle_t hSignalEvent, bool relaxedOrdering);
    ze_result_t stagingStatusToL0(const NEO::StagingTransferStatus &status) const;
    size_t estimateAdditionalSizeAppendRegularCommandLists(uint32_t numCommandLists, ze_command_list_handle_t *phCommandLists, CommandListExecutionInternalOptions &internalOptions);
    void tryResetKernelWithAssertFlag();
    ze_result_t estimatePerfCountersCommandsSize(Event *signalEvent, size_t &perfCountersCommandsSize);
    ze_result_t reserveScratchSpaceForKernel(ze_kernel_handle_t kernelHandle, uint32_t externalPerThreadScratchSizeSlot0, uint32_t externalPerThreadScratchSizeSlot1);
    void obtainAllocData(CpuMemCopyInfo &cpuMemCopyInfo, bool copyOffload, const std::optional<NEO::SvmAllocationData *> &dstSvmAlloc);
    size_t estimateCommandSizeForImageCopyBlit(ze_image_handle_t hImage, const ze_image_region_t *pRegion) const;
    size_t estimateCommandSizeForImageToImageCopyBlit(ze_image_handle_t hDstImage, ze_image_handle_t hSrcImage, const ze_image_region_t *pDstRegion, const ze_image_region_t *pSrcRegion) const;
    size_t estimateCopyBlitCommandsSize(size_t nBlits, size_t sizePerBlit, bool isWriteSplitCandidate) const;

    MOCKABLE_VIRTUAL void checkAssert();
    ComputeFlushMethodType computeFlushMethod = nullptr;
    uint64_t relaxedOrderingCounter = 0;
    std::atomic<bool> dependenciesPresent{false};
    uint64_t stagingDependencyCounterValue = 0;
    uint32_t stagingDependencyAllocationOffset = 0;
    uint32_t stagingDependencyHostCounterSlot = 0;
    struct SynchronizationTaskCounts {
        bool matches(TaskCountType mainTaskCount, TaskCountType copyOffloadTaskCount) const {
            return main.load() == mainTaskCount && copyOffload.load() == copyOffloadTaskCount;
        }

        void store(TaskCountType mainTaskCount, TaskCountType copyOffloadTaskCount) {
            main.store(mainTaskCount);
            copyOffload.store(copyOffloadTaskCount);
        }

        void invalidate() {
            store(invalidTaskCount, invalidTaskCount);
        }

        static constexpr TaskCountType invalidTaskCount = std::numeric_limits<TaskCountType>::max();
        std::atomic<TaskCountType> main{0};
        std::atomic<TaskCountType> copyOffload{0};
    };
    SynchronizationTaskCounts lastBarrierTaskCounts;
    SynchronizationTaskCounts lastBarrierDependencyTaskCounts;
    SynchronizationTaskCounts lastHostSynchronizeTaskCounts;
    SynchronizationTaskCounts stagingDependencyTaskCounts;
    bool areTaskCountsReady(const SynchronizationTaskCounts &taskCounts) const;
    bool waitForPreviousBarrierCompletion(TaskCountType mainTaskCount, TaskCountType copyOffloadTaskCount);
    NEO::CommandStreamReceiver *csrBeforeReassignment = nullptr;
    NEO::CommandStreamReceiver *scratchReservationCsr = nullptr;
    std::array<uint32_t, 2> reservedPerThreadScratchSize{};
    std::vector<std::pair<NEO::CommandStreamReceiver *, TaskCountType>> previousCsrsAwaitingCompletion;
    TaskCountType taskCountBeforeReassignment = 0;
    bool csrReassignmentSuspended = false;
    bool latestFlushIsHostVisible = false;
    bool keepRelaxedOrderingEnabled = false;
    std::array<bool, DualStreamCopyOffload::numCopyOffloadQueues> copyOffloadTagUpdateRequired{};
};

} // namespace L0
