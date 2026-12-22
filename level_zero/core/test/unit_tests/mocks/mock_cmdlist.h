/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/source/command_container/command_encoder.h"
#include "shared/source/kernel/kernel_descriptor.h"
#include "shared/test/common/test_macros/mock_method_macros.h"

#include "level_zero/core/source/cmdlist/cmdlist_host_function_parameters.h"
#include "level_zero/core/source/cmdlist/cmdlist_hw.h"
#include "level_zero/core/source/cmdlist/cmdlist_hw_immediate.h"
#include "level_zero/core/source/cmdlist/cmdlist_launch_params.h"
#include "level_zero/core/source/cmdlist/cmdlist_memory_copy_params.h"
#include "level_zero/core/source/kernel/kernel.h"
#include "level_zero/core/test/unit_tests/mock.h"
#include "level_zero/core/test/unit_tests/mocks/mock_device.h"
#include "level_zero/core/test/unit_tests/white_box.h"

#include "encode_dispatch_kernel_args_ext.h"

namespace NEO {
class GraphicsAllocation;
}

namespace L0 {
struct Device;
enum class BufferBuiltIn : uint32_t;
struct Event;

namespace ult {
struct Device;

template <GFXCORE_FAMILY gfxCoreFamily>
struct WhiteBox<::L0::CommandListCoreFamily<gfxCoreFamily>>
    : public ::L0::CommandListCoreFamily<gfxCoreFamily> {
    using GfxFamily = typename NEO::GfxFamilyMapper<gfxCoreFamily>::GfxFamily;
    using BaseClass = ::L0::CommandListCoreFamily<gfxCoreFamily>;
    using BaseClass::activeCopyOffloadQueueIndex;
    using BaseClass::addHostFunctionToPatchCommands;
    using BaseClass::addPatchScratchAddress;
    using BaseClass::addPatchScratchAddressInCrossThreadData;
    using BaseClass::addPatchScratchAddressInImplicitArgs;
    using BaseClass::addPatchScratchAddressInInlineData;
    using BaseClass::alignSvmAllocationData;
    using BaseClass::allocateOrReuseKernelPrivateMemoryIfNeeded;
    using BaseClass::allowCbWaitEventsNoopDispatch;
    using BaseClass::appendBlitFill;
    using BaseClass::appendCopyImageBlit;
    using BaseClass::appendDispatchOffsetRegister;
    using BaseClass::appendEventForProfiling;
    using BaseClass::appendEventForProfilingCopyCommand;
    using BaseClass::appendFrontEndCopy;
    using BaseClass::appendLaunchKernelWithParams;
    using BaseClass::appendMemoryCopyBlit;
    using BaseClass::appendMemoryCopyBlitRegion;
    using BaseClass::appendMultiTileBarrier;
    using BaseClass::appendSignalEventPostWalker;
    using BaseClass::appendVfeStateCmdToPatch;
    using BaseClass::appendWriteKernelTimestamp;
    using BaseClass::applyMemoryRangesBarrier;
    using BaseClass::arePostBlitWACmdsRequired;
    using BaseClass::bcsSplitMode;
    using BaseClass::beginCopyOffloadStreamRecording;
    using BaseClass::clearCommandsToPatch;
    using BaseClass::closedCmdList;
    using BaseClass::cmdListHeapAddressModel;
    using BaseClass::cmdListType;
    using BaseClass::cmdQImmediate;
    using BaseClass::cmdQImmediateCopyOffload;
    using BaseClass::commandContainer;
    using BaseClass::commandListPerThreadScratchSize;
    using BaseClass::commandListPreemptionMode;
    using BaseClass::commandsToPatch;
    using BaseClass::compactL3FlushEvent;
    using BaseClass::compactL3FlushEventPacket;
    using BaseClass::containsAnyKernel;
    using BaseClass::containsCooperativeKernelsFlag;
    using BaseClass::containsExternalAllocation;
    using BaseClass::containsSystemAllocation;
    using BaseClass::copyOffloadMode;
    using BaseClass::copyOffloadStreamRecordingActive;
    using BaseClass::copyOffloadStreamUsed;
    using BaseClass::copyOffloadSubCmdLists;
    using BaseClass::copyOffloadWriteStreamAllowed;
    using BaseClass::copyOperationFenceSupported;
    using BaseClass::crossEngineCacheFlushRequired;
    using BaseClass::currentBindingTablePoolBaseAddress;
    using BaseClass::currentDynamicStateBaseAddress;
    using BaseClass::currentIndirectObjectBaseAddress;
    using BaseClass::currentSurfaceStateBaseAddress;
    using BaseClass::dcFlushSupport;
    using BaseClass::defaultBuiltInMode;
    using BaseClass::device;
    using BaseClass::dispatchCmdListBatchBufferAsPrimary;
    using BaseClass::dispatchHostFunction;
    using BaseClass::doubleSbaWa;
    using BaseClass::duplicatedInOrderCounterStorageEnabled;
    using BaseClass::endCopyOffloadStreamRecording;
    using BaseClass::engineGroupType;
    using BaseClass::estimateBufferSizeMultiTileBarrier;
    using BaseClass::eventsForRecordedBcsSplit;
    using BaseClass::eventSignalPipeControl;
    using BaseClass::externalSemaphoreHostFunctionData;
    using BaseClass::finalStreamState;
    using BaseClass::flags;
    using BaseClass::forceStateless;
    using BaseClass::frontEndStateTracking;
    using BaseClass::getAllocationFromHostPtrMap;
    using BaseClass::getDcFlushRequired;
    using BaseClass::getHostPtrAlloc;
    using BaseClass::getInOrderIncrementValue;
    using BaseClass::getIohAllocationAndOffsetForPrefetch;
    using BaseClass::getRegionOffsetForAppendMemoryCopyBlitRegion;
    using BaseClass::getTotalSizeForCopyRegion;
    using BaseClass::heaplessModeEnabled;
    using BaseClass::hostPtrMap;
    using BaseClass::immediateCmdListHeapSharing;
    using BaseClass::implicitCounterBasedEventPromotionAllowed;
    using BaseClass::implicitDependencyOnPreviousCsrPending;
    using BaseClass::indirectAllocationsAllowed;
    using BaseClass::initialize;
    using BaseClass::inOrderAtomicSignalingEnabled;
    using BaseClass::inOrderExecInfo;
    using BaseClass::internalUsage;
    using BaseClass::interruptEvents;
    using BaseClass::isAppendSplitNeeded;
    using BaseClass::isEventFlushRequiredForSignal;
    using BaseClass::isInOrderCounterSignalPending;
    using BaseClass::isInOrderNonWalkerSignalingRequired;
    using BaseClass::isPreImageReadFlushRequired;
    using BaseClass::isQwordInOrderCounter;
    using BaseClass::isRelaxedOrderingDispatchAllowed;
    using BaseClass::isSkippingInOrderBarrierAllowed;
    using BaseClass::isSyncModeQueue;
    using BaseClass::isTbxMode;
    using BaseClass::isTimestampEventForMultiTile;
    using BaseClass::isUsingSystemAllocation;
    using BaseClass::isWalkerPostSyncSkipEnabled;
    using BaseClass::l3FlushAfterPostSyncEnabled;
    using BaseClass::latestFlushIsDualCopyOffload;
    using BaseClass::latestOperationIsUserKernel;
    using BaseClass::latestOperationProgrammaticWaitCounter;
    using BaseClass::latestOperationRequiredNonWalkerInOrderCmdsChaining;
    using BaseClass::latestOperationSignaledOutsideInOrderCounter;
    using BaseClass::maxFillPatternSizeForCopyEngine;
    using BaseClass::midThreadPreemptionKernelAppended;
    using BaseClass::minimalSizeForBcsSplit;
    using BaseClass::obtainKernelPreemptionMode;
    using BaseClass::partitionCount;
    using BaseClass::patternAllocations;
    using BaseClass::patternTags;
    using BaseClass::pendingSubmissionPauses;
    using BaseClass::pipelineSelectStateTracking;
    using BaseClass::programmaticDependentLaunchEnabled;
    using BaseClass::programPauseOnEnqueueCommands;
    using BaseClass::queryKernelTimestampsDataAllocations;
    using BaseClass::queryKernelTimestampsDataUsedSize;
    using BaseClass::queryKernelTimestampsHostData;
    using BaseClass::requiredStreamState;
    using BaseClass::requiresQueueUncachedMocs;
    using BaseClass::resolveAlignedAllocation;
    using BaseClass::resolveImagePitchesAndBufferSize;
    using BaseClass::scratchAddressPatchingEnabled;
    using BaseClass::setAdditionalBlitProperties;
    using BaseClass::setupBlitQueueSwitchPoints;
    using BaseClass::setupTimestampEventForMultiTile;
    using BaseClass::stateBaseAddressTracking;
    using BaseClass::stateComputeModeTracking;
    using BaseClass::statelessBuiltinsEnabled;
    using BaseClass::subCmdListsForRecordedBcsSplit;
    using BaseClass::syncDispatchQueueId;
    using BaseClass::synchronizedDispatchMode;
    using BaseClass::systemMemoryFenceInPostSyncRequired;
    using BaseClass::unifiedMemoryControls;
    using BaseClass::updateStreamProperties;
    using BaseClass::useAdditionalBlitProperties;
    using BaseClass::useOnlyGlobalTimestamps;

    WhiteBox() : ::L0::CommandListCoreFamily<gfxCoreFamily>(BaseClass::defaultNumIddsPerBlock) {}

    ze_result_t appendLaunchKernelWithParams(::L0::Kernel *kernel,
                                             const ze_group_count_t &threadGroupDimensions,
                                             ::L0::Event *event,
                                             CmdListKernelLaunchParams &launchParams) override {

        kernelUsed = kernel;
        usedKernelLaunchParams = launchParams;
        if (launchParams.isKernelSplitOperation && (launchParams.numKernelsExecutedInSplitLaunch == 0)) {
            firstKernelInSplitOperation = kernel;
        }
        appendKernelEventValue = event;
        return BaseClass::appendLaunchKernelWithParams(kernel, threadGroupDimensions,
                                                       event, launchParams);
    }

    void setAdditionalDispatchKernelArgsFromLaunchParams(NEO::EncodeDispatchKernelArgs &dispatchKernelArgs, const CmdListKernelLaunchParams &launchParams) const override {
        BaseClass::setAdditionalDispatchKernelArgsFromLaunchParams(dispatchKernelArgs, launchParams);

        memcpy_s(&extendedArgsSetFromLaunchParams, sizeof(NEO::EncodeKernelArgsExt), dispatchKernelArgs.extendedArgs, sizeof(NEO::EncodeKernelArgsExt));
    }

    ze_result_t appendLaunchMultipleKernelsIndirect(uint32_t numKernels,
                                                    const ze_kernel_handle_t *kernelHandles,
                                                    const uint32_t *pNumLaunchArguments,
                                                    const ze_group_count_t *pLaunchArgumentsBuffer,
                                                    ze_event_handle_t hEvent,
                                                    uint32_t numWaitEvents,
                                                    ze_event_handle_t *phWaitEvents, bool relaxedOrderingDispatch) override {
        appendEventMultipleKernelIndirectEventHandleValue = hEvent;
        return BaseClass::appendLaunchMultipleKernelsIndirect(numKernels, kernelHandles, pNumLaunchArguments, pLaunchArgumentsBuffer,
                                                              hEvent, numWaitEvents, phWaitEvents, relaxedOrderingDispatch);
    }

    ze_result_t appendLaunchKernelIndirect(ze_kernel_handle_t kernelHandle,
                                           const ze_group_count_t &pDispatchArgumentsBuffer,
                                           ze_event_handle_t hEvent, uint32_t numWaitEvents,
                                           ze_event_handle_t *phWaitEvents, bool relaxedOrderingDispatch) override {
        appendEventKernelIndirectEventHandleValue = hEvent;
        return BaseClass::appendLaunchKernelIndirect(kernelHandle, pDispatchArgumentsBuffer,
                                                     hEvent, numWaitEvents, phWaitEvents, relaxedOrderingDispatch);
    }

    size_t getOwnedPrivateAllocationsSize() {
        return this->ownedPrivateAllocations.size();
    }

    CmdListKernelLaunchParams usedKernelLaunchParams;
    mutable NEO::EncodeKernelArgsExt extendedArgsSetFromLaunchParams = {};
    ::L0::Event *appendKernelEventValue = nullptr;
    ::L0::Kernel *firstKernelInSplitOperation = nullptr;
    ze_event_handle_t appendEventMultipleKernelIndirectEventHandleValue = nullptr;
    ze_event_handle_t appendEventKernelIndirectEventHandleValue = nullptr;
    Kernel *kernelUsed;
};

template <GFXCORE_FAMILY gfxCoreFamily>
using CommandListCoreFamily = WhiteBox<::L0::CommandListCoreFamily<gfxCoreFamily>>;

template <GFXCORE_FAMILY gfxCoreFamily>
struct WhiteBox<L0::CommandListCoreFamilyImmediate<gfxCoreFamily>>
    : public L0::CommandListCoreFamilyImmediate<gfxCoreFamily> {
    using GfxFamily = typename NEO::GfxFamilyMapper<gfxCoreFamily>::GfxFamily;
    using BaseClass = L0::CommandListCoreFamilyImmediate<gfxCoreFamily>;
    using BaseClass::activeCopyOffloadQueueIndex;
    using BaseClass::allowCbWaitEventsNoopDispatch;
    using BaseClass::appendBlitFill;
    using BaseClass::appendCopyImageBlit;
    using BaseClass::appendLaunchKernelWithParams;
    using BaseClass::appendMemoryCopyBlit;
    using BaseClass::appendMemoryCopyBlitRegion;
    using BaseClass::areBlitQueueSwitchPointsPossible;
    using BaseClass::bcsSplitMode;
    using BaseClass::canSkipInOrderEventWait;
    using BaseClass::clearCommandsToPatch;
    using BaseClass::closedCmdList;
    using BaseClass::cmdListCurrentStartOffset;
    using BaseClass::cmdListHeapAddressModel;
    using BaseClass::cmdListType;
    using BaseClass::cmdQImmediate;
    using BaseClass::cmdQImmediateCopyOffload;
    using BaseClass::commandContainer;
    using BaseClass::commandsToPatch;
    using BaseClass::compactL3FlushEvent;
    using BaseClass::compactL3FlushEventPacket;
    using BaseClass::copyOffloadMode;
    using BaseClass::copyOffloadTagUpdateRequired;
    using BaseClass::copyOperationFenceSupported;
    using BaseClass::crossEngineCacheFlushRequired;
    using BaseClass::csrBeforeReassignment;
    using BaseClass::csrReassignmentAllowed;
    using BaseClass::csrReassignmentSuspended;
    using BaseClass::dcFlushSupport;
    using BaseClass::dependenciesPresent;
    using BaseClass::device;
    using BaseClass::dispatchEventRemainingPacketsPostSyncOperation;
    using BaseClass::dispatchHostFunction;
    using BaseClass::doubleSbaWa;
    using BaseClass::dummyBlitWa;
    using BaseClass::duplicatedInOrderCounterStorageEnabled;
    using BaseClass::engineGroupType;
    using BaseClass::estimateAdditionalSizeAppendRegularCommandLists;
    using BaseClass::estimateCommandSizeForImageCopyBlit;
    using BaseClass::estimateCommandSizeForImageToImageCopyBlit;
    using BaseClass::eventSignalPipeControl;
    using BaseClass::externalSemaphoreHostFunctionData;
    using BaseClass::finalStreamState;
    using BaseClass::frontEndStateTracking;
    using BaseClass::getCmdQImmediate;
    using BaseClass::getDcFlushRequired;
    using BaseClass::getHostPtrAlloc;
    using BaseClass::getInOrderIncrementValue;
    using BaseClass::handleInOrderImplicitDependencies;
    using BaseClass::hasPendingInOrderWork;
    using BaseClass::hasPendingStagingDependency;
    using BaseClass::heaplessModeEnabled;
    using BaseClass::hostSynchronize;
    using BaseClass::immediateCmdListHeapSharing;
    using BaseClass::immediateResourcesInitializationResult;
    using BaseClass::implicitCounterBasedEventPromotionAllowed;
    using BaseClass::implicitDependencyOnPreviousCsrPending;
    using BaseClass::inOrderAtomicSignalingEnabled;
    using BaseClass::inOrderExecInfo;
    using BaseClass::internalUsage;
    using BaseClass::interruptEvents;
    using BaseClass::isAppendSplitNeeded;
    using BaseClass::isCopyOffloadAllowed;
    using BaseClass::isEventFlushRequiredForSignal;
    using BaseClass::isInOrderCounterSignalPending;
    using BaseClass::isInOrderNonWalkerSignalingRequired;
    using BaseClass::isQwordInOrderCounter;
    using BaseClass::isSkippingInOrderBarrierAllowed;
    using BaseClass::isSyncModeQueue;
    using BaseClass::isTbxMode;
    using BaseClass::isWalkerPostSyncSkipEnabled;
    using BaseClass::lastBarrierTaskCounts;
    using BaseClass::lastHostSynchronizeTaskCounts;
    using BaseClass::latestCopyOffloadQueueIndex;
    using BaseClass::latestFlushIsDualCopyOffload;
    using BaseClass::latestFlushIsHostVisible;
    using BaseClass::latestOperationIsUserKernel;
    using BaseClass::latestOperationRequiredNonWalkerInOrderCmdsChaining;
    using BaseClass::latestOperationSignaledOutsideInOrderCounter;
    using BaseClass::maxFillPatternSizeForCopyEngine;
    using BaseClass::minimalSizeForBcsSplit;
    using BaseClass::openMetricQueryCount;
    using BaseClass::partitionCount;
    using BaseClass::pendingSubmissionPauses;
    using BaseClass::pipelineSelectStateTracking;
    using BaseClass::previousCsrsAwaitingCompletion;
    using BaseClass::programmaticDependentLaunchEnabled;
    using BaseClass::programPauseOnEnqueueCommands;
    using BaseClass::queryKernelTimestampsDataAllocations;
    using BaseClass::queueThrottle;
    using BaseClass::recordStagingDependency;
    using BaseClass::relaxedOrderingCounter;
    using BaseClass::releasePreviousCsrCompletionTarget;
    using BaseClass::requiredStreamState;
    using BaseClass::requiresQueueUncachedMocs;
    using BaseClass::reservedPerThreadScratchSize;
    using BaseClass::reserveScratchSpaceForKernel;
    using BaseClass::resolveImagePitchesAndBufferSize;
    using BaseClass::scratchReservationCsr;
    using BaseClass::stagingDependencyTaskCounts;
    using BaseClass::stateBaseAddressTracking;
    using BaseClass::stateComputeModeTracking;
    using BaseClass::statelessBuiltinsEnabled;
    using BaseClass::syncDispatchQueueId;
    using BaseClass::synchronizedDispatchMode;
    using BaseClass::synchronizeInOrderExecution;
    using BaseClass::taskCountBeforeReassignment;
    using BaseClass::transferDirectionRequiresBcsSplit;
    using BaseClass::tryReassignCsrAtSafeTransitionPoint;
    using BaseClass::useAdditionalBlitProperties;
    using typename BaseClass::SynchronizationTaskCounts;

    WhiteBox() : BaseClass(BaseClass::defaultNumIddsPerBlock) {}

    ADDMETHOD_CONST(synchronizeInOrderExecution, ze_result_t, true, ZE_RESULT_SUCCESS,
                    (uint64_t timeout, bool copyOffloadSync), (timeout, copyOffloadSync));
};

template <GFXCORE_FAMILY gfxCoreFamily>
struct MockCommandListImmediate : public CommandListCoreFamilyImmediate<gfxCoreFamily> {
    using BaseClass = CommandListCoreFamilyImmediate<gfxCoreFamily>;
    using BaseClass::checkAssert;
    using BaseClass::cmdListCurrentStartOffset;
    using BaseClass::cmdListHeapAddressModel;
    using BaseClass::cmdQImmediate;
    using BaseClass::commandContainer;
    using BaseClass::compactL3FlushEventPacket;
    using BaseClass::containsAnyKernel;

    using BaseClass::device;
    using BaseClass::dynamicHeapRequired;
    using BaseClass::finalStreamState;
    using BaseClass::immediateCmdListHeapSharing;
    using BaseClass::indirectAllocationsAllowed;
    using BaseClass::internalUsage;
    using BaseClass::isSyncModeQueue;
    using BaseClass::isTbxMode;
    using BaseClass::isWalkerWithProfilingEnqueued;
    using BaseClass::partitionCount;
    using BaseClass::requiredStreamState;
    using CommandList::kernelWithAssertAppended;
};

template <>
struct WhiteBox<::L0::CommandList> : public ::L0::CommandList {
    using BaseClass = ::L0::CommandList;
    using BaseClass::BaseClass;
    using BaseClass::bcsSplitMode;
    using BaseClass::closedCmdList;
    using BaseClass::cmdListCurrentStartOffset;
    using BaseClass::cmdListHeapAddressModel;
    using BaseClass::cmdListType;
    using BaseClass::cmdQImmediate;
    using BaseClass::cmdQImmediateCopyOffload;
    using BaseClass::commandContainer;
    using BaseClass::commandListPreemptionMode;
    using BaseClass::commandsToPatch;
    using BaseClass::compactL3FlushEventPacket;
    using BaseClass::copyOffloadMode;
    using BaseClass::copyThroughLockedPtrEnabled;
    using BaseClass::csrReassignmentAllowed;
    using BaseClass::currentBindingTablePoolBaseAddress;
    using BaseClass::currentDynamicStateBaseAddress;
    using BaseClass::currentIndirectObjectBaseAddress;
    using BaseClass::currentSurfaceStateBaseAddress;
    using BaseClass::dcFlushSupport;
    using BaseClass::device;
    using BaseClass::disableFlatCapture;
    using BaseClass::dispatchCmdListBatchBufferAsPrimary;
    using BaseClass::doubleSbaWa;
    using BaseClass::finalStreamState;
    using BaseClass::flatCapture;
    using BaseClass::flushTagUpdateBeforeNextSubmission;
    using BaseClass::frontEndStateTracking;
    using BaseClass::getAllocationFromHostPtrMap;
    using BaseClass::getDcFlushRequired;
    using BaseClass::graphCapture;
    using BaseClass::heaplessModeEnabled;
    using BaseClass::immediateCmdListHeapSharing;
    using BaseClass::immediateResourcesInitializationResult;
    using BaseClass::initialize;
    using BaseClass::inOrderExecInfo;
    using BaseClass::interruptEvents;
    using BaseClass::isSyncModeQueue;
    using BaseClass::isTbxMode;
    using BaseClass::l3FlushAfterPostSyncEnabled;
    using BaseClass::midThreadPreemptionKernelAppended;
    using BaseClass::minimalSizeForBcsSplit;
    using BaseClass::openMetricQueryCount;
    using BaseClass::partitionCount;
    using BaseClass::pipelineSelectStateTracking;
    using BaseClass::queueThrottle;
    using BaseClass::requiredStreamState;
    using BaseClass::requiresQueueUncachedMocs;
    using BaseClass::scratchAddressPatchingEnabled;
    using BaseClass::stateBaseAddressTracking;
    using BaseClass::stateComputeModeTracking;
    using BaseClass::statelessBuiltinsEnabled;
    using BaseClass::subCmdListsForRecordedBcsSplit;
    using BaseClass::systemMemoryFenceInPostSyncRequired;
    using CommandList::dispatchHostFunction;
    using CommandList::flags;
    using CommandList::internalUsage;
    using CommandList::kernelWithAssertAppended;

    WhiteBox();
    ~WhiteBox() override;

    static WhiteBox<L0::CommandList> *whiteboxCast(L0::CommandList *cmdlist) {
        return static_cast<WhiteBox<L0::CommandList> *>(cmdlist);
    }
};

using CommandList = WhiteBox<::L0::CommandList>;

template <>
struct Mock<CommandList> : public CommandList {
    using BaseClass = CommandList;
    using BaseClass::device;
    using BaseClass::isWalkerWithProfilingEnqueued;
    using BaseClass::registerWalkerWithProfilingEnqueued;
    using BaseClass::shouldRegisterEnqueuedWalkerWithProfiling;

    Mock(Device *device = nullptr);
    ~Mock() override;

    ADDMETHOD_NOBASE(close, ze_result_t, ZE_RESULT_SUCCESS, ());
    ADDMETHOD_NOBASE(destroy, ze_result_t, ZE_RESULT_SUCCESS, ());

    ADDMETHOD_CONST_NOBASE(kernelMemoryPrefetchEnabled, bool, false, (void));
    ADDMETHOD_NOBASE(isImplicitInOrderDependencyReplaceable, bool, false, (const CmdListKernelLaunchParams &launchParams));
    ADDMETHOD_NOBASE(isProgrammaticWaitCounterReady, bool, false, (const CmdListKernelLaunchParams &launchParams));

    ADDMETHOD_NOBASE(appendCustomOperation, ze_result_t, ZE_RESULT_SUCCESS,
                     (const void *pNext,
                      ze_event_handle_t hSignalEvent,
                      uint32_t numWaitEvents,
                      ze_event_handle_t *phWaitEvents));

    ADDMETHOD_NOBASE(appendLaunchKernel, ze_result_t, ZE_RESULT_SUCCESS,
                     (ze_kernel_handle_t kernelHandle,
                      const ze_group_count_t &threadGroupDimensions,
                      ze_event_handle_t hEvent, uint32_t numWaitEvents,
                      ze_event_handle_t *phWaitEvents,
                      CmdListKernelLaunchParams &launchParams));

    ADDMETHOD_NOBASE(appendLaunchKernelIndirect, ze_result_t, ZE_RESULT_SUCCESS,
                     (ze_kernel_handle_t kernelHandle,
                      const ze_group_count_t &DispatchArgumentsBuffer,
                      ze_event_handle_t hEvent,
                      uint32_t numWaitEvents,
                      ze_event_handle_t *phWaitEvents, bool relaxedOrderingDispatch));

    ADDMETHOD_NOBASE(appendLaunchKernelNonUniform, ze_result_t, ZE_RESULT_SUCCESS,
                     (ze_kernel_handle_t kernelHandle,
                      const CmdListNonUniformLaunchArgs &launchArgs,
                      ze_event_handle_t hEvent,
                      uint32_t numWaitEvents,
                      ze_event_handle_t *phWaitEvents, bool relaxedOrderingDispatch));

    ADDMETHOD_NOBASE(appendLaunchMultipleKernelsIndirect, ze_result_t, ZE_RESULT_SUCCESS,
                     (uint32_t numKernels,
                      const ze_kernel_handle_t *kernelHandles,
                      const uint32_t *pNumLaunchArguments,
                      const ze_group_count_t *pLaunchArgumentsBuffer,
                      ze_event_handle_t hEvent,
                      uint32_t numWaitEvents,
                      ze_event_handle_t *phWaitEvents, bool relaxedOrderingDispatch));

    ADDMETHOD_NOBASE(appendLaunchKernelWithArguments, ze_result_t, ZE_RESULT_SUCCESS,
                     (ze_kernel_handle_t hKernel,
                      const ze_group_count_t groupCounts,
                      const ze_group_size_t groupSizes,
                      void **pArguments,
                      const void *pNext,
                      ze_event_handle_t hSignalEvent,
                      uint32_t numWaitEvents,
                      ze_event_handle_t *phWaitEvents));
    ADDMETHOD_NOBASE(appendLaunchKernelWithParameters, ze_result_t, ZE_RESULT_SUCCESS,
                     (ze_kernel_handle_t hKernel,
                      const ze_group_count_t *pGroupCounts,
                      const void *pNext, ze_event_handle_t hSignalEvent,
                      uint32_t numWaitEvents,
                      ze_event_handle_t *phWaitEvents));

    ADDMETHOD_NOBASE(appendSoftwareTag, ze_result_t, ZE_RESULT_SUCCESS,
                     (const char *data));

    ADDMETHOD_NOBASE(appendEventReset, ze_result_t, ZE_RESULT_SUCCESS,
                     (ze_event_handle_t hEvent));

    ADDMETHOD_NOBASE(appendBarrier, ze_result_t, ZE_RESULT_SUCCESS,
                     (ze_event_handle_t hSignalEvent,
                      uint32_t numWaitEvents,
                      ze_event_handle_t *phWaitEvents,
                      CmdListWaitEventParameters &waitEventsParameters, CmdListSignalEventParameters &signalEventParameters));

    ADDMETHOD_NOBASE(appendMemoryRangesBarrier, ze_result_t, ZE_RESULT_SUCCESS,
                     (uint32_t numRanges,
                      const size_t *pRangeSizes,
                      const void **pRanges,
                      ze_event_handle_t hSignalEvent,
                      uint32_t numWaitEvents,
                      ze_event_handle_t *phWaitEvents,
                      CmdListWaitEventParameters &waitEventsParameters));

    ADDMETHOD_NOBASE(appendImageCopyFromMemory, ze_result_t, ZE_RESULT_SUCCESS,
                     (ze_image_handle_t hDstImage,
                      const void *srcptr,
                      const ze_image_region_t *pDstRegion,
                      ze_event_handle_t hEvent,
                      uint32_t numWaitEvents,
                      ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams));

    ADDMETHOD_NOBASE(appendImageCopyToMemory, ze_result_t, ZE_RESULT_SUCCESS,
                     (void *dstptr,
                      ze_image_handle_t hSrcImage,
                      const ze_image_region_t *pSrcRegion,
                      ze_event_handle_t hEvent,
                      uint32_t numWaitEvents,
                      ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams));

    ADDMETHOD_NOBASE(appendImageCopyFromMemoryExt, ze_result_t, ZE_RESULT_SUCCESS,
                     (ze_image_handle_t hDstImage,
                      const void *srcptr,
                      const ze_image_region_t *pDstRegion,
                      uint32_t srcRowPitch, uint32_t srcSlicePitch,
                      ze_event_handle_t hEvent,
                      uint32_t numWaitEvents,
                      ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams));

    ADDMETHOD_NOBASE(appendImageCopyToMemoryExt, ze_result_t, ZE_RESULT_SUCCESS,
                     (void *dstptr,
                      ze_image_handle_t hSrcImage,
                      const ze_image_region_t *pSrcRegion,
                      uint32_t destRowPitch, uint32_t destSlicePitch,
                      ze_event_handle_t hEvent,
                      uint32_t numWaitEvents,
                      ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams));

    ADDMETHOD_NOBASE(appendImageCopyRegion, ze_result_t, ZE_RESULT_SUCCESS,
                     (ze_image_handle_t hDstImage,
                      ze_image_handle_t hSrcImage,
                      const ze_image_region_t *pDstRegion,
                      const ze_image_region_t *pSrcRegion,
                      ze_event_handle_t hSignalEvent,
                      uint32_t numWaitEvents,
                      ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams));

    ADDMETHOD_NOBASE(appendImageCopy, ze_result_t, ZE_RESULT_SUCCESS,
                     (ze_image_handle_t hDstImage,
                      ze_image_handle_t hSrcImage,
                      ze_event_handle_t hEvent,
                      uint32_t numWaitEvents,
                      ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams));

    ADDMETHOD_NOBASE(appendMemAdvise, ze_result_t, ZE_RESULT_SUCCESS,
                     (ze_device_handle_t hDevice,
                      const void *ptr,
                      size_t size,
                      ze_memory_advice_t advice));

    ADDMETHOD_NOBASE(executeMemAdvise, ze_result_t, ZE_RESULT_SUCCESS,
                     (ze_device_handle_t hDevice,
                      const void *ptr,
                      size_t size,
                      ze_memory_advice_t advice));

    ADDMETHOD_NOBASE(appendMemoryCopy, ze_result_t, ZE_RESULT_SUCCESS,
                     (void *dstptr,
                      const void *srcptr,
                      size_t size,
                      ze_event_handle_t hEvent,
                      uint32_t numWaitEvents,
                      ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams));

    ADDMETHOD_NOBASE(appendMemoryCopyWithParameters, ze_result_t, ZE_RESULT_SUCCESS,
                     (void *dstptr,
                      const void *srcptr,
                      size_t size,
                      const void *pNext,
                      ze_event_handle_t hEvent,
                      uint32_t numWaitEvents,
                      ze_event_handle_t *phWaitEvents,
                      CmdListMemoryCopyParams &memoryCopyParams));

    ADDMETHOD_NOBASE(appendPageFaultCopy, ze_result_t, ZE_RESULT_SUCCESS,
                     (NEO::GraphicsAllocation * dstptr,
                      NEO::GraphicsAllocation *srcptr,
                      size_t size,
                      bool flushHost,
                      size_t offset));

    ADDMETHOD_NOBASE(appendMemoryCopyRegion, ze_result_t, ZE_RESULT_SUCCESS,
                     (void *dstptr,
                      const ze_copy_region_t *dstRegion,
                      uint32_t dstPitch,
                      uint32_t dstSlicePitch,
                      const void *srcptr,
                      const ze_copy_region_t *srcRegion,
                      uint32_t srcPitch,
                      uint32_t srcSlicePitch,
                      ze_event_handle_t hSignalEvent,
                      uint32_t numWaitEvents,
                      ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams));

    ADDMETHOD_NOBASE(appendMemoryPrefetch, ze_result_t, ZE_RESULT_SUCCESS,
                     (const void *ptr,
                      size_t count));

    ADDMETHOD_NOBASE(appendMemoryFill, ze_result_t, ZE_RESULT_SUCCESS,
                     (void *ptr,
                      const void *pattern,
                      size_t pattern_size,
                      size_t size,
                      ze_event_handle_t hEvent,
                      uint32_t numWaitEvents,
                      ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams));

    ADDMETHOD_NOBASE(appendMemoryFillWithParameters, ze_result_t, ZE_RESULT_SUCCESS,
                     (void *ptr,
                      const void *pattern,
                      size_t pattern_size,
                      size_t size,
                      const void *pNext,
                      ze_event_handle_t hEvent,
                      uint32_t numWaitEvents,
                      ze_event_handle_t *phWaitEvents,
                      CmdListMemoryCopyParams &memoryCopyParams));

    ADDMETHOD_NOBASE(appendSignalEvent, ze_result_t, ZE_RESULT_SUCCESS,
                     (ze_event_handle_t hEvent, CmdListSignalEventParameters &signalEventParameters));

    ADDMETHOD_NOBASE(appendWaitOnEvents, ze_result_t, ZE_RESULT_SUCCESS,
                     (uint32_t numEvents,
                      ze_event_handle_t *phEvent, CmdListWaitEventParameters &waitEventsParameters));

    ADDMETHOD_NOBASE(appendWriteGlobalTimestamp, ze_result_t, ZE_RESULT_SUCCESS,
                     (uint64_t *dstptr,
                      ze_event_handle_t hSignalEvent,
                      uint32_t numWaitEvents,
                      ze_event_handle_t *phWaitEvents,
                      CmdListWaitEventParameters &waitEventParams));

    ADDMETHOD_NOBASE(appendQueryKernelTimestamps, ze_result_t, ZE_RESULT_SUCCESS,
                     (uint32_t numEvents,
                      ze_event_handle_t *phEvents,
                      void *dstptr,
                      const size_t *pOffsets,
                      ze_event_handle_t hSignalEvent,
                      uint32_t numWaitEvents,
                      ze_event_handle_t *phWaitEvents,
                      CmdListWaitEventParameters &waitEventsParameters));

    ADDMETHOD_NOBASE(appendMemoryCopyFromContext, ze_result_t, ZE_RESULT_SUCCESS,
                     (void *dstptr,
                      ze_context_handle_t hContextSrc,
                      const void *srcptr,
                      size_t size,
                      ze_event_handle_t hSignalEvent,
                      uint32_t numWaitEvents,
                      ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams));

    ADDMETHOD_NOBASE(reserveSpace, ze_result_t, ZE_RESULT_SUCCESS,
                     (size_t size,
                      void **ptr));

    ADDMETHOD_NOBASE(reset, ze_result_t, ZE_RESULT_SUCCESS, ());

    ADDMETHOD_NOBASE(appendMetricMemoryBarrier, ze_result_t, ZE_RESULT_SUCCESS, ());

    ADDMETHOD_NOBASE(appendMetricStreamerMarker, ze_result_t, ZE_RESULT_SUCCESS,
                     (zet_metric_streamer_handle_t hMetricStreamer,
                      uint32_t value));

    ADDMETHOD_NOBASE(appendMetricQueryBegin, ze_result_t, ZE_RESULT_SUCCESS,
                     (zet_metric_query_handle_t hMetricQuery));

    ADDMETHOD_NOBASE(appendMetricQueryEnd, ze_result_t, ZE_RESULT_SUCCESS,
                     (zet_metric_query_handle_t hMetricQuery,
                      ze_event_handle_t hSignalEvent,
                      uint32_t numWaitEvents,
                      ze_event_handle_t *phWaitEvents));

    ADDMETHOD_NOBASE(appendMIBBStart, ze_result_t, ZE_RESULT_SUCCESS,
                     (uint64_t address,
                      size_t predication,
                      bool secondLevel));

    ADDMETHOD_NOBASE(appendMIBBEnd, ze_result_t, ZE_RESULT_SUCCESS, ());

    ADDMETHOD_NOBASE(appendMINoop, ze_result_t, ZE_RESULT_SUCCESS, ());

    ADDMETHOD_NOBASE(appendPipeControl, ze_result_t, ZE_RESULT_SUCCESS,
                     (void *dstPtr,
                      uint64_t value));
    ADDMETHOD_NOBASE(appendWaitOnMemory, ze_result_t, ZE_RESULT_SUCCESS,
                     (void *desc, void *ptr, uint64_t data, ze_event_handle_t signalEventHandle, bool useQwordData));

    ADDMETHOD_NOBASE(appendWaitExternalSemaphores, ze_result_t, ZE_RESULT_SUCCESS,
                     (uint32_t numExternalSemaphores, const ze_external_semaphore_ext_handle_t *hSemaphores,
                      const ze_external_semaphore_wait_params_ext_t *params, ze_event_handle_t hSignalEvent,
                      uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents));
    ADDMETHOD_NOBASE(appendSignalExternalSemaphores, ze_result_t, ZE_RESULT_SUCCESS,
                     (uint32_t numExternalSemaphores, const ze_external_semaphore_ext_handle_t *hSemaphores,
                      const ze_external_semaphore_signal_params_ext_t *params, ze_event_handle_t hSignalEvent,
                      uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents));

    ADDMETHOD_NOBASE(appendWriteToMemory, ze_result_t, ZE_RESULT_SUCCESS,
                     (void *desc, void *ptr,
                      uint64_t data));

    ADDMETHOD_NOBASE(initialize, ze_result_t, ZE_RESULT_SUCCESS,
                     (L0::Device * device,
                      NEO::EngineGroupType engineGroupType,
                      ze_command_list_flags_t flags));

    ADDMETHOD_NOBASE_VOIDRETURN(appendMultiPartitionPrologue, (uint32_t partitionDataSize));
    ADDMETHOD_NOBASE_VOIDRETURN(appendMultiPartitionEpilogue, (void));
    ADDMETHOD_NOBASE(hostSynchronize, ze_result_t, ZE_RESULT_SUCCESS,
                     (uint64_t timeout));
    ADDMETHOD_NOBASE(appendCommandLists, ze_result_t, ZE_RESULT_SUCCESS,
                     (uint32_t numCommandLists, ze_command_list_handle_t *phCommandLists,
                      ze_event_handle_t hSignalEvent, uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents,
                      CommandListExecutionInternalOptions &internalOptions));

    ADDMETHOD_NOBASE(getDeviceHandle, ze_result_t, ZE_RESULT_SUCCESS, (ze_device_handle_t * phDevice));
    ADDMETHOD_NOBASE(getContextHandle, ze_result_t, ZE_RESULT_SUCCESS, (ze_context_handle_t * phContext));
    ADDMETHOD_CONST_NOBASE(getOrdinal, uint32_t, ZE_RESULT_SUCCESS, (void));
    ADDMETHOD_NOBASE(appendHostFunction, ze_result_t, ZE_RESULT_SUCCESS,
                     (ze_host_function_callback_t pHostFunction,
                      void *pUserData,
                      const void *pNext,
                      ze_event_handle_t hSignalEvent, uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents, CmdListHostFunctionParameters &parameters));
    ADDMETHOD_NOBASE_VOIDRETURN(dispatchHostFunction, (ze_host_function_callback_t pHostFunction, void *pUserData, bool memorySynchronizationRequired));
    ADDMETHOD_NOBASE_VOIDRETURN(addHostFunctionToPatchCommands, (const NEO::HostFunction &hostFunction, bool memorySynchronizationRequired));
    uint8_t *batchBuffer = nullptr;
    NEO::GraphicsAllocation *mockAllocation = nullptr;
};

using MockCommandList = Mock<CommandList>;

template <GFXCORE_FAMILY gfxCoreFamily>
class MockCommandListCoreFamily : public CommandListCoreFamily<gfxCoreFamily> {
  public:
    using BaseClass = CommandListCoreFamily<gfxCoreFamily>;
    using BaseClass::allocateOrReuseKernelPrivateMemoryIfNeeded;
    using BaseClass::commandContainer;
    using BaseClass::dcFlushSupport;
    using BaseClass::device;
    using BaseClass::dummyBlitWa;
    using BaseClass::enableInOrderExecution;
    using BaseClass::encodeMiFlush;
    using BaseClass::getDeviceCounterAllocForResidency;
    using BaseClass::isKernelUncachedMocsRequired;
    using BaseClass::isRemoteAlloc;
    using BaseClass::ownedPrivateAllocations;
    using BaseClass::setAdditionalBlitProperties;
    using BaseClass::taskCountUpdateFenceRequired;

    ze_result_t executeMemAdvise(ze_device_handle_t hDevice,
                                 const void *ptr, size_t size,
                                 ze_memory_advice_t advice) override {
        executeMemAdviseCallCount++;
        return ZE_RESULT_SUCCESS;
    }

    ADDMETHOD(appendMemoryCopyKernelWithGA, ze_result_t, false, ZE_RESULT_SUCCESS,
              (uintptr_t dstPtr, NEO::GraphicsAllocation *dstPtrAlloc,
               uint64_t dstOffset, uintptr_t srcPtr,
               NEO::GraphicsAllocation *srcPtrAlloc,
               uint64_t srcOffset, uint64_t size,
               uint64_t elementSize, BufferBuiltIn builtin,
               const NEO::BuiltIn::AddressingMode &builtInMode,
               L0::Event *signalEvent,
               CmdListKernelLaunchParams &launchParams),
              (dstPtr, dstPtrAlloc, dstOffset, srcPtr, srcPtrAlloc, srcOffset, size, elementSize, builtin, builtInMode, signalEvent, launchParams));

    ADDMETHOD_NOBASE(appendMemoryCopyBlit, ze_result_t, ZE_RESULT_SUCCESS,
                     (uintptr_t dstPtr,
                      NEO::GraphicsAllocation *dstPtrAlloc,
                      uint64_t dstOffset, uintptr_t srcPtr,
                      NEO::GraphicsAllocation *srcPtrAlloc,
                      uint64_t srcOffset,
                      uint64_t size, Event *signalEvent, CmdListMemoryCopyParams &memoryCopyParams));

    ADDMETHOD(allocateOrReuseKernelPrivateMemory,
              ze_result_t,
              false,
              ZE_RESULT_SUCCESS,
              (L0::Kernel * kernel,
               uint32_t sizePerHwThread,
               NEO::PrivateAllocsToReuseContainer &privateAllocsToReuse),
              (kernel, sizePerHwThread, privateAllocsToReuse));

    ADDMETHOD(allocateOrReuseKernelPrivateMemoryIfNeeded,
              ze_result_t,
              false,
              ZE_RESULT_SUCCESS,
              (L0::Kernel * kernel,
               uint32_t sizePerHwThread),
              (kernel, sizePerHwThread));

    ADDMETHOD(appendWaitOnEvents, ze_result_t, true, ZE_RESULT_SUCCESS,
              (uint32_t numEvents, ze_event_handle_t *phEvent, CmdListWaitEventParameters &waitEventsParameters),
              (numEvents, phEvent, waitEventsParameters));

    ADDMETHOD(appendSignalEvent, ze_result_t, true, ZE_RESULT_SUCCESS,
              (ze_event_handle_t hEvent, CmdListSignalEventParameters &signalEventParameters),
              (hEvent, signalEventParameters));

    AlignedAllocationData resolveAlignedAllocation(L0::Device *device, const void *buffer, uint64_t bufferSize, const L0::MemAllocInfo *bufferAllocInfo, const L0::ResolveAlignedAllocationFlags &flags) override {
        return L0::CommandListCoreFamily<gfxCoreFamily>::resolveAlignedAllocation(device, buffer, bufferSize, bufferAllocInfo, flags);
    }

    ze_result_t appendMemoryCopyKernel2d(AlignedAllocationData *dstAlignedAllocation, AlignedAllocationData *srcAlignedAllocation,
                                         BufferBuiltIn builtin, const NEO::BuiltIn::AddressingMode &builtInMode,
                                         const ze_copy_region_t *dstRegion,
                                         uint32_t dstPitch, size_t dstOffset,
                                         const ze_copy_region_t *srcRegion, uint32_t srcPitch,
                                         size_t srcOffset, L0::Event *signalEvent,
                                         uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents,
                                         CmdListWaitEventParameters &waitEventParamters) override {
        srcAlignedPtr = srcAlignedAllocation->alignedAllocationPtr;
        dstAlignedPtr = dstAlignedAllocation->alignedAllocationPtr;
        return L0::CommandListCoreFamily<gfxCoreFamily>::appendMemoryCopyKernel2d(dstAlignedAllocation, srcAlignedAllocation, builtin, builtInMode, dstRegion, dstPitch, dstOffset, srcRegion, srcPitch, srcOffset, signalEvent, numWaitEvents, phWaitEvents, waitEventParamters);
    }

    ze_result_t appendMemoryCopyKernel3d(AlignedAllocationData *dstAlignedAllocation, AlignedAllocationData *srcAlignedAllocation,
                                         BufferBuiltIn builtin, const NEO::BuiltIn::AddressingMode &builtInMode,
                                         const ze_copy_region_t *dstRegion,
                                         uint32_t dstPitch, uint32_t dstSlicePitch, size_t dstOffset,
                                         const ze_copy_region_t *srcRegion, uint32_t srcPitch,
                                         uint32_t srcSlicePitch, size_t srcOffset,
                                         L0::Event *signalEvent, uint32_t numWaitEvents,
                                         ze_event_handle_t *phWaitEvents, CmdListWaitEventParameters &waitEventParamters) override {
        srcAlignedPtr = srcAlignedAllocation->alignedAllocationPtr;
        dstAlignedPtr = dstAlignedAllocation->alignedAllocationPtr;
        return L0::CommandListCoreFamily<gfxCoreFamily>::appendMemoryCopyKernel3d(dstAlignedAllocation, srcAlignedAllocation, builtin, builtInMode, dstRegion, dstPitch, dstSlicePitch, dstOffset, srcRegion, srcPitch, srcSlicePitch, srcOffset, signalEvent, numWaitEvents, phWaitEvents, waitEventParamters);
    }

    ze_result_t appendMemoryCopyBlitRegion(AlignedAllocationData *srcAllocationData,
                                           AlignedAllocationData *dstAllocationData,
                                           ze_copy_region_t srcRegion,
                                           ze_copy_region_t dstRegion, const Vec3<size_t> &copySize,
                                           size_t srcRowPitch, size_t srcSlicePitch,
                                           size_t dstRowPitch, size_t dstSlicePitch,
                                           const Vec3<size_t> &srcSize, const Vec3<size_t> &dstSize,
                                           L0::Event *signalEvent,
                                           uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams) override {
        srcBlitCopyRegionOffset = srcAllocationData->offset;
        dstBlitCopyRegionOffset = dstAllocationData->offset;
        return L0::CommandListCoreFamily<gfxCoreFamily>::appendMemoryCopyBlitRegion(srcAllocationData, dstAllocationData, srcRegion, dstRegion, copySize, srcRowPitch, srcSlicePitch, dstRowPitch, dstSlicePitch,
                                                                                    srcSize, dstSize, signalEvent, numWaitEvents, phWaitEvents, memoryCopyParams);
    }
    uintptr_t srcAlignedPtr;
    uintptr_t dstAlignedPtr;
    size_t srcBlitCopyRegionOffset = 0;
    size_t dstBlitCopyRegionOffset = 0;
    uint32_t executeMemAdviseCallCount = 0;
};

template <GFXCORE_FAMILY gfxCoreFamily>
class MockCommandListImmediateHw : public WhiteBox<::L0::CommandListCoreFamilyImmediate<gfxCoreFamily>> {
  public:
    using BaseClass = WhiteBox<::L0::CommandListCoreFamilyImmediate<gfxCoreFamily>>;
    MockCommandListImmediateHw() : BaseClass() {
        this->cmdListType = CommandList::CommandListType::typeImmediate;
    }
    using BaseClass::appendSignalEventPostWalker;
    using BaseClass::applyMemoryRangesBarrier;
    using BaseClass::cmdListType;
    using BaseClass::cmdQImmediate;
    using BaseClass::copyThroughLockedPtrEnabled;
    using BaseClass::dcFlushSupport;
    using BaseClass::dependenciesPresent;
    using BaseClass::dummyBlitWa;
    using BaseClass::hasPendingInOrderWork;
    using BaseClass::internalUsage;
    using BaseClass::isSmallBarConfigPresent;
    using BaseClass::isSyncModeQueue;
    using BaseClass::isTbxMode;
    using BaseClass::isValidForStagingImageTransfer;
    using BaseClass::obtainAllocData;
    using BaseClass::setupFillKernelArguments;

    ze_result_t executeCommandListImmediateWithFlushTask(bool performMigration, bool hasStallingCmds, bool hasRelaxedOrderingDependencies, NEO::AppendOperations appendOperation,
                                                         bool copyOffloadSubmission, bool requireTaskCountUpdate,
                                                         MutexLock *outerLock,
                                                         std::unique_lock<std::mutex> *outerLockForIndirect) override {
        ++executeCommandListImmediateWithFlushTaskCalledCount;
        if (callBaseExecute) {
            return BaseClass::executeCommandListImmediateWithFlushTask(performMigration, hasStallingCmds, hasRelaxedOrderingDependencies, appendOperation, copyOffloadSubmission, requireTaskCountUpdate,
                                                                       outerLock, outerLockForIndirect);
        }
        return executeCommandListImmediateWithFlushTaskReturnValue;
    }

    using BaseClass::checkAvailableSpace;
    ze_result_t checkAvailableSpace(uint32_t numEvents, bool hasRelaxedOrderingDependencies, size_t commandSize, bool requestCommandBufferInLocalMem, bool copyOperation) override {
        ++checkAvailableSpaceCalledCount;
        if (hasRelaxedOrderingDependencies) {
            ++checkAvailableSpaceWithRelaxedOrderingCalledCount;
        }
        if (checkAvailableSpaceFailFromCall != 0u && checkAvailableSpaceCalledCount >= checkAvailableSpaceFailFromCall) {
            return checkAvailableSpaceFailResult;
        }
        return BaseClass::checkAvailableSpace(numEvents, hasRelaxedOrderingDependencies, commandSize, requestCommandBufferInLocalMem, copyOperation);
    }

    ze_result_t appendWriteToMemory(void *desc, void *ptr,
                                    uint64_t data) override {
        ++appendWriteToMemoryCalledCount;
        if (callAppendWriteToMemoryBase) {
            return BaseClass::appendWriteToMemory(desc, ptr, data);
        }
        return appendWriteToMemoryCalledCountReturnValue;
    }

    ze_result_t appendMemoryCopyKernelWithGA(uintptr_t dstPtr,
                                             NEO::GraphicsAllocation *dstPtrAlloc,
                                             uint64_t dstOffset,
                                             uintptr_t srcPtr,
                                             NEO::GraphicsAllocation *srcPtrAlloc,
                                             uint64_t srcOffset,
                                             uint64_t size,
                                             uint64_t elementSize,
                                             BufferBuiltIn builtin,
                                             const NEO::BuiltIn::AddressingMode &builtInMode,
                                             L0::Event *signalEvent,
                                             CmdListKernelLaunchParams &launchParams) override {
        ++appendMemoryCopyKernelWithGACalledCount;
        if (callAppendMemoryCopyKernelWithGABase) {
            return BaseClass::appendMemoryCopyKernelWithGA(dstPtr, dstPtrAlloc, dstOffset, srcPtr, srcPtrAlloc, srcOffset,
                                                           size, elementSize, builtin, builtInMode, signalEvent, launchParams);
        }
        return appendMemoryCopyKernelWithGACalledCountReturnValue;
    }

    void checkAssert() override {
        checkAssertCalled++;
    }

    ADDMETHOD(allocateOrReuseKernelPrivateMemory,
              ze_result_t,
              false,
              ZE_RESULT_SUCCESS,
              (L0::Kernel * kernel,
               uint32_t sizePerHwThread,
               NEO::PrivateAllocsToReuseContainer &privateAllocsToReuse),
              (kernel, sizePerHwThread, privateAllocsToReuse));

    ADDMETHOD(allocateOrReuseKernelPrivateMemoryIfNeeded,
              ze_result_t,
              false,
              ZE_RESULT_SUCCESS,
              (L0::Kernel * kernel,
               uint32_t sizePerHwThread),
              (kernel, sizePerHwThread));

    ze_result_t appendStagingImageTransfer(ze_image_handle_t hImage, const void *ptr, const ze_image_region_t *pRegion,
                                           size_t rowPitch, size_t slicePitch, bool isRead,
                                           ze_event_handle_t hSignalEvent, CmdListMemoryCopyParams &memoryCopyParams) override {
        ++appendStagingImageTransferCalledCount;
        return BaseClass::appendStagingImageTransfer(hImage, ptr, pRegion, rowPitch, slicePitch, isRead, hSignalEvent, memoryCopyParams);
    }

    ze_result_t appendStagingMemoryCopy(const CpuMemCopyInfo &cpuMemCopyInfo, ze_event_handle_t hSignalEvent, CmdListMemoryCopyParams &memoryCopyParams) override {
        ++appendStagingMemoryCopyCalledCount;
        return BaseClass::appendStagingMemoryCopy(cpuMemCopyInfo, hSignalEvent, memoryCopyParams);
    }

    uint32_t checkAssertCalled = 0;
    bool callBaseExecute = false;

    ze_result_t executeCommandListImmediateWithFlushTaskReturnValue = ZE_RESULT_SUCCESS;
    uint32_t executeCommandListImmediateWithFlushTaskCalledCount = 0;
    uint32_t checkAvailableSpaceCalledCount = 0;
    uint32_t checkAvailableSpaceWithRelaxedOrderingCalledCount = 0;
    uint32_t checkAvailableSpaceFailFromCall = 0;
    ze_result_t checkAvailableSpaceFailResult = ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY;

    bool callAppendWriteToMemoryBase = true;
    ze_result_t appendWriteToMemoryCalledCountReturnValue = ZE_RESULT_SUCCESS;
    uint32_t appendWriteToMemoryCalledCount = 0;

    bool callAppendMemoryCopyKernelWithGABase = true;
    ze_result_t appendMemoryCopyKernelWithGACalledCountReturnValue = ZE_RESULT_SUCCESS;
    uint32_t appendMemoryCopyKernelWithGACalledCount = 0;

    uint32_t appendStagingImageTransferCalledCount = 0;
    uint32_t appendStagingMemoryCopyCalledCount = 0;
};

struct CmdListHelper {
    NEO::GraphicsAllocation *isaAllocation = nullptr;
    NEO::ResidencyContainer argumentsResidencyContainer;
    ze_group_count_t threadGroupDimensions;
    const uint32_t *groupSize = nullptr;
    uint32_t useOnlyGlobalTimestamp = std::numeric_limits<uint32_t>::max();
    bool isBuiltInKernel = false;
    bool isDstInSystem = false;
};

template <GFXCORE_FAMILY gfxCoreFamily>
class MockCommandListForAppendLaunchKernel : public WhiteBox<::L0::CommandListCoreFamily<gfxCoreFamily>> {

  public:
    CmdListHelper cmdListHelper;
    ze_result_t appendLaunchKernelWithParams(::L0::Kernel *kernel,
                                             const ze_group_count_t &threadGroupDimensions,
                                             ::L0::Event *event,
                                             CmdListKernelLaunchParams &launchParams) override {

        cmdListHelper.isaAllocation = kernel->getIsaAllocation();
        cmdListHelper.argumentsResidencyContainer = kernel->getArgumentsResidencyContainer();
        cmdListHelper.groupSize = kernel->getGroupSize();
        cmdListHelper.threadGroupDimensions = threadGroupDimensions;

        auto kernelName = kernel->getImmutableData()->getDescriptor().kernelMetadata.kernelName;
        NEO::ArgDescriptor arg;
        if (kernelName == "QueryKernelTimestamps") {
            arg = kernel->getImmutableData()->getDescriptor().payloadMappings.explicitArgs[2u];
        } else if (kernelName == "QueryKernelTimestampsWithOffsets") {
            arg = kernel->getImmutableData()->getDescriptor().payloadMappings.explicitArgs[3u];
        } else {
            return ZE_RESULT_SUCCESS;
        }
        auto crossThreadData = kernel->getCrossThreadData();
        auto element = arg.as<NEO::ArgDescValue>().elements[0];
        auto pDst = ptrOffset(crossThreadData, element.offset);
        cmdListHelper.useOnlyGlobalTimestamp = *(uint32_t *)(pDst);
        cmdListHelper.isBuiltInKernel = launchParams.isBuiltInKernel;
        cmdListHelper.isDstInSystem = launchParams.isDestinationAllocationInSystemMemory;

        return ZE_RESULT_SUCCESS;
    }
};

template <GFXCORE_FAMILY gfxCoreFamily>
class MockCommandListForExecuteMemAdvise : public WhiteBox<::L0::CommandListCoreFamilyImmediate<gfxCoreFamily>> {
  public:
    using BaseClass = WhiteBox<::L0::CommandListCoreFamilyImmediate<gfxCoreFamily>>;

    using BaseClass::cmdQImmediate;
    using BaseClass::indirectAllocationsAllowed;

    using BaseClass::executeCommandListImmediateWithFlushTaskImpl;

    ze_result_t executeMemAdvise(ze_device_handle_t hDevice,
                                 const void *ptr, size_t size,
                                 ze_memory_advice_t advice) override {
        executeMemAdviseCallCount++;
        if (this->performMemoryPrefetch == true) {
            executeMemAdviseBeforePrefetch = true;
        }
        return ZE_RESULT_SUCCESS;
    }

    ze_result_t appendMemoryPrefetch(const void *ptr, size_t count) override {
        this->performMemoryPrefetch = true;
        appendMemoryPrefetchCallCount++;
        return ZE_RESULT_SUCCESS;
    }

    uint32_t executeMemAdviseCallCount = 0;
    uint32_t appendMemoryPrefetchCallCount = 0;
    bool executeMemAdviseBeforePrefetch = false;
};

template <GFXCORE_FAMILY gfxCoreFamily>
struct MockCommandListExtSem : public WhiteBox<::L0::CommandListCoreFamily<gfxCoreFamily>> {
    using BaseClass = WhiteBox<::L0::CommandListCoreFamily<gfxCoreFamily>>;

    using BaseClass::semaphoreSignalHostFunction;
    using BaseClass::semaphoreWaitHostFunction;
    using typename BaseClass::ExternalSemaphoreHostFunctionData;

    ze_result_t appendHostFunction(ze_host_function_callback_t pHostFunction, void *pUserData, const void *pNext,
                                   ze_event_handle_t hSignalEvent, uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents,
                                   CmdListHostFunctionParameters &parameters) override {
        appendHostFunctionCalledTimes++;
        capturedHostFunction = pHostFunction;
        capturedUserData = pUserData;
        return ZE_RESULT_SUCCESS;
    }

    uint32_t appendHostFunctionCalledTimes = 0u;
    ze_host_function_callback_t capturedHostFunction = nullptr;
    void *capturedUserData = nullptr;
};

template <GFXCORE_FAMILY gfxCoreFamily>
struct MockCommandListImmediateExtSem : public WhiteBox<::L0::CommandListCoreFamilyImmediate<gfxCoreFamily>> {
    using BaseClass = WhiteBox<::L0::CommandListCoreFamilyImmediate<gfxCoreFamily>>;

    using BaseClass::semaphoreSignalHostFunction;
    using BaseClass::semaphoreWaitHostFunction;
    using typename BaseClass::ExternalSemaphoreHostFunctionData;

    MockCommandListImmediateExtSem() : WhiteBox<::L0::CommandListCoreFamilyImmediate<gfxCoreFamily>>() {}

    ze_result_t appendHostFunction(ze_host_function_callback_t pHostFunction, void *pUserData, const void *pNext,
                                   ze_event_handle_t hSignalEvent, uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents,
                                   CmdListHostFunctionParameters &parameters) override {
        appendHostFunctionCalledTimes++;
        capturedHostFunction = pHostFunction;
        capturedUserData = pUserData;
        return ZE_RESULT_SUCCESS;
    }

    uint32_t appendHostFunctionCalledTimes = 0u;
    ze_host_function_callback_t capturedHostFunction = nullptr;
    void *capturedUserData = nullptr;
};

template <GFXCORE_FAMILY gfxCoreFamily>
struct MutableLikeCommandList : public WhiteBox<::L0::CommandListCoreFamily<gfxCoreFamily>> {
    void *asMutable() override { return this; }
};

} // namespace ult
} // namespace L0
