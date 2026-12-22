/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/assert_handler/assert_handler.h"
#include "shared/source/command_container/command_encoder.h"
#include "shared/source/command_container/encode_surface_state.h"
#include "shared/source/command_stream/command_stream_receiver_hw.h"
#include "shared/source/command_stream/scratch_space_controller.h"
#include "shared/source/command_stream/wait_status.h"
#include "shared/source/debugger/debugger_l0.h"
#include "shared/source/device/device.h"
#include "shared/source/direct_submission/relaxed_ordering_helper.h"
#include "shared/source/helpers/api_specific_config.h"
#include "shared/source/helpers/bindless_heaps_helper.h"
#include "shared/source/helpers/blit_commands_helper.h"
#include "shared/source/helpers/completion_stamp.h"
#include "shared/source/helpers/cpu_copy_helper.h"
#include "shared/source/helpers/engine_node_helper.h"
#include "shared/source/helpers/hw_info.h"
#include "shared/source/helpers/in_order_cmd_helpers.h"
#include "shared/source/helpers/kmd_notify_properties.h"
#include "shared/source/helpers/state_base_address_helper.h"
#include "shared/source/helpers/surface_format_info.h"
#include "shared/source/memory_manager/internal_allocation_storage.h"
#include "shared/source/memory_manager/unified_memory_manager.h"
#include "shared/source/os_interface/os_context.h"
#include "shared/source/os_interface/performance_counters.h"
#include "shared/source/utilities/cpu_info.h"
#include "shared/source/utilities/cpuintrinsics.h"
#include "shared/source/utilities/host_clock.h"
#include "shared/source/utilities/staging_buffer_manager.h"
#include "shared/source/utilities/wait_util.h"

#include "level_zero/core/source/cmdlist/cmdlist_host_function_parameters.h"
#include "level_zero/core/source/cmdlist/cmdlist_hw_immediate.h"
#include "level_zero/core/source/cmdqueue/cmdqueue_cmdlist_execution_internal_options.h"
#include "level_zero/core/source/cmdqueue/cmdqueue_hw.h"
#include "level_zero/core/source/device/bcs_split.h"
#include "level_zero/core/source/device/device.h"
#include "level_zero/core/source/driver/driver_handle.h"
#include "level_zero/core/source/driver/kernel_dispatch_stats_reporter.h"
#include "level_zero/core/source/gfx_core_helpers/l0_gfx_core_helper.h"
#include "level_zero/core/source/helpers/error_code_helper_l0.h"
#include "level_zero/core/source/image/image.h"
#include "level_zero/core/source/kernel/kernel_imp.h"
#include "level_zero/core/source/semaphore/external_semaphore_imp.h"

#include "encode_surface_state_args.h"

#include <algorithm>
#include <cmath>
#include <functional>

namespace L0 {

template <GFXCORE_FAMILY gfxCoreFamily>
CommandListCoreFamilyImmediate<gfxCoreFamily>::CommandListCoreFamilyImmediate(uint32_t numIddsPerBlock) : BaseClass(numIddsPerBlock) {
    computeFlushMethod = &CommandListCoreFamilyImmediate<gfxCoreFamily>::flushRegularTask;
}

template <GFXCORE_FAMILY gfxCoreFamily>
void CommandListCoreFamilyImmediate<gfxCoreFamily>::tryReassignCsrAtSafeTransitionPoint() {
    if (!this->csrReassignmentAllowed || this->csrReassignmentSuspended || (this->openMetricQueryCount > 0) || (this->getCsr(false)->getActivePartitions() > 1)) {
        return;
    }

    if (!this->cmdQImmediate->isCsrOversubscribed() || !isCsrReassignmentSafe()) {
        return;
    }

    auto previousCsr = this->cmdQImmediate->getCsr();
    const auto previousTaskCount = this->cmdQImmediate->getTaskCount();
    if (!this->cmdQImmediate->reassignCsr()) {
        return;
    }

    if (!this->isInOrderExecutionEnabled()) {
        previousCsr->downloadAllocations(true, previousTaskCount);
        previousCsr->getInternalAllocationStorage()->cleanAllocationList(previousTaskCount, NEO::AllocationUsage::TEMPORARY_ALLOCATION);
    }

    auto reassignedCsr = this->cmdQImmediate->getCsr();
    this->commandContainer.setImmediateCmdListCsr(reassignedCsr);
    this->lastHostSynchronizeTaskCounts.invalidate();
    this->lastBarrierTaskCounts.invalidate();
    this->stagingDependencyTaskCounts.store(0, 0);
    if (this->inOrderExecInfo) {
        // non-walker in-order signaling waits for completion on the previous context's ring only, so it is not validated with dynamic context reassignment
        DEBUG_BREAK_IF(!this->duplicatedInOrderCounterStorageEnabled || (this->compactL3FlushEventPacket && this->dcFlushSupport));
        this->inOrderExecInfo->setSimulationUploadCsr(reassignedCsr);
        this->implicitDependencyOnPreviousCsrPending = true;
        this->latestOperationRequiredNonWalkerInOrderCmdsChaining = false;
        this->csrBeforeReassignment = previousCsr;
        this->taskCountBeforeReassignment = previousTaskCount;
        auto trackedTarget = std::find_if(this->previousCsrsAwaitingCompletion.begin(), this->previousCsrsAwaitingCompletion.end(),
                                          [previousCsr](const auto &target) { return target.first == previousCsr; });
        if (trackedTarget == this->previousCsrsAwaitingCompletion.end()) {
            this->previousCsrsAwaitingCompletion.push_back({previousCsr, previousTaskCount});
        } else {
            trackedTarget->second = previousTaskCount;
        }
    }
}

template <GFXCORE_FAMILY gfxCoreFamily>
void CommandListCoreFamilyImmediate<gfxCoreFamily>::releasePreviousCsrCompletionTarget() {
    if (!this->implicitDependencyOnPreviousCsrPending) {
        this->csrBeforeReassignment = nullptr;
    }
}

template <GFXCORE_FAMILY gfxCoreFamily>
bool CommandListCoreFamilyImmediate<gfxCoreFamily>::isCsrReassignmentSafe() const {
    if (this->isInOrderExecutionEnabled()) {
        return !this->isInOrderCounterSignalPending() && !this->latestOperationSignaledOutsideInOrderCounter && (this->csrBeforeReassignment == nullptr);
    }

    if (!this->cmdQImmediate->isSubmittedWorkCompleted()) {
        return false;
    }
    return std::all_of(this->cmdQImmediateCopyOffload.begin(), this->cmdQImmediateCopyOffload.end(),
                       [](CommandQueue *copyOffloadQueue) { return (copyOffloadQueue == nullptr) || copyOffloadQueue->isSubmittedWorkCompleted(); });
}

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t CommandListCoreFamilyImmediate<gfxCoreFamily>::checkAvailableSpace(uint32_t numEvents, bool hasRelaxedOrderingDependencies, size_t commandSize, bool requestCommandBufferInLocalMem, bool copyOperation) {
    auto immediateInitStatus = this->ensureImmediateResourcesInitialized();
    if (immediateInitStatus != ZE_RESULT_SUCCESS) {
        return immediateInitStatus;
    }

    this->tryReassignCsrAtSafeTransitionPoint();

    // Dual-stream copies select their CSR after resolving the allocations.
    if (!copyOperation || !isDualStreamCopyOffloadOperation(true) || this->frontEndControllerEnabled) {
        auto stateInitStatus = this->getCsr(false)->ensureStateInitSubmitted();
        if (stateInitStatus != NEO::SubmissionStatus::success) {
            return getErrorCodeForSubmissionStatus(stateInitStatus);
        }
    }

    this->commandContainer.fillReusableAllocationLists();

    // Command container might have two command buffers - one in local mem (mainly for relaxed ordering and any other specific purposes) and one in system mem for copying into ring buffer.
    // If relaxed ordering is needed in given dispatch or if we need to force Local mem usage, and current command stream is in system memory, swap of command streams is required to ensure local memory.
    // If relaxed ordering is not needed and command buffer is in local mem, then also we need to swap.
    bool swapStreams = false;
    bool systemMemoryPool = NEO::MemoryPoolHelper::isSystemMemoryPool(this->commandContainer.getCommandStream()->getGraphicsAllocation()->getMemoryPool());
    if (hasRelaxedOrderingDependencies) {
        if (systemMemoryPool) {
            swapStreams = true;
        }
    } else {
        swapStreams = requestCommandBufferInLocalMem == systemMemoryPool;
    }

    if (swapStreams) {
        if (this->commandContainer.swapStreams()) {
            this->cmdListCurrentStartOffset = this->commandContainer.getCommandStream()->getUsed();
        }
    }

    if (const auto blitPauses = this->selectBlitPauses(true); blitPauses.beforeWorkload || blitPauses.afterWorkload) [[unlikely]] {
        const auto &rootDeviceEnvironment = this->device->getNEODevice()->getRootDeviceEnvironment();
        commandSize += NEO::BlitCommandsHelper<GfxFamily>::getSizeForDebugPauseCommands(rootDeviceEnvironment);
    }

    size_t semaphoreWaitSize = NEO::EncodeSemaphore<GfxFamily>::getSizeMiSemaphoreWait();
    if (NEO::InOrderProgrammingHelpers::isLriFor64bDataProgrammingRequired(this->isQwordInOrderCounter(), this->device->getDeviceInfo().semaphore64bCmdSupport)) {
        semaphoreWaitSize += 2 * NEO::EncodeSetMMIO<GfxFamily>::sizeIMM;
    }
    const size_t devicePartitionCount = this->inOrderAtomicSignalingEnabled ? 1 : this->device->getNEODevice()->getDeviceBitfield().count();
    const size_t waitEventsSize = devicePartitionCount * semaphoreWaitSize * numEvents;
    const size_t requiredSize = commandSize + waitEventsSize;
    if (this->commandContainer.getCommandStream()->getAvailableSpace() < requiredSize) {
        bool requireSystemMemoryCommandBuffer = !hasRelaxedOrderingDependencies && !requestCommandBufferInLocalMem;

        for (size_t queueIndex = 0; queueIndex < this->cmdQImmediateCopyOffload.size(); queueIndex++) {
            if (const auto copyOffloadQueue = this->cmdQImmediateCopyOffload[queueIndex]) {
                const auto copyOffloadCsr = copyOffloadQueue->getCsr();
                const auto copyOffloadTaskCount = this->commandContainer.getCommandStream()->getGraphicsAllocation()->getTaskCount(copyOffloadCsr->getOsContext().getContextId());
                this->copyOffloadTagUpdateRequired[queueIndex] |= (copyOffloadTaskCount != NEO::GraphicsAllocation::objectNotUsed) && (copyOffloadTaskCount > copyOffloadCsr->peekLatestFlushedTaskCount());
            }
        }

        auto alloc = this->commandContainer.reuseExistingCmdBuffer(requireSystemMemoryCommandBuffer, requiredSize);
        bool newCmdBufferAllocated = false;

        if (!alloc) {
            alloc = this->commandContainer.allocateCommandBuffer(requireSystemMemoryCommandBuffer, requiredSize);
            if (!alloc) {
                return ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY;
            }
            newCmdBufferAllocated = true;
        }

        this->commandContainer.addCurrentCommandBufferToReusableAllocationList();
        if (newCmdBufferAllocated) {
            this->commandContainer.getCmdBufferAllocations().push_back(alloc);
        }
        this->commandContainer.setCmdBuffer(alloc);
        this->cmdListCurrentStartOffset = 0;
    }

    return ZE_RESULT_SUCCESS;
}

template <GFXCORE_FAMILY gfxCoreFamily>
size_t CommandListCoreFamilyImmediate<gfxCoreFamily>::estimateCommandSizeForImageCopyBlit(ze_image_handle_t hImage, const ze_image_region_t *pRegion) const {
    auto estimatedSize = commonImmediateCommandSize;
    if (isCopyOnly(true)) {
        const auto image = L0::Image::fromHandle(hImage);
        const auto region = pRegion ? *pRegion : getRegionFromImageDesc(image->getImageDesc());
        const auto &imgInfo = image->getImageInfo();
        if (imgInfo.imgDesc.imageType == NEO::ImageType::image1DBuffer) {
            auto &rootDeviceEnvironment = this->device->getNEODevice()->getRootDeviceEnvironment();
            const auto elementSize = imgInfo.surfaceFormat->imageElementSizeInBytes;
            const auto nBlits = image->isMimickedImage()
                                    ? NEO::BlitCommandsHelper<GfxFamily>::getNumberOfBlitsForCopyRegion({Image::getHostElementSize(elementSize, true), region.width, 1}, rootDeviceEnvironment, true, true, false)
                                    : NEO::BlitCommandsHelper<GfxFamily>::getNumberOfBlitsForCopyPerRow({region.width * elementSize, 1, 1}, rootDeviceEnvironment, true, true, false);
            return estimatedSize + estimateCopyBlitCommandsSize(nBlits, sizeof(typename GfxFamily::XY_COPY_BLT), true);
        }
        auto nBlits = static_cast<size_t>(std::max(region.depth, 1u));
        if (imgInfo.imgDesc.imageType == NEO::ImageType::image1DArray) {
            nBlits *= std::max(region.height, 1u);
        }
        estimatedSize += estimateCopyBlitCommandsSize(nBlits, sizeof(typename GfxFamily::XY_BLOCK_COPY_BLT), false);
    }
    return estimatedSize;
}

template <GFXCORE_FAMILY gfxCoreFamily>
size_t CommandListCoreFamilyImmediate<gfxCoreFamily>::estimateCommandSizeForImageToImageCopyBlit(ze_image_handle_t hDstImage, ze_image_handle_t hSrcImage,
                                                                                                 const ze_image_region_t *pDstRegion, const ze_image_region_t *pSrcRegion) const {
    return std::max(estimateCommandSizeForImageCopyBlit(hSrcImage, pSrcRegion), estimateCommandSizeForImageCopyBlit(hDstImage, pDstRegion));
}

template <GFXCORE_FAMILY gfxCoreFamily>
size_t CommandListCoreFamilyImmediate<gfxCoreFamily>::estimateCopyBlitCommandsSize(size_t nBlits, size_t sizePerBlit, bool isWriteSplitCandidate) const {
    auto &rootDeviceEnvironment = this->device->getNEODevice()->getRootDeviceEnvironment();
    auto nBlitsWithFlush = NEO::BlitCommandsHelper<GfxFamily>::isFlushBetweenBlitsRequired(rootDeviceEnvironment, isWriteSplitCandidate) ? nBlits : std::min<size_t>(nBlits, 1u);
    auto estimatedSize = sizePerBlit * nBlits + NEO::BlitCommandsHelper<GfxFamily>::estimatePostBlitsCommandsSize(nBlitsWithFlush, nBlits - nBlitsWithFlush, NEO::BlitHelper::isQueueSwitchPointAfterBlitRequired(rootDeviceEnvironment));
    if (this->arePostBlitWACmdsRequired()) {
        estimatedSize += NEO::BlitCommandsHelper<GfxFamily>::estimatePostBlitWaCommandsSize();
    }
    return estimatedSize;
}

template <GFXCORE_FAMILY gfxCoreFamily>
void CommandListCoreFamilyImmediate<gfxCoreFamily>::updateDispatchFlagsWithRequiredStreamState(NEO::DispatchFlags &dispatchFlags) {
    const auto &requiredFrontEndState = this->requiredStreamState.frontEndState;
    dispatchFlags.kernelExecutionType = (requiredFrontEndState.computeDispatchAllWalkerEnable.value == 1)
                                            ? NEO::KernelExecutionType::concurrent
                                            : NEO::KernelExecutionType::defaultType;
    dispatchFlags.disableEUFusion = (requiredFrontEndState.disableEUFusion.value == 1);
    dispatchFlags.additionalKernelExecInfo = (requiredFrontEndState.disableOverdispatch.value == 1)
                                                 ? NEO::AdditionalKernelExecInfo::disableOverdispatch
                                                 : NEO::AdditionalKernelExecInfo::notSet;

    const auto &requiredStateComputeMode = this->requiredStreamState.stateComputeMode;
    dispatchFlags.numGrfRequired = (requiredStateComputeMode.largeGrfMode.value == 1) ? GrfConfig::largeGrfNumber
                                                                                      : GrfConfig::defaultGrfNumber;
    dispatchFlags.threadArbitrationPolicy = requiredStateComputeMode.threadArbitrationPolicy.value;

    const auto &requiredPipelineSelect = this->requiredStreamState.pipelineSelect;
    dispatchFlags.pipelineSelectArgs.systolicPipelineSelectMode = requiredPipelineSelect.systolicMode.value == 1;
    if (this->containsStatelessUncachedResource) {
        dispatchFlags.l3CacheSettings = NEO::L3CachingSettings::l3CacheOff;
        this->containsStatelessUncachedResource = false;
    } else {
        dispatchFlags.l3CacheSettings = NEO::L3CachingSettings::l3CacheOn;
    }
}

template <GFXCORE_FAMILY gfxCoreFamily>
NEO::CompletionStamp CommandListCoreFamilyImmediate<gfxCoreFamily>::flushBcsTask(NEO::LinearStream &cmdStreamTask, size_t taskStartOffset, bool hasStallingCmds, bool hasRelaxedOrderingDependencies, bool requireTaskCountUpdate, NEO::AppendOperations appendOperation, NEO::CommandStreamReceiver *csr) {
    bool copyOffloadTagUpdateRequired = false;
    for (size_t queueIndex = 0; queueIndex < this->cmdQImmediateCopyOffload.size(); queueIndex++) {
        if (this->cmdQImmediateCopyOffload[queueIndex] && (this->cmdQImmediateCopyOffload[queueIndex]->getCsr() == csr)) {
            copyOffloadTagUpdateRequired = this->copyOffloadTagUpdateRequired[queueIndex];
            this->copyOffloadTagUpdateRequired[queueIndex] = false;
        }
    }

    NEO::DispatchBcsFlags dispatchBcsFlags(
        this->isSyncModeQueue || requireTaskCountUpdate || copyOffloadTagUpdateRequired, // flushTaskCount
        hasStallingCmds,                                                                 // hasStallingCmds
        hasRelaxedOrderingDependencies                                                   // hasRelaxedOrderingDependencies
    );
    dispatchBcsFlags.optionalEpilogueCmdStream = getOptionalEpilogueCmdStream(&cmdStreamTask, appendOperation);
    dispatchBcsFlags.optionalEpilogueCmdStreamStartOffset = this->cmdListCurrentStartOffset;
    dispatchBcsFlags.dispatchOperation = appendOperation;
    dispatchBcsFlags.throttle = this->queueThrottle;

    CommandList::storeReferenceTsToMappedEvents(true);

    return csr->flushBcsTask(cmdStreamTask, taskStartOffset, dispatchBcsFlags, this->device->getHwInfo());
}

template <GFXCORE_FAMILY gfxCoreFamily>
void CommandListCoreFamilyImmediate<gfxCoreFamily>::handleDebugSurfaceStateUpdate(NEO::IndirectHeap *ssh) {

    NEO::Device *neoDevice = this->device->getNEODevice();
    if (neoDevice->getDebugger() && !neoDevice->getBindlessHeapsHelper()) {
        auto csrHw = static_cast<NEO::CommandStreamReceiverHw<GfxFamily> *>(getCsr(false));
        auto &sshState = csrHw->getSshState();
        bool sshDirty = sshState.updateAndCheck(ssh);

        if (sshDirty) {
            auto surfaceStateSpace = neoDevice->getDebugger()->getDebugSurfaceReservedSurfaceState(*ssh);

            NEO::EncodeSurfaceStateArgs args;
            args.outMemory = surfaceStateSpace;
            args.graphicsAddress = this->device->getDebugSurface()->getGpuAddress();
            args.size = this->device->getDebugSurface()->getUnderlyingBufferSize();
            args.mocs = this->device->getMOCS(false, false);
            args.numAvailableDevices = neoDevice->getNumGenericSubDevices();
            args.allocation = this->device->getDebugSurface();
            args.gmmHelper = neoDevice->getGmmHelper();
            args.areMultipleSubDevicesInContext = false;
            args.isDebuggerActive = true;
            neoDevice->getGfxCoreHelper().encodeBufferSurfaceState(args);
        }
    }
}

template <GFXCORE_FAMILY gfxCoreFamily>
template <bool streamStatesSupported>
void CommandListCoreFamilyImmediate<gfxCoreFamily>::handleHeapsAndResidencyForImmediateRegularTask(void *&sshCpuBaseAddress) {
    NEO::IndirectHeap *dsh = nullptr;
    NEO::IndirectHeap *ioh = this->commandContainer.getIndirectHeap(NEO::IndirectHeap::Type::indirectObject);
    NEO::IndirectHeap *ssh = nullptr;

    const auto bindlessHeapsHelper = this->device->getNEODevice()->getBindlessHeapsHelper();
    const bool useGlobalHeaps = bindlessHeapsHelper != nullptr;
    auto csr = getCsr(false);

    csr->makeResident(*ioh->getGraphicsAllocation());

    if constexpr (streamStatesSupported) {
        if (this->requiredStreamState.stateBaseAddress.indirectObjectBaseAddress.value == NEO::StreamProperty64::initValue) {
            this->requiredStreamState.stateBaseAddress.setPropertiesIndirectState(ioh->getHeapGpuBase(), ioh->getHeapSizeInPages());
        }
    }

    if (this->cmdListHeapAddressModel == NEO::HeapAddressModel::globalStateless) {
        ssh = csr->getGlobalStatelessHeap();
        csr->makeResident(*ssh->getGraphicsAllocation());

        if constexpr (streamStatesSupported) {
            if (this->requiredStreamState.stateBaseAddress.surfaceStateBaseAddress.value == NEO::StreamProperty64::initValue) {
                this->requiredStreamState.stateBaseAddress.setPropertiesSurfaceState(NEO::getStateBaseAddressForSsh(*ssh, useGlobalHeaps),
                                                                                     NEO::getStateSizeForSsh(*ssh, useGlobalHeaps));
            }
        }
    } else if (this->immediateCmdListHeapSharing) {
        ssh = this->commandContainer.getSurfaceStateHeapReserve().indirectHeapReservation;
        if (ssh->getGraphicsAllocation()) {
            csr->makeResident(*ssh->getGraphicsAllocation());

            if constexpr (streamStatesSupported) {
                this->requiredStreamState.stateBaseAddress.setPropertiesBindingTableSurfaceState(NEO::getStateBaseAddressForSsh(*ssh, useGlobalHeaps),
                                                                                                 NEO::getStateSizeForSsh(*ssh, useGlobalHeaps),
                                                                                                 NEO::getStateBaseAddressForSsh(*ssh, useGlobalHeaps),
                                                                                                 NEO::getStateSizeForSsh(*ssh, useGlobalHeaps));
            }
        }
        if (this->dynamicHeapRequired) {
            dsh = this->commandContainer.getDynamicStateHeapReserve().indirectHeapReservation;
            if (dsh->getGraphicsAllocation()) {
                csr->makeResident(*dsh->getGraphicsAllocation());
                if constexpr (streamStatesSupported) {
                    this->requiredStreamState.stateBaseAddress.setPropertiesDynamicState(NEO::getStateBaseAddress(*dsh, useGlobalHeaps),
                                                                                         NEO::getStateSize(*dsh, useGlobalHeaps));
                }
            }
        }
    } else {
        if (this->dynamicHeapRequired) {
            dsh = this->commandContainer.getIndirectHeap(NEO::IndirectHeap::Type::dynamicState);
            csr->makeResident(*dsh->getGraphicsAllocation());
            if constexpr (streamStatesSupported) {
                this->requiredStreamState.stateBaseAddress.setPropertiesDynamicState(NEO::getStateBaseAddress(*dsh, useGlobalHeaps),
                                                                                     NEO::getStateSize(*dsh, useGlobalHeaps));
            }
        }
        ssh = this->commandContainer.getIndirectHeap(NEO::IndirectHeap::Type::surfaceState);
        if (ssh) {
            csr->makeResident(*ssh->getGraphicsAllocation());
            if constexpr (streamStatesSupported) {
                this->requiredStreamState.stateBaseAddress.setPropertiesBindingTableSurfaceState(NEO::getStateBaseAddressForSsh(*ssh, useGlobalHeaps),
                                                                                                 NEO::getStateSizeForSsh(*ssh, useGlobalHeaps),
                                                                                                 NEO::getStateBaseAddressForSsh(*ssh, useGlobalHeaps),
                                                                                                 NEO::getStateSizeForSsh(*ssh, useGlobalHeaps));
            }
        }
    }
    auto debugger = this->device->getL0Debugger();
    if (debugger) {
        if (debugger->isSbaTrackingEnabled()) {
            csr->makeResident(*debugger->getSbaTrackingBuffer(csr->getOsContext().getContextId()));
        }
        csr->makeResident(*this->device->getDebugSurface());
        if (bindlessHeapsHelper) {
            auto specialSsh = bindlessHeapsHelper->getHeap(NEO::BindlessHeapsHelper::specialSsh);
            UNRECOVERABLE_IF(specialSsh == nullptr);
            csr->makeResident(*specialSsh->getGraphicsAllocation());
        }
    }

    if (ssh) {
        sshCpuBaseAddress = ssh->getCpuBase();
        if (debugger) {
            handleDebugSurfaceStateUpdate(ssh);
        }
    }

    csr->setRequiredScratchSizes(this->getCommandListPerThreadScratchSize(0u), this->getCommandListPerThreadScratchSize(1u));
}

template <GFXCORE_FAMILY gfxCoreFamily>
NEO::CompletionStamp CommandListCoreFamilyImmediate<gfxCoreFamily>::flushImmediateRegularTask(NEO::LinearStream &cmdStreamTask, size_t taskStartOffset, bool hasStallingCmds,
                                                                                              bool hasRelaxedOrderingDependencies, NEO::AppendOperations appendOperation, bool requireTaskCountUpdate) {
    void *sshCpuPointer = nullptr;
    constexpr bool streamStatesSupported = true;

    if (appendOperation == NEO::AppendOperations::kernel) {
        handleHeapsAndResidencyForImmediateRegularTask<streamStatesSupported>(sshCpuPointer);
    }

    NEO::LinearStream *optionalEpilogueCmdStream = getOptionalEpilogueCmdStream(&cmdStreamTask, appendOperation);

    NEO::ImmediateDispatchFlags dispatchFlags{
        &this->requiredStreamState,           // requiredState
        sshCpuPointer,                        // sshCpuBase
        optionalEpilogueCmdStream,            // optionalEpilogueCmdStream
        this->cmdListCurrentStartOffset,      // optionalEpilogueCmdStreamStartOffset
        appendOperation,                      // dispatchOperation
        this->isSyncModeQueue,                // blockingAppend
        requireTaskCountUpdate,               // requireTaskCountUpdate
        hasRelaxedOrderingDependencies,       // hasRelaxedOrderingDependencies
        hasStallingCmds,                      // hasStallingCmds
        this->isWalkerWithProfilingEnqueued,  // isWalkerWithProfilingEnqueued
        this->hasMidThreadPreemptionKernel(), // hasMidThreadPreemptionKernel
        this->queueThrottle                   // throttle
    };
    this->isWalkerWithProfilingEnqueued = false;
    CommandList::storeReferenceTsToMappedEvents(true);

    return getCsr(false)->flushImmediateTask(cmdStreamTask,
                                             taskStartOffset,
                                             dispatchFlags,
                                             *(this->device->getNEODevice()));
}

template <GFXCORE_FAMILY gfxCoreFamily>
NEO::CompletionStamp CommandListCoreFamilyImmediate<gfxCoreFamily>::flushImmediateRegularTaskHeapless(NEO::LinearStream &cmdStreamTask, size_t taskStartOffset, bool hasStallingCmds,
                                                                                                      bool hasRelaxedOrderingDependencies, NEO::AppendOperations appendOperation, bool requireTaskCountUpdate) {

    void *sshCpuPointer = nullptr;
    constexpr bool streamStatesSupported = false;

    if (appendOperation == NEO::AppendOperations::kernel) {
        handleHeapsAndResidencyForImmediateRegularTask<streamStatesSupported>(sshCpuPointer);
    }

    NEO::LinearStream *optionalEpilogueCmdStream = getOptionalEpilogueCmdStream(&cmdStreamTask, appendOperation);

    NEO::ImmediateDispatchFlags dispatchFlags{
        nullptr,                             // requiredState
        sshCpuPointer,                       // sshCpuBase
        optionalEpilogueCmdStream,           // optionalEpilogueCmdStream
        this->cmdListCurrentStartOffset,     // optionalEpilogueCmdStreamStartOffset
        appendOperation,                     // dispatchOperation
        this->isSyncModeQueue,               // blockingAppend
        requireTaskCountUpdate,              // requireTaskCountUpdate
        hasRelaxedOrderingDependencies,      // hasRelaxedOrderingDependencies
        hasStallingCmds,                     // hasStallingCmds
        this->isWalkerWithProfilingEnqueued, // isWalkerWithProfilingEnqueued
        false,                               // hasMidThreadPreemptionKernel
        this->queueThrottle                  // throttle
    };
    this->isWalkerWithProfilingEnqueued = false;
    CommandList::storeReferenceTsToMappedEvents(true);

    return getCsr(false)->flushImmediateTaskHeapless(cmdStreamTask,
                                                     taskStartOffset,
                                                     dispatchFlags,
                                                     *(this->device->getNEODevice()));
}

template <GFXCORE_FAMILY gfxCoreFamily>
NEO::CompletionStamp CommandListCoreFamilyImmediate<gfxCoreFamily>::flushRegularTask(NEO::LinearStream &cmdStreamTask, size_t taskStartOffset, bool hasStallingCmds, bool hasRelaxedOrderingDependencies, NEO::AppendOperations appendOperation, bool requireTaskCountUpdate) {
    auto csr = getCsr(false);

    NEO::DispatchFlags dispatchFlags(
        nullptr,                                                                      // barrierTimestampPacketNodes
        {},                                                                           // pipelineSelectArgs
        nullptr,                                                                      // flushStampReference
        NEO::getSubmissionThrottle(this->queueThrottle, csr->getUmdPowerHintValue()), // throttle
        this->getCommandListPreemptionMode(),                                         // preemptionMode
        GrfConfig::notApplicable,                                                     // numGrfRequired
        NEO::L3CachingSettings::l3CacheOn,                                            // l3CacheSettings
        NEO::ThreadArbitrationPolicy::NotPresent,                                     // threadArbitrationPolicy
        NEO::AdditionalKernelExecInfo::notApplicable,                                 // additionalKernelExecInfo
        NEO::KernelExecutionType::notApplicable,                                      // kernelExecutionType
        NEO::MemoryCompressionState::notApplicable,                                   // memoryCompressionState
        NEO::QueueSliceCount::defaultSliceCount,                                      // sliceCount
        this->isSyncModeQueue,                                                        // blocking
        this->isSyncModeQueue,                                                        // dcFlush
        this->getCommandListSLMEnable(),                                              // useSLM
        this->isSyncModeQueue || requireTaskCountUpdate,                              // guardCommandBufferWithPipeControl
        false,                                                                        // gsba32BitRequired
        false,                                                                        // lowPriority
        true,                                                                         // implicitFlush
        csr->isNTo1SubmissionModelEnabled(),                                          // outOfOrderExecutionAllowed
        false,                                                                        // epilogueRequired
        this->device->getNEODevice()->getNumGenericSubDevices() > 1,                  // areMultipleSubDevicesInContext
        false,                                                                        // memoryMigrationRequired
        false,                                                                        // textureCacheFlush
        hasStallingCmds,                                                              // hasStallingCmds
        hasRelaxedOrderingDependencies,                                               // hasRelaxedOrderingDependencies
        false,                                                                        // stateCacheInvalidation
        false,                                                                        // isStallingCommandsOnNextFlushRequired
        false                                                                         // isDcFlushRequiredOnStallingCommandsOnNextFlush
    );

    dispatchFlags.isWalkerWithProfilingEnqueued = this->getAndClearIsWalkerWithProfilingEnqueued();
    dispatchFlags.hasMidThreadPreemptionKernel = this->hasMidThreadPreemptionKernel();
    dispatchFlags.optionalEpilogueCmdStream = getOptionalEpilogueCmdStream(&cmdStreamTask, appendOperation);
    dispatchFlags.optionalEpilogueCmdStreamStartOffset = this->cmdListCurrentStartOffset;

    auto ioh = (this->commandContainer.getIndirectHeap(NEO::IndirectHeap::Type::indirectObject));
    NEO::IndirectHeap *dsh = nullptr;
    NEO::IndirectHeap *ssh = nullptr;

    if (appendOperation == NEO::AppendOperations::kernel) {
        this->updateDispatchFlagsWithRequiredStreamState(dispatchFlags);
        csr->setRequiredScratchSizes(this->getCommandListPerThreadScratchSize(0u), this->getCommandListPerThreadScratchSize(1u));

        if (this->cmdListHeapAddressModel == NEO::HeapAddressModel::globalStateless) {
            ssh = csr->getGlobalStatelessHeap();
        } else if (this->immediateCmdListHeapSharing) {
            auto &sshReserveConfig = this->commandContainer.getSurfaceStateHeapReserve();
            if (sshReserveConfig.indirectHeapReservation->getGraphicsAllocation()) {
                ssh = sshReserveConfig.indirectHeapReservation;
            }
            auto &dshReserveConfig = this->commandContainer.getDynamicStateHeapReserve();
            if (this->dynamicHeapRequired && dshReserveConfig.indirectHeapReservation->getGraphicsAllocation()) {
                dsh = dshReserveConfig.indirectHeapReservation;
            }
        } else {
            dsh = this->commandContainer.getIndirectHeap(NEO::IndirectHeap::Type::dynamicState);
            ssh = this->commandContainer.getIndirectHeap(NEO::IndirectHeap::Type::surfaceState);
        }

        if (this->device->getL0Debugger() && NEO::Debugger::isDebugEnabled(this->internalUsage)) {
            if (this->device->getL0Debugger()->isSbaTrackingEnabled()) {
                csr->makeResident(*this->device->getL0Debugger()->getSbaTrackingBuffer(csr->getOsContext().getContextId()));
            }
            csr->makeResident(*this->device->getDebugSurface());
            if (this->device->getNEODevice()->getBindlessHeapsHelper()) {
                auto specialSsh = this->device->getNEODevice()->getBindlessHeapsHelper()->getHeap(NEO::BindlessHeapsHelper::specialSsh);
                UNRECOVERABLE_IF(specialSsh == nullptr);
                csr->makeResident(*specialSsh->getGraphicsAllocation());
            }
        }

        NEO::Device *neoDevice = this->device->getNEODevice();
        if (neoDevice->getDebugger() && this->immediateCmdListHeapSharing && !neoDevice->getBindlessHeapsHelper()) {
            auto csrHw = static_cast<NEO::CommandStreamReceiverHw<GfxFamily> *>(csr);
            auto sshStateCopy = csrHw->getSshState();
            bool sshDirty = sshStateCopy.updateAndCheck(ssh);

            if (sshDirty) {
                auto surfaceStateSpace = neoDevice->getDebugger()->getDebugSurfaceReservedSurfaceState(*ssh);

                NEO::EncodeSurfaceStateArgs args;
                args.outMemory = surfaceStateSpace;
                args.graphicsAddress = this->device->getDebugSurface()->getGpuAddress();
                args.size = this->device->getDebugSurface()->getUnderlyingBufferSize();
                args.mocs = this->device->getMOCS(false, false);
                args.numAvailableDevices = neoDevice->getNumGenericSubDevices();
                args.allocation = this->device->getDebugSurface();
                args.gmmHelper = neoDevice->getGmmHelper();
                args.areMultipleSubDevicesInContext = false;
                args.isDebuggerActive = true;
                neoDevice->getGfxCoreHelper().encodeBufferSurfaceState(args);
            }
        }
    }

    CommandList::storeReferenceTsToMappedEvents(true);

    return csr->flushTask(
        cmdStreamTask,
        taskStartOffset,
        dsh,
        ioh,
        ssh,
        csr->peekTaskLevel(),
        dispatchFlags,
        *(this->device->getNEODevice()));
}

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t CommandListCoreFamilyImmediate<gfxCoreFamily>::executeCommandListImmediateWithFlushTask(bool performMigration, bool hasStallingCmds, bool hasRelaxedOrderingDependencies, NEO::AppendOperations appendOperation,
                                                                                                    bool copyOffloadSubmission, bool requireTaskCountUpdate,
                                                                                                    MutexLock *outerLock,
                                                                                                    std::unique_lock<std::mutex> *outerLockForIndirect) {
    const auto copyOffloadModeForOperation = getCopyOffloadModeForOperation(copyOffloadSubmission);
    return executeCommandListImmediateWithFlushTaskImpl(performMigration, hasStallingCmds, hasRelaxedOrderingDependencies, appendOperation, requireTaskCountUpdate, getCmdQImmediate(copyOffloadModeForOperation), outerLock, outerLockForIndirect);
}

template <GFXCORE_FAMILY gfxCoreFamily>
inline ze_result_t CommandListCoreFamilyImmediate<gfxCoreFamily>::executeCommandListImmediateWithFlushTaskImpl(bool performMigration, bool hasStallingCmds, bool hasRelaxedOrderingDependencies, NEO::AppendOperations appendOperation,
                                                                                                               bool requireTaskCountUpdate, CommandQueue *cmdQ,
                                                                                                               MutexLock *outerLock,
                                                                                                               std::unique_lock<std::mutex> *outerLockForIndirect) {
    auto csr = cmdQ->getCsr();
    if (csr->isResidencyContainerDuplicateRemovalRequired()) {
        this->commandContainer.removeDuplicatesFromResidencyContainer();
    }

    auto commandStream = this->commandContainer.getCommandStream();
    size_t commandStreamStart = this->cmdListCurrentStartOffset;
    if (appendOperation == NEO::AppendOperations::cmdList && this->dispatchCmdListBatchBufferAsPrimary) {
        auto cmdListStartCmdBufferStream = cmdQ->getStartingCmdBuffer();
        // check if queue starting stream is the same as immediate,
        // if they are the same - immediate command list buffer has preamble in it including jump from immediate to regular cmdlist - proceed normal
        // if not - regular cmdlist is the starting command buffer - no queue preamble or waiting commands
        if (cmdListStartCmdBufferStream != commandStream) {
            commandStream = cmdListStartCmdBufferStream;
            commandStreamStart = 0u;
        }
    }

    auto lockCSR = outerLock != nullptr ? std::move(*outerLock) : csr->obtainUniqueOwnership();
    if (this->flushTagUpdateBeforeNextSubmission) {
        this->flushTagUpdateBeforeNextSubmission = false;
        csr->flushTagUpdateIfRequired();
    }

    std::unique_lock<std::mutex> lockForIndirect;

    if (appendOperation != NEO::AppendOperations::cmdList) {
        if (NEO::ApiSpecificConfig::isSharedAllocPrefetchEnabled()) {
            auto svmAllocMgr = this->device->getDriverHandle()->getSvmAllocsManager();
            svmAllocMgr->prefetchSVMAllocs(*this->device->getNEODevice(), *csr);
        }

        cmdQ->registerCsrClient();

        if (this->hasIndirectAllocationsAllowed()) {
            cmdQ->handleIndirectAllocationResidency(this->getUnifiedMemoryControls(), lockForIndirect, performMigration);
        }

        if (performMigration) {
            auto pageFaultManager = this->device->getDriverHandle()->getMemoryManager()->getPageFaultManager();
            if (pageFaultManager == nullptr) {
                performMigration = false;
            }
        }

        if (this->isInOrderExecutionEnabled() && this->inOrderExecInfo.get() && this->isCopyOffloadCmdQImmediate(cmdQ)) {
            this->commandContainer.addToResidencyContainer(this->getDeviceCounterAllocForResidency(this->inOrderExecInfo->getDeviceCounterAllocation()));
            this->addInOrderHostCountersToResidency(this->commandContainer);
        }

        cmdQ->makeResidentAndMigrate(performMigration, this->commandContainer.getResidencyContainer());

        if (performMigration) {
            this->migrateSharedAllocations();
        }
        // madvise must precede prefetch
        for (auto &operation : this->memAdviseOperations) {
            this->executeMemAdvise(operation.hDevice, operation.ptr, operation.size, operation.advice);
        }
        this->memAdviseOperations.clear();

        if (this->performMemoryPrefetch) {
            auto prefetchManager = this->device->getDriverHandle()->getMemoryManager()->getPrefetchManager();
            if (prefetchManager) {
                prefetchManager->migrateAllocationsToGpu(this->getPrefetchContext(),
                                                         *this->device->getDriverHandle()->getSvmAllocsManager(),
                                                         *this->device->getNEODevice(),
                                                         *csr);
            }
            this->removeMemoryPrefetchAllocations();
        }

        static_cast<CommandQueueHw<gfxCoreFamily> *>(this->cmdQImmediate)->patchCommands(*this, 0u, false, false, nullptr);
    } else {
        lockForIndirect = std::move(*outerLockForIndirect);
        cmdQ->makeResidentForResidencyContainer(this->commandContainer.getResidencyContainer());
    }

    auto epilogueCommandStream = this->commandContainer.getCommandStream();
    const auto epilogueCommandStreamUsedBeforeFlush = epilogueCommandStream->getUsed();
    const auto csrPendingSubmissionRequests = csr->peekPendingSubmissionRequests();
    const bool walkerWithProfilingEnqueued = this->isWalkerWithProfilingEnqueued;
    const auto copyOffloadTagUpdateRequired = this->copyOffloadTagUpdateRequired;

    NEO::CompletionStamp completionStamp;
    if (cmdQ->peekIsCopyOnlyCommandQueue()) {
        completionStamp = flushBcsTask(*commandStream, commandStreamStart, hasStallingCmds, hasRelaxedOrderingDependencies, requireTaskCountUpdate, appendOperation, csr);
    } else {
        completionStamp = (this->*computeFlushMethod)(*commandStream, commandStreamStart, hasStallingCmds, hasRelaxedOrderingDependencies, appendOperation, requireTaskCountUpdate);
        this->sharedHeapReservationsValid = false;
    }

    if (this->pendingSubmissionPauses.beforeWorkloadProgrammed || this->pendingSubmissionPauses.afterWorkloadCommand) [[unlikely]] {
        this->pendingSubmissionPauses = {};
    }

    if (completionStamp.taskCount > NEO::CompletionStamp::notReady) {
        if (csr->isGpuHangDetected()) {
            this->handlePostSubmissionState();
            return ZE_RESULT_ERROR_DEVICE_LOST;
        }
        // unless direct submission already copied them into its ring, commands stay pending for the next flush,
        // which must not run the epilogue of the failed one; it must still program what the failed one requested
        if (epilogueCommandStream->getUsed() > epilogueCommandStreamUsedBeforeFlush) {
            epilogueCommandStream->reclaimSpace(epilogueCommandStream->getUsed() - epilogueCommandStreamUsedBeforeFlush);
        }
        csr->restorePendingSubmissionRequests(csrPendingSubmissionRequests);
        this->isWalkerWithProfilingEnqueued |= walkerWithProfilingEnqueued;
        for (size_t queueIndex = 0; queueIndex < copyOffloadTagUpdateRequired.size(); queueIndex++) {
            this->copyOffloadTagUpdateRequired[queueIndex] |= copyOffloadTagUpdateRequired[queueIndex];
        }
        if (completionStamp.taskCount == NEO::CompletionStamp::outOfHostMemory) {
            return ZE_RESULT_ERROR_OUT_OF_HOST_MEMORY;
        }
        return ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY;
    }

    cmdQ->clearHeapContainer();

    // save offset from immediate stream - even when not used to dispatch commands, can be used for epilogue
    this->cmdListCurrentStartOffset = this->commandContainer.getCommandStream()->getUsed();
    this->containsAnyKernel = false;
    this->midThreadPreemptionKernelAppended = false;
    this->handlePostSubmissionState();

    if (NEO::debugManager.flags.LogKernelDispatchStats.get()) {
        NEO::collectKernelDispatchStats(kernelDispatchStatsReporter().getKernelDispatchStats(), this->commandContainer.peekKernelDispatchStats(), true);
    }

    if (NEO::debugManager.flags.PauseOnEnqueue.get() != -1 || NEO::debugManager.flags.PauseOnBlitCopy.get() != -1) [[unlikely]] {
        this->device->getNEODevice()->debugExecutionCounter++;
    }

    if (cmdQ == this->cmdQImmediate) {
        this->releasePreviousCsrCompletionTarget();
    }
    lockCSR.unlock();
    ze_result_t status = ZE_RESULT_SUCCESS;
    cmdQ->setTaskCount(completionStamp.taskCount);
    cmdQ->setFlushStamp(completionStamp.flushStamp);

    if (cmdQ == this->cmdQImmediate || this->isCopyOffloadCmdQImmediate(cmdQ)) {
        if (this->isSyncModeQueue) {
            status = hostSynchronize(std::numeric_limits<uint64_t>::max(), true);
        }
    }

    return status;
}

template <GFXCORE_FAMILY gfxCoreFamily>
bool CommandListCoreFamilyImmediate<gfxCoreFamily>::hasStallingCmdsForRelaxedOrdering(uint32_t numWaitEvents, bool relaxedOrderingDispatch) const {
    return (!relaxedOrderingDispatch && (numWaitEvents > 0 || this->hasInOrderDependencies()));
}

template <GFXCORE_FAMILY gfxCoreFamily>
void CommandListCoreFamilyImmediate<gfxCoreFamily>::tryResetKernelWithAssertFlag() {
    if (!this->kernelWithAssertAppended) {
        return;
    }

    auto csr = this->cmdQImmediate->getCsr();

    auto submittedTaskCount = this->cmdQImmediate->getTaskCount();
    auto *tagAddress = csr->getTagAddress();

    if (csr->testTaskCountReady(tagAddress, submittedTaskCount)) {
        this->kernelWithAssertAppended = false;
    }
}

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t CommandListCoreFamilyImmediate<gfxCoreFamily>::appendLaunchKernel(
    ze_kernel_handle_t kernelHandle, const ze_group_count_t &threadGroupDimensions,
    ze_event_handle_t hSignalEvent, uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents,
    CmdListKernelLaunchParams &launchParams) {
    tryResetKernelWithAssertFlag();

    bool relaxedOrderingDispatch = isRelaxedOrderingDispatchAllowed(numWaitEvents, false);
    bool stallingCmdsForRelaxedOrdering = hasStallingCmdsForRelaxedOrdering(numWaitEvents, relaxedOrderingDispatch);

    size_t perfCountersCommandsSize = 0;
    if (!launchParams.makeKernelCommandView) {
        auto perfCountersStatus = estimatePerfCountersCommandsSize(hSignalEvent ? Event::fromHandle(hSignalEvent) : nullptr, perfCountersCommandsSize);
        if (perfCountersStatus != ZE_RESULT_SUCCESS) {
            return perfCountersStatus;
        }
    }

    auto spaceCheckStatus = checkAvailableSpace(numWaitEvents, relaxedOrderingDispatch, commonImmediateCommandSize + perfCountersCommandsSize, false);
    if (spaceCheckStatus != ZE_RESULT_SUCCESS) {
        return spaceCheckStatus;
    }
    auto scratchReservationStatus = reserveScratchSpaceForKernel(kernelHandle, launchParams.externalPerThreadScratchSize[0], launchParams.externalPerThreadScratchSize[1]);
    if (scratchReservationStatus != ZE_RESULT_SUCCESS) {
        return scratchReservationStatus;
    }
    launchParams.relaxedOrderingDispatch = relaxedOrderingDispatch;
    auto ret = CommandListCoreFamily<gfxCoreFamily>::appendLaunchKernel(kernelHandle, threadGroupDimensions,
                                                                        hSignalEvent, numWaitEvents, phWaitEvents,
                                                                        launchParams);

    return flushImmediate(ret, true, stallingCmdsForRelaxedOrdering, relaxedOrderingDispatch, NEO::AppendOperations::kernel, false, hSignalEvent, false, nullptr, nullptr);
}

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t CommandListCoreFamilyImmediate<gfxCoreFamily>::reserveScratchSpaceForKernel(ze_kernel_handle_t kernelHandle, uint32_t externalPerThreadScratchSizeSlot0, uint32_t externalPerThreadScratchSizeSlot1) {
    const auto &kernelAttributes = Kernel::fromHandle(kernelHandle)->getKernelDescriptor().kernelAttributes;
    const auto requiredScratchSlot0Size = std::max(kernelAttributes.perThreadScratchSize[0], externalPerThreadScratchSizeSlot0);
    const auto requiredScratchSlot1Size = std::max(kernelAttributes.perThreadScratchSize[1], externalPerThreadScratchSizeSlot1);
    if (requiredScratchSlot0Size == 0u && requiredScratchSlot1Size == 0u) {
        return ZE_RESULT_SUCCESS;
    }
    ze_result_t initializationResult = ZE_RESULT_SUCCESS;
    auto scratchCsr = this->getCsr(false, initializationResult);
    if (scratchCsr == nullptr) {
        return initializationResult;
    }
    if (scratchCsr != this->scratchReservationCsr) {
        this->scratchReservationCsr = scratchCsr;
        this->reservedPerThreadScratchSize = {};
    }
    if (requiredScratchSlot0Size <= this->reservedPerThreadScratchSize[0] && requiredScratchSlot1Size <= this->reservedPerThreadScratchSize[1]) {
        return ZE_RESULT_SUCCESS;
    }
    if (!scratchCsr->reserveScratchSpace(requiredScratchSlot0Size, requiredScratchSlot1Size)) {
        return ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY;
    }
    this->reservedPerThreadScratchSize[0] = std::max(this->reservedPerThreadScratchSize[0], requiredScratchSlot0Size);
    this->reservedPerThreadScratchSize[1] = std::max(this->reservedPerThreadScratchSize[1], requiredScratchSlot1Size);
    return ZE_RESULT_SUCCESS;
}

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t CommandListCoreFamilyImmediate<gfxCoreFamily>::estimatePerfCountersCommandsSize(Event *signalEvent, size_t &perfCountersCommandsSize) {
    perfCountersCommandsSize = 0;
    if (signalEvent == nullptr || signalEvent->getPerfCounterNode() == nullptr) {
        return ZE_RESULT_SUCCESS;
    }
    auto perfCounters = this->device->getNEODevice()->getPerformanceCounters();
    if (perfCounters == nullptr) {
        return ZE_RESULT_SUCCESS;
    }
    ze_result_t initializationResult = ZE_RESULT_SUCCESS;
    auto perfCountersCsr = this->getCsr(false, initializationResult);
    if (!perfCountersCsr) {
        return initializationResult;
    }
    auto commandBufferType = NEO::EngineHelpers::isCcs(perfCountersCsr->getOsContext().getEngineType())
                                 ? MetricsLibraryApi::GpuCommandBufferType::Compute
                                 : MetricsLibraryApi::GpuCommandBufferType::Render;
    perfCountersCommandsSize = perfCounters->getGpuCommandsSize(commandBufferType, true) +
                               perfCounters->getGpuCommandsSize(commandBufferType, false);
    return ZE_RESULT_SUCCESS;
}

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t CommandListCoreFamilyImmediate<gfxCoreFamily>::appendLaunchKernelNonUniform(
    ze_kernel_handle_t kernelHandle, const CmdListNonUniformLaunchArgs &launchArgs,
    ze_event_handle_t hSignalEvent, uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents, bool relaxedOrderingDispatch) {
    tryResetKernelWithAssertFlag();
    relaxedOrderingDispatch = isRelaxedOrderingDispatchAllowed(numWaitEvents, false);

    size_t perfCountersCommandsSize = 0;
    auto perfCountersStatus = estimatePerfCountersCommandsSize(hSignalEvent ? Event::fromHandle(hSignalEvent) : nullptr, perfCountersCommandsSize);
    if (perfCountersStatus != ZE_RESULT_SUCCESS) {
        return perfCountersStatus;
    }

    auto spaceCheckStatus = checkAvailableSpace(numWaitEvents, relaxedOrderingDispatch, commonImmediateCommandSize + perfCountersCommandsSize, false);
    if (spaceCheckStatus != ZE_RESULT_SUCCESS) {
        return spaceCheckStatus;
    }
    auto scratchReservationStatus = reserveScratchSpaceForKernel(kernelHandle, 0u, 0u);
    if (scratchReservationStatus != ZE_RESULT_SUCCESS) {
        return scratchReservationStatus;
    }

    auto ret = CommandListCoreFamily<gfxCoreFamily>::appendLaunchKernelNonUniform(kernelHandle, launchArgs,
                                                                                  hSignalEvent, numWaitEvents, phWaitEvents, relaxedOrderingDispatch);

    return flushImmediate(ret, true, hasStallingCmdsForRelaxedOrdering(numWaitEvents, relaxedOrderingDispatch), relaxedOrderingDispatch, NEO::AppendOperations::kernel, false, hSignalEvent, false, nullptr, nullptr);
}

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t CommandListCoreFamilyImmediate<gfxCoreFamily>::appendLaunchKernelIndirect(
    ze_kernel_handle_t kernelHandle, const ze_group_count_t &pDispatchArgumentsBuffer,
    ze_event_handle_t hSignalEvent, uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents, bool relaxedOrderingDispatch) {
    tryResetKernelWithAssertFlag();
    relaxedOrderingDispatch = isRelaxedOrderingDispatchAllowed(numWaitEvents, false);

    auto spaceCheckStatus = checkAvailableSpace(numWaitEvents, relaxedOrderingDispatch, commonImmediateCommandSize, false);
    if (spaceCheckStatus != ZE_RESULT_SUCCESS) {
        return spaceCheckStatus;
    }
    auto scratchReservationStatus = reserveScratchSpaceForKernel(kernelHandle, 0u, 0u);
    if (scratchReservationStatus != ZE_RESULT_SUCCESS) {
        return scratchReservationStatus;
    }

    auto ret = CommandListCoreFamily<gfxCoreFamily>::appendLaunchKernelIndirect(kernelHandle, pDispatchArgumentsBuffer,
                                                                                hSignalEvent, numWaitEvents, phWaitEvents, relaxedOrderingDispatch);

    return flushImmediate(ret, true, hasStallingCmdsForRelaxedOrdering(numWaitEvents, relaxedOrderingDispatch), relaxedOrderingDispatch, NEO::AppendOperations::kernel, false, hSignalEvent, false, nullptr, nullptr);
}

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t CommandListCoreFamilyImmediate<gfxCoreFamily>::appendLaunchMultipleKernelsIndirect(uint32_t numKernels,
                                                                                               const ze_kernel_handle_t *kernelHandles,
                                                                                               const uint32_t *pNumLaunchArguments,
                                                                                               const ze_group_count_t *pLaunchArgumentsBuffer,
                                                                                               ze_event_handle_t hEvent,
                                                                                               uint32_t numWaitEvents,
                                                                                               ze_event_handle_t *phWaitEvents, bool relaxedOrderingDispatch) {
    for (uint32_t kernelIndex = 0; kernelIndex < numKernels; kernelIndex++) {
        auto scratchReservationStatus = reserveScratchSpaceForKernel(kernelHandles[kernelIndex], 0u, 0u);
        if (scratchReservationStatus != ZE_RESULT_SUCCESS) {
            return scratchReservationStatus;
        }
    }
    return CommandListCoreFamily<gfxCoreFamily>::appendLaunchMultipleKernelsIndirect(numKernels, kernelHandles, pNumLaunchArguments, pLaunchArgumentsBuffer,
                                                                                     hEvent, numWaitEvents, phWaitEvents, relaxedOrderingDispatch);
}

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t CommandListCoreFamilyImmediate<gfxCoreFamily>::appendBarrier(ze_event_handle_t hSignalEvent, uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents,
                                                                         CmdListWaitEventParameters &waitEventsParameters, CmdListSignalEventParameters &signalEventParameters) {
    ze_result_t ret = checkAvailableSpace(numWaitEvents, false, commonImmediateCommandSize, false);
    if (ret != ZE_RESULT_SUCCESS) {
        return ret;
    }

    const auto copyOffloadQueue = this->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex];
    const bool dualStreamCopyOffload = isDualStreamCopyOffloadOperation(true) && copyOffloadQueue != nullptr;

    const auto mainTaskCount = this->cmdQImmediate->getTaskCount();
    const auto copyOffloadTaskCount = dualStreamCopyOffload ? copyOffloadQueue->getTaskCount() : 0;
    bool isStallingOperation = true;
    bool copyOffloadSynchronizationRequired = dualStreamCopyOffload;
    bool barrierWithoutDependencies = false;
    bool redundantBarrier = false;

    if (isInOrderExecutionEnabled()) {
        if (isSkippingInOrderBarrierAllowed(hSignalEvent, numWaitEvents, phWaitEvents, signalEventParameters.apiRequestForGraphExternal)) {
            this->setupEventParamsForInOrderBarrierSkip(hSignalEvent, signalEventParameters.apiRequestForGraphExternal);
            return ZE_RESULT_SUCCESS;
        }

        signalEventParameters.relaxedOrderingDispatch = waitEventsParameters.relaxedOrderingAllowed = isRelaxedOrderingDispatchAllowed(numWaitEvents, false);
        isStallingOperation = hasStallingCmdsForRelaxedOrdering(numWaitEvents, waitEventsParameters.relaxedOrderingAllowed);
    } else {
        const bool pendingCommands = this->commandContainer.getCommandStream()->getUsed() != this->cmdListCurrentStartOffset;
        barrierWithoutDependencies = !pendingCommands && numWaitEvents == 0 && !this->isCopyOnly(false) &&
                                     this->synchronizedDispatchMode == NEO::SynchronizedDispatchMode::disabled;
        if (barrierWithoutDependencies) {
            redundantBarrier = this->lastBarrierTaskCounts.matches(mainTaskCount, copyOffloadTaskCount);
            const auto copyOffloadTaskCountNotSynchronizedWithMainQueue = redundantBarrier ? 0 : copyOffloadTaskCount;
            auto signalEvent = Event::fromHandle(hSignalEvent);
            const auto isPriorWorkCompleted = [&]() {
                return this->lastHostSynchronizeTaskCounts.matches(mainTaskCount, copyOffloadTaskCount) ||
                       this->areTaskCountsReady(mainTaskCount, copyOffloadTaskCountNotSynchronizedWithMainQueue) ||
                       (redundantBarrier && (!this->dcFlushSupport || this->getCsr(false)->peekHostObservedCompletedTaskCount() >= this->lastBarrierDependencyTaskCounts.main.load()) &&
                        this->areTaskCountsReady(this->lastBarrierDependencyTaskCounts) && this->waitForPreviousBarrierCompletion(mainTaskCount, copyOffloadTaskCount));
            };
            if (signalEvent && (redundantBarrier || !this->dcFlushSupport || this->getCsr(false)->peekHostObservedCompletedTaskCount() >= mainTaskCount) && !signalEvent->isEventTimestampFlagSet() &&
                !signalEvent->isSignalWithUserInterrupt() && !signalEvent->isCounterBased() && !Event::isAggregatedEvent(signalEvent) &&
                isPriorWorkCompleted()) {
                return signalEvent->hostSignal(false);
            }
            if (redundantBarrier) {
                if (!signalEvent) {
                    return ZE_RESULT_SUCCESS;
                }
                copyOffloadSynchronizationRequired = false;
            }
        }
    }

    const bool requireTaskCountUpdate = barrierWithoutDependencies && this->dcFlushSupport && hSignalEvent != nullptr;
    if (!isInOrderExecutionEnabled() && copyOffloadSynchronizationRequired) {
        ret = appendBarrierWithCopyOffloadSynchronization(hSignalEvent, numWaitEvents, phWaitEvents, waitEventsParameters, isStallingOperation);
    } else {
        if (waitEventsParameters.relaxedOrderingAllowed) {
            ret = checkAvailableSpace(numWaitEvents, true, commonImmediateCommandSize, false);
            if (ret != ZE_RESULT_SUCCESS) {
                return ret;
            }
        }

        ret = CommandListCoreFamily<gfxCoreFamily>::appendBarrier(hSignalEvent, numWaitEvents, phWaitEvents, waitEventsParameters, signalEventParameters);

        this->dependenciesPresent = true;
        ret = flushImmediate(ret, true, isStallingOperation, waitEventsParameters.relaxedOrderingAllowed, NEO::AppendOperations::nonKernel, false, hSignalEvent, requireTaskCountUpdate, nullptr, nullptr);
    }
    if (ret == ZE_RESULT_SUCCESS && !isInOrderExecutionEnabled()) {
        const bool barrierCompletionVisibleOnHost = !this->dcFlushSupport || requireTaskCountUpdate;
        if (!barrierWithoutDependencies || !barrierCompletionVisibleOnHost) {
            this->lastBarrierDependencyTaskCounts.invalidate();
        } else if (!redundantBarrier) {
            this->lastBarrierDependencyTaskCounts.store(mainTaskCount, copyOffloadTaskCount);
        }
        this->lastBarrierTaskCounts.store(this->cmdQImmediate->getTaskCount(),
                                          dualStreamCopyOffload ? copyOffloadQueue->getTaskCount() : 0);
    }
    return ret;
}

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t CommandListCoreFamilyImmediate<gfxCoreFamily>::appendBarrierWithCopyOffloadSynchronization(ze_event_handle_t hSignalEvent, uint32_t numWaitEvents,
                                                                                                       ze_event_handle_t *phWaitEvents, CmdListWaitEventParameters &waitEventsParameters, bool isStallingOperation) {
    if (auto status = this->ensureDualStreamCsrInitialized(true); status != ZE_RESULT_SUCCESS) {
        return status;
    }

    auto copyOffloadQueue = this->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex];
    auto copyOffloadCsr = copyOffloadQueue->getCsr();
    const auto copyOffloadTaskCount = copyOffloadQueue->getTaskCount();

    if (copyOffloadTaskCount > 0) {
        this->programCrossEngineTaskCountWait(copyOffloadCsr, copyOffloadTaskCount);
    }

    CmdListSignalEventParameters signalEventParameters{
        .relaxedOrderingDispatch = false};
    auto ret = CommandListCoreFamily<gfxCoreFamily>::appendBarrier(hSignalEvent, numWaitEvents, phWaitEvents, waitEventsParameters, signalEventParameters);

    this->dependenciesPresent = true;
    ret = flushImmediate(ret, true, isStallingOperation, waitEventsParameters.relaxedOrderingAllowed, NEO::AppendOperations::nonKernel, false, nullptr, true, nullptr, nullptr);

    this->csrReassignmentSuspended = true;
    auto spaceCheckStatus = checkAvailableSpace(numWaitEvents, false, commonImmediateCommandSize, false);
    this->csrReassignmentSuspended = false;
    if (spaceCheckStatus != ZE_RESULT_SUCCESS) {
        return spaceCheckStatus;
    }

    auto csr = getCsr(false);
    auto taskCount = this->cmdQImmediate->getTaskCount();

    if (taskCount > 0) {
        this->programCrossEngineTaskCountWait(csr, taskCount);
    }

    this->dependenciesPresent = true;
    return flushImmediate(ret, true, isStallingOperation, waitEventsParameters.relaxedOrderingAllowed, NEO::AppendOperations::nonKernel, true, hSignalEvent, false, nullptr, nullptr);
}

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t CommandListCoreFamilyImmediate<gfxCoreFamily>::appendMemoryCopy(
    void *dstptr,
    const void *srcptr,
    size_t size,
    ze_event_handle_t hSignalEvent,
    uint32_t numWaitEvents,
    ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams) {
    auto immediateInitStatus = this->ensureImmediateResourcesInitialized();
    if (immediateInitStatus != ZE_RESULT_SUCCESS) {
        return immediateInitStatus;
    }

    CopyOffloadQueueSelectionScope copyOffloadQueueSelectionScope(*this, dstptr, size, memoryCopyParams.dstAllocInfo.explicitAlloc);

    memoryCopyParams.relaxedOrderingDispatch |= isRelaxedOrderingDispatchAllowed(numWaitEvents, isCopyOffloadEnabled());
    bool copyOffloadFlush = false;

    auto estimatedSize = commonImmediateCommandSize;
    if (isCopyOnly(true)) {
        auto &rootDeviceEnvironment = this->device->getNEODevice()->getRootDeviceEnvironment();
        auto maxBlitWidth = NEO::BlitCommandsHelper<GfxFamily>::getMaxBlitWidth(rootDeviceEnvironment);
        auto nBlits = size / (maxBlitWidth * NEO::BlitCommandsHelper<GfxFamily>::getMaxBlitHeightForCopy(rootDeviceEnvironment, true, true, this->areBlitQueueSwitchPointsPossible(), maxBlitWidth));
        estimatedSize += estimateCopyBlitCommandsSize(nBlits, sizeof(typename GfxFamily::XY_COPY_BLT), true);
    }
    auto spaceCheckStatus = checkAvailableSpace(numWaitEvents, memoryCopyParams.relaxedOrderingDispatch, estimatedSize, false, true);
    if (spaceCheckStatus != ZE_RESULT_SUCCESS) {
        return spaceCheckStatus;
    }

    bool hasStallingCmds = hasStallingCmdsForRelaxedOrdering(numWaitEvents, memoryCopyParams.relaxedOrderingDispatch);

    ze_result_t ret;

    const bool hasExplicitAllocs = memoryCopyParams.hasExplicitAllocs();

    CpuMemCopyInfo cpuMemCopyInfo(dstptr, const_cast<void *>(srcptr), size);
    if (!hasExplicitAllocs) {
        this->obtainAllocData(cpuMemCopyInfo, isCopyOffloadEnabled(), copyOffloadQueueSelectionScope.getDstSvmAlloc());
        if (this->isRemoteReadDenied(cpuMemCopyInfo.srcAllocInfo.svmAlloc)) [[unlikely]] {
            return ZE_RESULT_ERROR_INVALID_ARGUMENT;
        }
        if (preferCopyThroughLockedPtr(cpuMemCopyInfo, hSignalEvent, numWaitEvents, phWaitEvents)) {
            ret = performCpuMemcpy(cpuMemCopyInfo, hSignalEvent, numWaitEvents, phWaitEvents);
            if (ret == ZE_RESULT_SUCCESS || ret == ZE_RESULT_ERROR_DEVICE_LOST) {
                return ret;
            }
        }
    }

    this->addToMappedEventList(Event::fromHandle(hSignalEvent));

    if (!hasExplicitAllocs && this->isValidForStagingTransfer(cpuMemCopyInfo, numWaitEvents)) {
        return this->appendStagingMemoryCopy(cpuMemCopyInfo, hSignalEvent, memoryCopyParams);
    }

    NEO::TransferDirection direction;
    auto isSplitNeeded = !hasExplicitAllocs && this->isAppendSplitNeeded(dstptr, srcptr, size, direction);
    if (isSplitNeeded) {
        if (auto status = this->ensureDualStreamCsrInitialized(this->isCopyOffloadEnabled()); status != ZE_RESULT_SUCCESS) {
            return status;
        }
        this->setupFlagsForBcsSplit(memoryCopyParams, hasStallingCmds, copyOffloadFlush, srcptr, dstptr, size, size);

        auto splitCall = [&](CommandListCoreFamily<gfxCoreFamily> *subCmdList, const BcsSplitParams::CopyParams &copyParams, size_t sizeParam, ze_event_handle_t hSignalEventParam, uint64_t aggregatedEventIncValue) {
            memoryCopyParams.forceAggregatedEventIncValue = aggregatedEventIncValue;
            auto &params = std::get<BcsSplitParams::MemCopy>(copyParams);
            return subCmdList->CommandListCoreFamily<gfxCoreFamily>::appendMemoryCopy(params.dst, params.src, sizeParam, hSignalEventParam, 0u, nullptr, memoryCopyParams, &cpuMemCopyInfo.dstAllocInfo, &cpuMemCopyInfo.srcAllocInfo);
        };

        BcsSplitParams::CopyParams copyParams = BcsSplitParams::MemCopy{dstptr, srcptr};
        ret = this->device->bcsSplit->template appendImmediateSplitCall<gfxCoreFamily>(this, copyParams, size, hSignalEvent, numWaitEvents, phWaitEvents, true, memoryCopyParams.relaxedOrderingDispatch, direction, estimatedSize, splitCall);

    } else {
        ret = CommandListCoreFamily<gfxCoreFamily>::appendMemoryCopy(dstptr, srcptr, size, hSignalEvent,
                                                                     numWaitEvents, phWaitEvents, memoryCopyParams,
                                                                     hasExplicitAllocs ? &memoryCopyParams.dstAllocInfo : &cpuMemCopyInfo.dstAllocInfo,
                                                                     hasExplicitAllocs ? &memoryCopyParams.srcAllocInfo : &cpuMemCopyInfo.srcAllocInfo);
    }

    copyOffloadFlush |= memoryCopyParams.copyOffloadAllowed;

    return flushImmediate(ret, true, hasStallingCmds, memoryCopyParams.relaxedOrderingDispatch, NEO::AppendOperations::kernel, copyOffloadFlush, hSignalEvent, memoryCopyParams.taskCountUpdateRequired, nullptr, nullptr);
}

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t CommandListCoreFamilyImmediate<gfxCoreFamily>::appendMemoryCopyRegion(
    void *dstPtr,
    const ze_copy_region_t *dstRegion,
    uint32_t dstPitch,
    uint32_t dstSlicePitch,
    const void *srcPtr,
    const ze_copy_region_t *srcRegion,
    uint32_t srcPitch,
    uint32_t srcSlicePitch,
    ze_event_handle_t hSignalEvent,
    uint32_t numWaitEvents,
    ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams) {
    auto immediateInitStatus = this->ensureImmediateResourcesInitialized();
    if (immediateInitStatus != ZE_RESULT_SUCCESS) {
        return immediateInitStatus;
    }

    CopyOffloadQueueSelectionScope copyOffloadQueueSelectionScope(*this, dstPtr, this->getTotalSizeForCopyRegion(dstRegion, dstPitch, dstSlicePitch), nullptr);

    memoryCopyParams.relaxedOrderingDispatch |= isRelaxedOrderingDispatchAllowed(numWaitEvents, isCopyOffloadEnabled());

    auto estimatedSize = commonImmediateCommandSize;
    if (isCopyOnly(true)) {
        auto &rootDeviceEnvironment = this->device->getNEODevice()->getRootDeviceEnvironment();
        auto xBlits = static_cast<size_t>(std::ceil(srcRegion->width / static_cast<double>(BlitterConstants::maxBlitWidth)));
        auto maxBlitHeight = NEO::BlitCommandsHelper<GfxFamily>::getMaxBlitHeightForCopy(rootDeviceEnvironment, true, true, this->areBlitQueueSwitchPointsPossible(), std::min<uint64_t>(srcRegion->width, BlitterConstants::maxBlitWidth));
        auto yBlits = static_cast<size_t>(std::ceil(srcRegion->height / static_cast<double>(maxBlitHeight)));
        auto zBlits = static_cast<size_t>(std::max(srcRegion->depth, 1u));
        auto nBlits = xBlits * yBlits * zBlits;
        estimatedSize += estimateCopyBlitCommandsSize(nBlits, sizeof(typename GfxFamily::XY_COPY_BLT), true);
    }
    auto spaceCheckStatus = checkAvailableSpace(numWaitEvents, memoryCopyParams.relaxedOrderingDispatch, estimatedSize, false, true);
    if (spaceCheckStatus != ZE_RESULT_SUCCESS) {
        return spaceCheckStatus;
    }

    bool hasStallingCmds = hasStallingCmdsForRelaxedOrdering(numWaitEvents, memoryCopyParams.relaxedOrderingDispatch);
    bool copyOffloadFlush = false;

    ze_result_t ret;

    NEO::TransferDirection direction;
    auto isSplitNeeded = this->isAppendSplitNeeded(dstPtr, srcPtr, this->getTotalSizeForCopyRegion(dstRegion, dstPitch, dstSlicePitch), direction);
    if (isSplitNeeded) {
        if (auto status = this->ensureDualStreamCsrInitialized(this->isCopyOffloadEnabled()); status != ZE_RESULT_SUCCESS) {
            return status;
        }
        this->setupFlagsForBcsSplit(memoryCopyParams, hasStallingCmds, copyOffloadFlush, srcPtr, dstPtr,
                                    this->getTotalSizeForCopyRegion(srcRegion, srcPitch, srcSlicePitch),
                                    this->getTotalSizeForCopyRegion(dstRegion, dstPitch, dstSlicePitch));

        auto splitCall = [&](CommandListCoreFamily<gfxCoreFamily> *subCmdList, const BcsSplitParams::CopyParams &copyParams, size_t sizeParam, ze_event_handle_t hSignalEventParam, uint64_t aggregatedEventIncValue) {
            auto &params = std::get<BcsSplitParams::RegionCopy>(copyParams);

            ze_copy_region_t dstRegionLocal = {};
            ze_copy_region_t srcRegionLocal = {};
            memcpy(&dstRegionLocal, dstRegion, sizeof(ze_copy_region_t));
            memcpy(&srcRegionLocal, srcRegion, sizeof(ze_copy_region_t));
            dstRegionLocal.originX = params.dst;
            dstRegionLocal.width = static_cast<uint32_t>(sizeParam);
            srcRegionLocal.originX = params.src;
            srcRegionLocal.width = static_cast<uint32_t>(sizeParam);
            memoryCopyParams.forceAggregatedEventIncValue = aggregatedEventIncValue;
            return subCmdList->CommandListCoreFamily<gfxCoreFamily>::appendMemoryCopyRegion(dstPtr, &dstRegionLocal, dstPitch, dstSlicePitch,
                                                                                            srcPtr, &srcRegionLocal, srcPitch, srcSlicePitch,
                                                                                            hSignalEventParam, 0u, nullptr, memoryCopyParams);
        };

        BcsSplitParams::CopyParams copyParams = BcsSplitParams::RegionCopy{dstRegion->originX, srcRegion->originX};
        ret = this->device->bcsSplit->template appendImmediateSplitCall<gfxCoreFamily>(this, copyParams, dstRegion->width, hSignalEvent, numWaitEvents, phWaitEvents, true, memoryCopyParams.relaxedOrderingDispatch, direction, estimatedSize, splitCall);
    } else {
        ret = CommandListCoreFamily<gfxCoreFamily>::appendMemoryCopyRegion(dstPtr, dstRegion, dstPitch, dstSlicePitch,
                                                                           srcPtr, srcRegion, srcPitch, srcSlicePitch,
                                                                           hSignalEvent, numWaitEvents, phWaitEvents, memoryCopyParams);
    }

    copyOffloadFlush |= memoryCopyParams.copyOffloadAllowed;

    return flushImmediate(ret, true, hasStallingCmds, memoryCopyParams.relaxedOrderingDispatch, NEO::AppendOperations::kernel, copyOffloadFlush, hSignalEvent, memoryCopyParams.taskCountUpdateRequired, nullptr, nullptr);
}

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t CommandListCoreFamilyImmediate<gfxCoreFamily>::appendMemoryFill(void *ptr, const void *pattern,
                                                                            size_t patternSize, size_t size,
                                                                            ze_event_handle_t hSignalEvent,
                                                                            uint32_t numWaitEvents,
                                                                            ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams) {
    auto immediateInitStatus = this->ensureImmediateResourcesInitialized();
    if (immediateInitStatus != ZE_RESULT_SUCCESS) {
        return immediateInitStatus;
    }

    memoryCopyParams.relaxedOrderingDispatch = isRelaxedOrderingDispatchAllowed(numWaitEvents, false);

    auto estimatedSize = commonImmediateCommandSize;
    if (isCopyOnly(true) && patternSize != 0 && patternSize <= this->maxFillPatternSizeForCopyEngine) {
        auto &rootDeviceEnvironment = this->device->getNEODevice()->getRootDeviceEnvironment();
        auto nBlits = NEO::BlitCommandsHelper<GfxFamily>::getNumberOfBlitsForColorFill({size, 1, 1}, patternSize, rootDeviceEnvironment, true, this->areBlitQueueSwitchPointsPossible());
        estimatedSize += estimateCopyBlitCommandsSize(nBlits, sizeof(typename GfxFamily::XY_COLOR_BLT), false);
    }
    auto spaceCheckStatus = checkAvailableSpace(numWaitEvents, memoryCopyParams.relaxedOrderingDispatch, estimatedSize, false, true);
    if (spaceCheckStatus != ZE_RESULT_SUCCESS) {
        return spaceCheckStatus;
    }

    auto ret = CommandListCoreFamily<gfxCoreFamily>::appendMemoryFill(ptr, pattern, patternSize, size, hSignalEvent, numWaitEvents, phWaitEvents, memoryCopyParams);

    return flushImmediate(ret, true, hasStallingCmdsForRelaxedOrdering(numWaitEvents, memoryCopyParams.relaxedOrderingDispatch), memoryCopyParams.relaxedOrderingDispatch,
                          NEO::AppendOperations::kernel, memoryCopyParams.copyOffloadAllowed, hSignalEvent, false, nullptr, nullptr);
}

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t CommandListCoreFamilyImmediate<gfxCoreFamily>::appendSignalEvent(ze_event_handle_t hSignalEvent, CmdListSignalEventParameters &signalEventParameters) {
    ze_result_t ret = ZE_RESULT_SUCCESS;
    auto signalEvent = Event::fromHandle(hSignalEvent);

    if (signalEvent->isCounterBased()) {
        CmdListWaitEventParameters waitEventsParameters = {
            .outWaitCmds = nullptr,
            .relaxedOrderingAllowed = signalEventParameters.relaxedOrderingDispatch,
            .trackDependencies = true,
            .waitForImplicitInOrderDependency = true,
            .skipAddingWaitEventsToResidency = false,
            .dualStreamCopyOffloadOperation = false,
        };
        return appendBarrier(hSignalEvent, 0, nullptr, waitEventsParameters, signalEventParameters);
    }

    signalEventParameters.relaxedOrderingDispatch = isRelaxedOrderingDispatchAllowed(0, false);

    ret = checkAvailableSpace(0, false, commonImmediateCommandSize, false);
    if (ret != ZE_RESULT_SUCCESS) {
        return ret;
    }
    ret = CommandListCoreFamily<gfxCoreFamily>::appendSignalEvent(hSignalEvent, signalEventParameters);
    return flushImmediate(ret, true, true, signalEventParameters.relaxedOrderingDispatch, NEO::AppendOperations::nonKernel, false, hSignalEvent, false, nullptr, nullptr);
}

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t CommandListCoreFamilyImmediate<gfxCoreFamily>::appendEventReset(ze_event_handle_t hSignalEvent) {
    ze_result_t ret = ZE_RESULT_SUCCESS;

    auto spaceCheckStatus = checkAvailableSpace(0, false, commonImmediateCommandSize, false);
    if (spaceCheckStatus != ZE_RESULT_SUCCESS) {
        return spaceCheckStatus;
    }
    ret = CommandListCoreFamily<gfxCoreFamily>::appendEventReset(hSignalEvent);
    return flushImmediate(ret, true, true, false, NEO::AppendOperations::nonKernel, false, hSignalEvent, false, nullptr, nullptr);
}

template <GFXCORE_FAMILY gfxCoreFamily>
template <typename AppendMetricCommandsFunctionT>
ze_result_t CommandListCoreFamilyImmediate<gfxCoreFamily>::appendMetricCommandsAndFlush(AppendMetricCommandsFunctionT &&appendMetricCommands, ze_event_handle_t hSignalEvent,
                                                                                        uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents) {
    auto ret = this->checkAvailableSpace(numWaitEvents, false, commonImmediateCommandSize, false);
    if (ret != ZE_RESULT_SUCCESS) {
        return ret;
    }
    if (this->isInOrderExecutionEnabled()) {
        bool inOrderDependenciesSent = false;
        this->handleInOrderImplicitDependencies(false, false, inOrderDependenciesSent);
    }
    CmdListWaitEventParameters waitEventsParameters{
        .outWaitCmds = nullptr,
        .relaxedOrderingAllowed = false,
        .trackDependencies = true,
        .waitForImplicitInOrderDependency = false,
        .skipAddingWaitEventsToResidency = false,
        .dualStreamCopyOffloadOperation = false,
        .apiRequest = false};
    ret = CommandListCoreFamily<gfxCoreFamily>::appendWaitOnEvents(numWaitEvents, phWaitEvents, waitEventsParameters);
    if (numWaitEvents > 0) {
        this->dependenciesPresent = true;
    }
    if (ret == ZE_RESULT_SUCCESS) {
        ret = appendMetricCommands();
    }
    if (ret != ZE_RESULT_SUCCESS) {
        auto commandStream = this->commandContainer.getCommandStream();
        commandStream->reclaimSpace(commandStream->getUsed() - this->cmdListCurrentStartOffset);
        return ret;
    }
    if (this->isInOrderExecutionEnabled()) {
        this->appendSignalInOrderDependencyCounter(nullptr, false, true, false, false);
        CmdListHandleInOrderDependencyParams inOrderDependencyParams{
            .nonWalkerInOrderCmdsChaining = false,
            .copyOffloadOperation = false,
            .apiRequiredExternalGraphEvent = false};
        this->handleInOrderDependencyCounter(nullptr, inOrderDependencyParams);
    }
    if (hSignalEvent) {
        CmdListSignalEventParameters signalEventParameters = {
            .relaxedOrderingDispatch = false,
        };
        if (Event::fromHandle(hSignalEvent)->isCounterBased()) {
            waitEventsParameters.waitForImplicitInOrderDependency = true;
            ret = CommandListCoreFamily<gfxCoreFamily>::appendBarrier(hSignalEvent, 0, nullptr, waitEventsParameters, signalEventParameters);
        } else {
            ret = CommandListCoreFamily<gfxCoreFamily>::appendSignalEvent(hSignalEvent, signalEventParameters);
        }
    }
    return flushImmediate(ret, true, true, false, NEO::AppendOperations::nonKernel, false, hSignalEvent, false, nullptr, nullptr);
}

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t CommandListCoreFamilyImmediate<gfxCoreFamily>::appendMetricMemoryBarrier() {
    return this->appendMetricCommandsAndFlush([&]() { return CommandListCoreFamily<gfxCoreFamily>::appendMetricMemoryBarrier(); }, nullptr, 0, nullptr);
}

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t CommandListCoreFamilyImmediate<gfxCoreFamily>::appendMetricStreamerMarker(zet_metric_streamer_handle_t hMetricStreamer, uint32_t value) {
    return this->appendMetricCommandsAndFlush([&]() { return CommandListCoreFamily<gfxCoreFamily>::appendMetricStreamerMarker(hMetricStreamer, value); }, nullptr, 0, nullptr);
}

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t CommandListCoreFamilyImmediate<gfxCoreFamily>::appendMetricMarker(zet_metric_group_handle_t hMetricGroup, uint32_t value) {
    return this->appendMetricCommandsAndFlush([&]() { return CommandListCoreFamily<gfxCoreFamily>::appendMetricMarker(hMetricGroup, value); }, nullptr, 0, nullptr);
}

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t CommandListCoreFamilyImmediate<gfxCoreFamily>::appendMetricQueryBegin(zet_metric_query_handle_t hMetricQuery) {
    auto metricActivationStatus = this->device->activateMetricGroups();
    if (metricActivationStatus != ZE_RESULT_SUCCESS) {
        return metricActivationStatus;
    }
    return this->appendMetricCommandsAndFlush([&]() { return CommandListCoreFamily<gfxCoreFamily>::appendMetricQueryBegin(hMetricQuery); }, nullptr, 0, nullptr);
}

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t CommandListCoreFamilyImmediate<gfxCoreFamily>::appendMetricQueryEnd(zet_metric_query_handle_t hMetricQuery, ze_event_handle_t hSignalEvent,
                                                                                uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents) {
    if (hSignalEvent != nullptr && Event::fromHandle(hSignalEvent)->isCounterBasedExplicitlyEnabled()) {
        return ZE_RESULT_ERROR_INVALID_SYNCHRONIZATION_OBJECT;
    }
    return this->appendMetricCommandsAndFlush([&]() { return CommandListCoreFamily<gfxCoreFamily>::appendMetricQueryEnd(hMetricQuery, nullptr, 0, nullptr); }, hSignalEvent, numWaitEvents, phWaitEvents);
}

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t CommandListCoreFamilyImmediate<gfxCoreFamily>::appendPageFaultCopy(NEO::GraphicsAllocation *dstAllocation,
                                                                               NEO::GraphicsAllocation *srcAllocation,
                                                                               size_t size, bool flushHost, size_t offset) {
    auto estimatedSize = commonImmediateCommandSize;
    if (isCopyOnly(false)) {
        auto &rootDeviceEnvironment = this->device->getNEODevice()->getRootDeviceEnvironment();
        auto isSystemMemoryPoolUsed = NEO::MemoryPoolHelper::isSystemMemoryPool(dstAllocation->getMemoryPool(), srcAllocation->getMemoryPool());
        auto writeSplitCandidate = this->isWriteSplitCandidate(dstAllocation, nullptr, false);
        auto nBlits = NEO::BlitCommandsHelper<GfxFamily>::getNumberOfBlitsForCopyPerRow({size, 1, 1}, rootDeviceEnvironment, isSystemMemoryPoolUsed, writeSplitCandidate, this->areBlitQueueSwitchPointsPossible());
        estimatedSize += estimateCopyBlitCommandsSize(nBlits, sizeof(typename GfxFamily::XY_COPY_BLT), writeSplitCandidate);
    }
    auto spaceCheckStatus = checkAvailableSpace(0, false, estimatedSize, false);
    if (spaceCheckStatus != ZE_RESULT_SUCCESS) {
        return spaceCheckStatus;
    }

    ze_result_t ret;

    NEO::TransferDirection direction;
    auto isSplitNeeded = this->isAppendSplitNeeded(!NEO::MemoryPoolHelper::isSystemMemoryPool(dstAllocation->getMemoryPool()), !NEO::MemoryPoolHelper::isSystemMemoryPool(srcAllocation->getMemoryPool()), size, direction, false, false);

    CmdListMemoryCopyParams bcsSplitMemoryCopyParams{};

    if (isSplitNeeded) {
        auto dstAddress = reinterpret_cast<void *>(dstAllocation->getGpuAddress() + offset);
        auto srcAddress = reinterpret_cast<const void *>(srcAllocation->getGpuAddress() + offset);
        bool hasStallingCmds = false;
        bool copyOffloadFlush = false;

        this->setupFlagsForBcsSplit(bcsSplitMemoryCopyParams, hasStallingCmds, copyOffloadFlush, srcAddress, dstAddress, size, size);

        auto splitCall = [&](CommandListCoreFamily<gfxCoreFamily> *subCmdList, const BcsSplitParams::CopyParams &copyParams, size_t sizeParam, ze_event_handle_t hSignalEventParam, uint64_t aggregatedEventIncValue) {
            bcsSplitMemoryCopyParams.forceAggregatedEventIncValue = aggregatedEventIncValue;
            auto &params = std::get<BcsSplitParams::MemCopy>(copyParams);
            return subCmdList->CommandListCoreFamily<gfxCoreFamily>::appendMemoryCopy(params.dst, params.src, sizeParam, hSignalEventParam, 0u, nullptr, bcsSplitMemoryCopyParams);
        };

        BcsSplitParams::CopyParams copyParams = BcsSplitParams::MemCopy{dstAddress, srcAddress};
        ret = this->device->bcsSplit->template appendImmediateSplitCall<gfxCoreFamily>(this, copyParams, size, nullptr, 0u, nullptr, false, bcsSplitMemoryCopyParams.relaxedOrderingDispatch, direction, estimatedSize, splitCall);
    } else {
        ret = CommandListCoreFamily<gfxCoreFamily>::appendPageFaultCopy(dstAllocation, srcAllocation, size, flushHost, offset);
    }
    return flushImmediate(ret, false, false, bcsSplitMemoryCopyParams.relaxedOrderingDispatch, NEO::AppendOperations::kernel, false, nullptr, isSplitNeeded, nullptr, nullptr);
}

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t CommandListCoreFamilyImmediate<gfxCoreFamily>::appendWaitOnEvents(uint32_t numEvents, ze_event_handle_t *phWaitEvents, CmdListWaitEventParameters &waitEventParams) {
    bool allSignaled = true;
    for (auto i = 0u; i < numEvents; i++) {
        allSignaled &= (!this->dcFlushSupport && Event::fromHandle(phWaitEvents[i])->isAlreadyCompleted());
    }
    if (allSignaled) {
        return ZE_RESULT_SUCCESS;
    }

    auto spaceCheckStatus = checkAvailableSpace(numEvents, false, commonImmediateCommandSize, false);
    if (spaceCheckStatus != ZE_RESULT_SUCCESS) {
        return spaceCheckStatus;
    }

    auto ret = CommandListCoreFamily<gfxCoreFamily>::appendWaitOnEvents(numEvents, phWaitEvents, waitEventParams);
    this->dependenciesPresent = true;

    return flushImmediate(ret, true, true, false, NEO::AppendOperations::nonKernel, false, nullptr, false, nullptr, nullptr);
}

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t CommandListCoreFamilyImmediate<gfxCoreFamily>::appendWriteGlobalTimestamp(
    uint64_t *dstptr, ze_event_handle_t hSignalEvent,
    uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents,
    CmdListWaitEventParameters &waitEventParams) {
    auto spaceCheckStatus = checkAvailableSpace(numWaitEvents, false, commonImmediateCommandSize, false);
    if (spaceCheckStatus != ZE_RESULT_SUCCESS) {
        return spaceCheckStatus;
    }

    auto ret = CommandListCoreFamily<gfxCoreFamily>::appendWriteGlobalTimestamp(dstptr, hSignalEvent, numWaitEvents, phWaitEvents, waitEventParams);

    return flushImmediate(ret, true, true, false, NEO::AppendOperations::nonKernel, false, hSignalEvent, false, nullptr, nullptr);
}

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t CommandListCoreFamilyImmediate<gfxCoreFamily>::appendQueryKernelTimestamps(
    uint32_t numEvents, ze_event_handle_t *phEvents, void *dstptr,
    const size_t *pOffsets, ze_event_handle_t hSignalEvent,
    uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents,
    CmdListWaitEventParameters &waitEventsParameters) {
    bool relaxedOrderingDispatch = isRelaxedOrderingDispatchAllowed(numWaitEvents, false);
    waitEventsParameters.relaxedOrderingAllowed = relaxedOrderingDispatch;

    const bool copyEngineCommandsUsed = this->isCopyOnly(false);
    auto commandSize = commonImmediateCommandSize;
    auto numEventsToWait = numWaitEvents;
    if (copyEngineCommandsUsed) {
        commandSize += this->getQueryKernelTimestampsBlitCommandsSize(numEvents);
        numEventsToWait += numEvents;
    }

    auto spaceCheckStatus = checkAvailableSpace(numEventsToWait, relaxedOrderingDispatch, commandSize, false);
    if (spaceCheckStatus != ZE_RESULT_SUCCESS) {
        return spaceCheckStatus;
    }

    auto ret = CommandListCoreFamily<gfxCoreFamily>::appendQueryKernelTimestamps(numEvents, phEvents, dstptr, pOffsets, hSignalEvent,
                                                                                 numWaitEvents, phWaitEvents, waitEventsParameters);
    if (ret != ZE_RESULT_SUCCESS) {
        return ret;
    }

    const auto appendOperation = (numEvents > 0 && !copyEngineCommandsUsed) ? NEO::AppendOperations::kernel : NEO::AppendOperations::nonKernel;
    return flushImmediate(ret, true, true, relaxedOrderingDispatch, appendOperation, false, hSignalEvent, false, nullptr, nullptr);
}

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t CommandListCoreFamilyImmediate<gfxCoreFamily>::appendMemoryCopyFromContext(
    void *dstptr, ze_context_handle_t hContextSrc, const void *srcptr,
    size_t size, ze_event_handle_t hSignalEvent, uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams) {
    return CommandListCoreFamilyImmediate<gfxCoreFamily>::appendMemoryCopy(dstptr, srcptr, size, hSignalEvent, numWaitEvents, phWaitEvents, memoryCopyParams);
}

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t CommandListCoreFamilyImmediate<gfxCoreFamily>::appendImageCopy(
    ze_image_handle_t dst, ze_image_handle_t src,
    ze_event_handle_t hSignalEvent,
    uint32_t numWaitEvents,
    ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams) {
    return CommandListCoreFamilyImmediate<gfxCoreFamily>::appendImageCopyRegion(dst, src, nullptr, nullptr, hSignalEvent,
                                                                                numWaitEvents, phWaitEvents, memoryCopyParams);
}

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t CommandListCoreFamilyImmediate<gfxCoreFamily>::appendImageCopyRegion(ze_image_handle_t hDstImage,
                                                                                 ze_image_handle_t hSrcImage,
                                                                                 const ze_image_region_t *pDstRegion,
                                                                                 const ze_image_region_t *pSrcRegion,
                                                                                 ze_event_handle_t hSignalEvent,
                                                                                 uint32_t numWaitEvents,
                                                                                 ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams) {
    memoryCopyParams.relaxedOrderingDispatch = isRelaxedOrderingDispatchAllowed(numWaitEvents, false);

    auto spaceCheckStatus = checkAvailableSpace(numWaitEvents, memoryCopyParams.relaxedOrderingDispatch, estimateCommandSizeForImageToImageCopyBlit(hDstImage, hSrcImage, pDstRegion, pSrcRegion), false, true);
    if (spaceCheckStatus != ZE_RESULT_SUCCESS) {
        return spaceCheckStatus;
    }

    auto ret = CommandListCoreFamily<gfxCoreFamily>::appendImageCopyRegion(hDstImage, hSrcImage, pDstRegion, pSrcRegion, hSignalEvent,
                                                                           numWaitEvents, phWaitEvents, memoryCopyParams);

    return flushImmediate(ret, true, hasStallingCmdsForRelaxedOrdering(numWaitEvents, memoryCopyParams.relaxedOrderingDispatch), memoryCopyParams.relaxedOrderingDispatch, NEO::AppendOperations::kernel,
                          memoryCopyParams.copyOffloadAllowed, hSignalEvent, false, nullptr, nullptr);
}

template <GFXCORE_FAMILY gfxCoreFamily>
bool CommandListCoreFamilyImmediate<gfxCoreFamily>::tryAppendStagingImageTransfer(
    ze_image_handle_t hImage,
    const void *ptr,
    const ze_image_region_t *&pRegion,
    ze_image_region_t &tmpRegion,
    uint32_t rowPitch,
    uint64_t slicePitch,
    bool isRead,
    uint32_t numWaitEvents,
    ze_event_handle_t hSignalEvent,
    CmdListMemoryCopyParams &memoryCopyParams,
    ze_result_t &result) {
    auto image = Image::fromHandle(hImage);
    if (pRegion == nullptr) {
        tmpRegion = getRegionFromImageDesc(image->getImageDesc());
        pRegion = &tmpRegion;
    }
    const auto &imgInfo = image->getImageInfo();
    if (isRegionOutsideBufferImage(*pRegion, imgInfo)) {
        result = ZE_RESULT_ERROR_INVALID_ARGUMENT;
        return true;
    }

    uint32_t resolvedRowPitch = rowPitch;
    uint64_t resolvedSlicePitch = slicePitch;
    uint64_t totalSize = 0;
    this->resolveImagePitchesAndBufferSize(image, pRegion, resolvedRowPitch, resolvedSlicePitch, totalSize);

    const bool isBufferImageAboveStagingChunk = imgInfo.imgDesc.imageType == NEO::ImageType::image1DBuffer &&
                                                totalSize > NEO::getDefaultStagingBufferSize();
    if (!isBufferImageAboveStagingChunk && isValidForStagingImageTransfer(ptr, totalSize, numWaitEvents)) {
        result = this->appendStagingImageTransfer(hImage, ptr, pRegion, resolvedRowPitch, resolvedSlicePitch, isRead, hSignalEvent, memoryCopyParams);
        return true;
    }
    return false;
}

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t CommandListCoreFamilyImmediate<gfxCoreFamily>::appendImageCopyFromMemoryExt(
    ze_image_handle_t hDstImage,
    const void *srcPtr,
    const ze_image_region_t *pDstRegion,
    uint32_t srcRowPitch,
    uint32_t srcSlicePitch,
    ze_event_handle_t hSignalEvent,
    uint32_t numWaitEvents,
    ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams) {
    memoryCopyParams.relaxedOrderingDispatch = isRelaxedOrderingDispatchAllowed(numWaitEvents, false);

    auto spaceCheckStatus = checkAvailableSpace(numWaitEvents, memoryCopyParams.relaxedOrderingDispatch, estimateCommandSizeForImageCopyBlit(hDstImage, pDstRegion), false, true);
    if (spaceCheckStatus != ZE_RESULT_SUCCESS) {
        return spaceCheckStatus;
    }

    ze_image_region_mip_level_exp_desc_t tmpRegion;
    ze_result_t stagingResult = ZE_RESULT_SUCCESS;
    if (tryAppendStagingImageTransfer(hDstImage, srcPtr, pDstRegion, tmpRegion, srcRowPitch, srcSlicePitch, false, numWaitEvents, hSignalEvent, memoryCopyParams, stagingResult)) {
        return stagingResult;
    }

    auto ret = CommandListCoreFamily<gfxCoreFamily>::appendImageCopyFromMemoryExt(hDstImage, srcPtr, pDstRegion, srcRowPitch, srcSlicePitch,
                                                                                  hSignalEvent, numWaitEvents, phWaitEvents, memoryCopyParams);

    return flushImmediate(ret, true, hasStallingCmdsForRelaxedOrdering(numWaitEvents, memoryCopyParams.relaxedOrderingDispatch), memoryCopyParams.relaxedOrderingDispatch, NEO::AppendOperations::kernel,
                          memoryCopyParams.copyOffloadAllowed, hSignalEvent, memoryCopyParams.taskCountUpdateRequired, nullptr, nullptr);
}

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t CommandListCoreFamilyImmediate<gfxCoreFamily>::appendImageCopyToMemoryExt(
    void *dstPtr,
    ze_image_handle_t hSrcImage,
    const ze_image_region_t *pSrcRegion,
    uint32_t destRowPitch,
    uint32_t destSlicePitch,
    ze_event_handle_t hSignalEvent,
    uint32_t numWaitEvents,
    ze_event_handle_t *phWaitEvents, CmdListMemoryCopyParams &memoryCopyParams) {
    memoryCopyParams.relaxedOrderingDispatch = isRelaxedOrderingDispatchAllowed(numWaitEvents, false);

    auto spaceCheckStatus = checkAvailableSpace(numWaitEvents, memoryCopyParams.relaxedOrderingDispatch, estimateCommandSizeForImageCopyBlit(hSrcImage, pSrcRegion), false, true);
    if (spaceCheckStatus != ZE_RESULT_SUCCESS) {
        return spaceCheckStatus;
    }

    ze_image_region_mip_level_exp_desc_t tmpRegion;
    ze_result_t stagingResult = ZE_RESULT_SUCCESS;
    if (tryAppendStagingImageTransfer(hSrcImage, dstPtr, pSrcRegion, tmpRegion, destRowPitch, destSlicePitch, true, numWaitEvents, hSignalEvent, memoryCopyParams, stagingResult)) {
        return stagingResult;
    }

    auto ret = CommandListCoreFamily<gfxCoreFamily>::appendImageCopyToMemoryExt(dstPtr, hSrcImage, pSrcRegion, destRowPitch, destSlicePitch,
                                                                                hSignalEvent, numWaitEvents, phWaitEvents, memoryCopyParams);

    return flushImmediate(ret, true, hasStallingCmdsForRelaxedOrdering(numWaitEvents, memoryCopyParams.relaxedOrderingDispatch), memoryCopyParams.relaxedOrderingDispatch, NEO::AppendOperations::kernel,
                          memoryCopyParams.copyOffloadAllowed, hSignalEvent, memoryCopyParams.taskCountUpdateRequired, nullptr, nullptr);
}

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t CommandListCoreFamilyImmediate<gfxCoreFamily>::appendMemoryRangesBarrier(uint32_t numRanges,
                                                                                     const size_t *pRangeSizes,
                                                                                     const void **pRanges,
                                                                                     ze_event_handle_t hSignalEvent,
                                                                                     uint32_t numWaitEvents,
                                                                                     ze_event_handle_t *phWaitEvents,
                                                                                     CmdListWaitEventParameters &waitEventParams) {
    auto spaceCheckStatus = checkAvailableSpace(numWaitEvents, false, commonImmediateCommandSize, false);
    if (spaceCheckStatus != ZE_RESULT_SUCCESS) {
        return spaceCheckStatus;
    }

    auto ret = CommandListCoreFamily<gfxCoreFamily>::appendMemoryRangesBarrier(numRanges, pRangeSizes, pRanges, hSignalEvent, numWaitEvents, phWaitEvents, waitEventParams);
    return flushImmediate(ret, true, true, false, NEO::AppendOperations::nonKernel, false, hSignalEvent, false, nullptr, nullptr);
}

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t CommandListCoreFamilyImmediate<gfxCoreFamily>::appendWaitOnMemory(void *desc, void *ptr, uint64_t data, ze_event_handle_t signalEventHandle, bool useQwordData) {
    auto spaceCheckStatus = checkAvailableSpace(0, false, commonImmediateCommandSize, false);
    if (spaceCheckStatus != ZE_RESULT_SUCCESS) {
        return spaceCheckStatus;
    }
    auto ret = CommandListCoreFamily<gfxCoreFamily>::appendWaitOnMemory(desc, ptr, data, signalEventHandle, useQwordData);
    return flushImmediate(ret, true, false, false, NEO::AppendOperations::nonKernel, false, signalEventHandle, false, nullptr, nullptr);
}

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t CommandListCoreFamilyImmediate<gfxCoreFamily>::appendWriteToMemory(void *desc, void *ptr, uint64_t data) {
    auto spaceCheckStatus = checkAvailableSpace(0, false, commonImmediateCommandSize, false);
    if (spaceCheckStatus != ZE_RESULT_SUCCESS) {
        return spaceCheckStatus;
    }
    bool requireTaskCountUpdate = false;
    auto ret = CommandListCoreFamily<gfxCoreFamily>::appendWriteToMemory(desc, ptr, data, &requireTaskCountUpdate);
    return flushImmediate(ret, true, false, false, NEO::AppendOperations::nonKernel, false, nullptr, requireTaskCountUpdate, nullptr, nullptr);
}

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t CommandListCoreFamilyImmediate<gfxCoreFamily>::appendHostFunction(
    ze_host_function_callback_t pHostFunction,
    void *pUserData,
    const void *pNext,
    ze_event_handle_t hSignalEvent,
    uint32_t numWaitEvents,
    ze_event_handle_t *phWaitEvents,
    CmdListHostFunctionParameters &parameters) {
    const bool copyOffload = false;
    const bool requestCommandBufferInLocalMem = false;

    parameters.waitEventParams.relaxedOrderingAllowed = isRelaxedOrderingDispatchAllowed(numWaitEvents, copyOffload);
    auto spaceCheckStatus = checkAvailableSpace(numWaitEvents, parameters.waitEventParams.relaxedOrderingAllowed, commonImmediateCommandSize, requestCommandBufferInLocalMem);
    if (spaceCheckStatus != ZE_RESULT_SUCCESS) {
        return spaceCheckStatus;
    }

    auto ret = CommandListCoreFamily<gfxCoreFamily>::appendHostFunction(pHostFunction, pUserData, pNext, hSignalEvent, numWaitEvents, phWaitEvents, parameters);

    const bool performMigration = false;
    const bool requireTaskCountUpdate = false;
    const bool stallingCmdsForRelaxedOrdering = hasStallingCmdsForRelaxedOrdering(numWaitEvents, parameters.waitEventParams.relaxedOrderingAllowed);
    return flushImmediate(ret, performMigration, stallingCmdsForRelaxedOrdering, parameters.waitEventParams.relaxedOrderingAllowed, NEO::AppendOperations::nonKernel, copyOffload, hSignalEvent, requireTaskCountUpdate, nullptr, nullptr);
}

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t CommandListCoreFamilyImmediate<gfxCoreFamily>::appendWaitExternalSemaphores(uint32_t numExternalSemaphores, const ze_external_semaphore_ext_handle_t *hSemaphores,
                                                                                        const ze_external_semaphore_wait_params_ext_t *params, ze_event_handle_t hSignalEvent,
                                                                                        uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents) {
    if (!ExternalSemaphoreImp::areImportedToDevice(*this->device, numExternalSemaphores, hSemaphores)) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    ze_result_t ret = ZE_RESULT_SUCCESS;
    const bool copyOffload = false;

    auto csr = getCsr(copyOffload, ret);
    if (csr == nullptr) {
        return ret;
    }

    if (!csr->isExternalSemaphoreGpuWaitAllowed()) {
        return CommandListCoreFamily<gfxCoreFamily>::appendWaitExternalSemaphores(numExternalSemaphores, hSemaphores, params, hSignalEvent, numWaitEvents, phWaitEvents);
    }

    ret = checkAvailableSpace(numWaitEvents, false, commonImmediateCommandSize, false);
    if (ret != ZE_RESULT_SUCCESS) {
        return ret;
    }

    CmdListWaitEventParameters waitEventParams{
        .relaxedOrderingAllowed = false,
        .trackDependencies = true,
        .waitForImplicitInOrderDependency = true,
        .skipAddingWaitEventsToResidency = false,
        .dualStreamCopyOffloadOperation = false};
    ret = this->addEventsToCmdList(numWaitEvents, phWaitEvents, waitEventParams);
    if (ret != ZE_RESULT_SUCCESS) {
        return ret;
    }

    auto signalEvent = Event::fromHandle(hSignalEvent);
    const bool skipAddingSignalEventsToResidency = false;
    const bool skipBarrierForEndProfiling = true;
    const bool copyQueue = this->isCopyOnly(copyOffload);

    if (!this->handleCounterBasedEventOperations(signalEvent, skipAddingSignalEventsToResidency)) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    ExternalSemaphoreOperationData operationData{};
    for (uint32_t i = 0; i < numExternalSemaphores; ++i) {
        const auto semaphore = static_cast<ExternalSemaphoreImp *>(hSemaphores[i]);
        const auto fenceValue = semaphore->neoExternalSemaphore->acquireWaitFenceValue(params[i].value);
        operationData.add(*semaphore, fenceValue);
    }
    if (!this->getCsr(copyOffload)->submitExternalSemaphoreWaits(operationData.operations)) {
        return ZE_RESULT_ERROR_UNKNOWN;
    }
    this->externalDependencyProgrammed = true;

    this->appendSynchronizedDispatchInitializationSection();

    this->appendEventForProfiling(signalEvent, nullptr, true, skipBarrierForEndProfiling, skipAddingSignalEventsToResidency, copyQueue);
    this->appendSignalEventPostWalker(signalEvent, nullptr, nullptr, skipBarrierForEndProfiling, skipAddingSignalEventsToResidency, copyQueue);
    this->addToMappedEventList(signalEvent);

    if (this->isInOrderExecutionEnabled()) {
        this->appendSignalInOrderDependencyCounter(signalEvent, copyOffload, false, false, false);
    }

    CmdListHandleInOrderDependencyParams inOrderDependencyParams{
        .nonWalkerInOrderCmdsChaining = false,
        .copyOffloadOperation = copyOffload,
        .apiRequiredExternalGraphEvent = false};
    this->handleInOrderDependencyCounter(signalEvent, inOrderDependencyParams);

    this->appendSynchronizedDispatchCleanupSection();

    const bool hasRelaxedOrderingDependencies = false;
    const bool hasStallingCmds = hasStallingCmdsForRelaxedOrdering(numWaitEvents, hasRelaxedOrderingDependencies);
    return flushImmediate(ret, false, hasStallingCmds, hasRelaxedOrderingDependencies, NEO::AppendOperations::nonKernel, copyOffload, hSignalEvent, true, nullptr, nullptr);
}

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t CommandListCoreFamilyImmediate<gfxCoreFamily>::hostSynchronize(uint64_t timeout, bool handlePostWaitOperations) {
    ze_result_t status = ZE_RESULT_SUCCESS;

    if (this->isCapturingGraph()) {
        return ZE_RESULT_ERROR_GRAPH_CAPTURE_UNSUPPORTED;
    }

    if (this->cmdQImmediate == nullptr) {
        return ZE_RESULT_SUCCESS;
    }

    auto waitQueue = this->cmdQImmediate;

    uint64_t inOrderSyncValue = this->inOrderExecInfo.get() ? inOrderExecInfo->getCounterValue() : 0;

    const bool dualStreamCopyOffload = isDualStreamCopyOffloadOperation(isCopyOffloadEnabled());
    const TaskCountType mainQueueTaskCount = waitQueue->getTaskCount();

    std::array<TaskCountType, DualStreamCopyOffload::numCopyOffloadQueues> copyOffloadTaskCounts{};
    if (dualStreamCopyOffload) {
        for (size_t queueIndex = 0; queueIndex < this->cmdQImmediateCopyOffload.size(); queueIndex++) {
            if (const auto copyOffloadQueue = this->cmdQImmediateCopyOffload[queueIndex]) {
                copyOffloadTaskCounts[queueIndex] = copyOffloadQueue->getTaskCount();
            }
        }
    }
    const TaskCountType copyOffloadTaskCount = copyOffloadTaskCounts[DualStreamCopyOffload::copyOffloadReadIndex];

    if (!isInOrderExecutionEnabled() && this->lastHostSynchronizeTaskCounts.matches(mainQueueTaskCount, copyOffloadTaskCount)) {
        return ZE_RESULT_SUCCESS;
    }

    NEO::CommandStreamReceiver *mainQueueCsr = getCsr(false);

    NEO::InternalAllocationStorage *mainInternalAllocStorage = mainQueueCsr->getInternalAllocationStorage();

    bool mainStorageCleanupNeeded = !mainInternalAllocStorage->getTemporaryAllocations().peekIsEmpty();
    std::array<bool, DualStreamCopyOffload::numCopyOffloadQueues> copyOffloadStorageCleanupNeeded{};

    auto waitTaskCount = mainQueueTaskCount;

    if (dualStreamCopyOffload) {
        for (size_t queueIndex = 0; queueIndex < this->cmdQImmediateCopyOffload.size(); queueIndex++) {
            if (const auto copyOffloadQueue = this->cmdQImmediateCopyOffload[queueIndex]) {
                copyOffloadStorageCleanupNeeded[queueIndex] = !copyOffloadQueue->getCsr()->getInternalAllocationStorage()->getTemporaryAllocations().peekIsEmpty();
            }
        }

        if (this->latestFlushIsDualCopyOffload) {
            waitQueue = this->cmdQImmediateCopyOffload[this->latestCopyOffloadQueueIndex];
            waitTaskCount = waitQueue->getTaskCount();
        }
    }

    const bool copyOffloadCleanupNeeded = std::any_of(copyOffloadStorageCleanupNeeded.begin(), copyOffloadStorageCleanupNeeded.end(), [](bool cleanupNeeded) { return cleanupNeeded; });
    auto waitCsr = waitQueue->getCsr();

    auto tempAllocsCleanupRequired = handlePostWaitOperations && (mainStorageCleanupNeeded || copyOffloadCleanupNeeded);

    bool inOrderWaitAllowed = (isInOrderExecutionEnabled() && !this->inOrderWaitsDisabled && !tempAllocsCleanupRequired && this->latestFlushIsHostVisible && !this->isInOrderCounterSignalPending() && this->queueThrottle != NEO::QueueThrottle::LOW);
    const bool inOrderCounterDone = inOrderWaitAllowed && inOrderExecInfo->isCounterAlreadyDone(inOrderExecInfo->getCounterValue(), inOrderExecInfo->getAllocationOffset());

    const bool batteryAwareWait = (NEO::debugManager.flags.ExperimentalBatteryAwareHostSynchronize.get() != 0) &&
                                  (timeout == std::numeric_limits<uint64_t>::max()) &&
                                  (this->queueThrottle == NEO::QueueThrottle::MEDIUM);
    auto isLagAboveAcLineCheckThreshold = [](uint64_t valueToWait, uint64_t completedValue) {
        return (completedValue < valueToWait) && ((valueToWait - completedValue) > NEO::KmdNotifyConstants::minimumTaskCountDiffToCheckAcLine);
    };
    auto isOnBattery = [&](NEO::CommandStreamReceiver *csrToCheck, TaskCountType taskCountToWait) {
        const bool refreshAcLineStatus = isInOrderExecutionEnabled()
                                             ? isLagAboveAcLineCheckThreshold(inOrderExecInfo->getCounterValue(), inOrderExecInfo->getLastWaitedCounterValue(inOrderExecInfo->getAllocationOffset()))
                                             : isLagAboveAcLineCheckThreshold(taskCountToWait, *csrToCheck->getTagAddress());
        return !csrToCheck->getAcLineConnected(refreshAcLineStatus);
    };

    const bool inOrderKmdWaitOnBattery = batteryAwareWait && inOrderWaitAllowed && !inOrderCounterDone && isOnBattery(mainQueueCsr, mainQueueTaskCount);
    inOrderWaitAllowed &= !inOrderKmdWaitOnBattery;

    if (inOrderWaitAllowed && !inOrderCounterDone) {
        status = synchronizeInOrderExecution(timeout, (waitQueue != this->cmdQImmediate));
    } else if (!inOrderWaitAllowed) {
        const auto indefinitelyPoll = timeout == std::numeric_limits<uint64_t>::max();

        auto isKmdWaitOnBatteryRequired = [&](NEO::CommandStreamReceiver *csrToWait, TaskCountType taskCountToWait) {
            return batteryAwareWait && isOnBattery(csrToWait, taskCountToWait) && !csrToWait->isTagReached(csrToWait->getTagAddress(), taskCountToWait, false);
        };

        auto waitOnQueue = [&](CommandQueue *queueToWait, TaskCountType taskCountToWait, NEO::CommandStreamReceiver *csrToWait, uint64_t timeoutNs) -> NEO::WaitStatus {
            const bool indefiniteWait = timeoutNs == std::numeric_limits<uint64_t>::max();

            if (indefiniteWait && (queueToWait->getUseKmdWaitFunction() || isKmdWaitOnBatteryRequired(csrToWait, taskCountToWait))) {
                return csrToWait->waitForTaskCountWithKmdNotifyFallback(taskCountToWait,
                                                                        csrToWait->obtainCurrentFlushStamp(),
                                                                        true,
                                                                        this->queueThrottle);
            }

            const int64_t timeoutInMicroSeconds = indefiniteWait ? 0 : static_cast<int64_t>(timeoutNs / 1000);
            const bool pollWithoutWaitFunction = indefiniteWait && (this->queueThrottle == NEO::QueueThrottle::HIGH);
            NEO::WaitParams waitParams{pollWithoutWaitFunction, !indefiniteWait, false, timeoutInMicroSeconds};
            waitParams.useHostSyncWaitpkgParams = !NEO::WaitUtils::ullsLightWaitpkgParamsActive;
            return csrToWait->waitForCompletionWithTimeout(waitParams, taskCountToWait);
        };

        auto waitStatus = NEO::WaitStatus::ready;

        const bool waitOnBothQueues = dualStreamCopyOffload && (this->latestFlushIsDualCopyOffload || !isInOrderExecutionEnabled());

        uint64_t remainingTimeoutNs = timeout;
        auto consumeTimeout = [&](std::chrono::steady_clock::time_point waitStartTime) {
            if (!indefinitelyPoll) {
                const auto elapsedNs = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - waitStartTime).count());
                remainingTimeoutNs = (elapsedNs >= remainingTimeoutNs) ? 0u : (remainingTimeoutNs - elapsedNs);
            }
        };

        if (this->csrBeforeReassignment != nullptr) {
            const auto previousCsrWaitStartTime = std::chrono::steady_clock::now();
            waitStatus = waitOnQueue(this->cmdQImmediate, this->taskCountBeforeReassignment, this->csrBeforeReassignment, remainingTimeoutNs);
            consumeTimeout(previousCsrWaitStartTime);
        }

        if (waitStatus == NEO::WaitStatus::ready) {
            if (waitOnBothQueues) {
                mainQueueCsr->flushTagUpdateIfRequired(mainQueueTaskCount);
                for (size_t queueIndex = 0; queueIndex < this->cmdQImmediateCopyOffload.size() && waitStatus == NEO::WaitStatus::ready; queueIndex++) {
                    if (const auto copyOffloadQueue = this->cmdQImmediateCopyOffload[queueIndex]) {
                        const auto copyOffloadWaitStartTime = std::chrono::steady_clock::now();
                        waitStatus = waitOnQueue(copyOffloadQueue, copyOffloadTaskCounts[queueIndex], copyOffloadQueue->getCsr(), remainingTimeoutNs);
                        consumeTimeout(copyOffloadWaitStartTime);
                    }
                }
                if (waitStatus == NEO::WaitStatus::ready) {
                    waitStatus = waitOnQueue(this->cmdQImmediate, mainQueueTaskCount, mainQueueCsr, remainingTimeoutNs);
                }
            } else {
                waitStatus = waitOnQueue(waitQueue, waitTaskCount, waitCsr, remainingTimeoutNs);
            }
        }

        if (waitStatus == NEO::WaitStatus::gpuHang) {
            status = ZE_RESULT_ERROR_DEVICE_LOST;
        } else if (waitStatus == NEO::WaitStatus::notReady) {
            status = ZE_RESULT_NOT_READY;
        }
    }

    if (status != ZE_RESULT_NOT_READY) {
        if (this->isTbxMode && (status == ZE_RESULT_SUCCESS)) {
            for (const auto &[previousCsr, previousTaskCount] : this->previousCsrsAwaitingCompletion) {
                previousCsr->downloadAllocations(true, previousTaskCount);
            }
            this->cmdQImmediate->downloadAllocations();
            if (dualStreamCopyOffload) {
                for (const auto copyOffloadQueue : this->cmdQImmediateCopyOffload) {
                    if (copyOffloadQueue) {
                        copyOffloadQueue->getCsr()->downloadAllocations(true);
                    }
                }
            }
        }

        if (handlePostWaitOperations) {
            if (status == ZE_RESULT_SUCCESS) {
                this->cmdQImmediate->unregisterCsrClient();
                if (dualStreamCopyOffload) {
                    for (const auto copyOffloadQueue : this->cmdQImmediateCopyOffload) {
                        if (copyOffloadQueue) {
                            copyOffloadQueue->unregisterCsrClient();
                        }
                    }
                }

                if (tempAllocsCleanupRequired) {
                    if (mainStorageCleanupNeeded) {
                        mainInternalAllocStorage->cleanAllocationList(mainQueueTaskCount, NEO::AllocationUsage::TEMPORARY_ALLOCATION);
                        for (const auto &[previousCsr, previousTaskCount] : this->previousCsrsAwaitingCompletion) {
                            previousCsr->getInternalAllocationStorage()->cleanAllocationList(previousTaskCount, NEO::AllocationUsage::TEMPORARY_ALLOCATION);
                        }
                    }
                    for (size_t queueIndex = 0; queueIndex < this->cmdQImmediateCopyOffload.size(); queueIndex++) {
                        if (copyOffloadStorageCleanupNeeded[queueIndex]) {
                            this->cmdQImmediateCopyOffload[queueIndex]->getCsr()->getInternalAllocationStorage()->cleanAllocationList(copyOffloadTaskCounts[queueIndex], NEO::AllocationUsage::TEMPORARY_ALLOCATION);
                        }
                    }
                }

                this->storeAppendResourcesForReuse();
                if (this->getDevice()->getDriverHandle()->getStagingBufferManager()) {
                    this->getDevice()->getDriverHandle()->getStagingBufferManager()->resetDetectedPtrs();
                }
            }

            bool hangDetected = status == ZE_RESULT_ERROR_DEVICE_LOST;
            this->handlePostSyncPrintfAndAssert(hangDetected);
        }
        this->kernelWithAssertAppended = false;

        if (isInOrderExecutionEnabled() && (status == ZE_RESULT_SUCCESS)) {
            // on hang the counter was never reached, marking it waited would make later waits succeed immediately
            inOrderExecInfo->setLastWaitedCounterValue(inOrderSyncValue, inOrderExecInfo->getAllocationOffset());
            this->csrBeforeReassignment = nullptr;

            if (handlePostWaitOperations) {
                this->previousCsrsAwaitingCompletion.clear();
                inOrderExecInfo->releaseNotUsedTempTimestampNodes(false);
            }
        }
    }

    if (status == ZE_RESULT_SUCCESS && !isInOrderExecutionEnabled()) {
        // Reading live queue counts here could mark submissions made after the wait as completed.
        this->lastBarrierTaskCounts.store(mainQueueTaskCount, copyOffloadTaskCount);
        if (handlePostWaitOperations) {
            this->lastHostSynchronizeTaskCounts.store(mainQueueTaskCount, copyOffloadTaskCount);
        }
    }

    return status;
}

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t CommandListCoreFamilyImmediate<gfxCoreFamily>::hostSynchronize(uint64_t timeout) {
    return hostSynchronize(timeout, true);
}

template <GFXCORE_FAMILY gfxCoreFamily>
size_t CommandListCoreFamilyImmediate<gfxCoreFamily>::selectCopyOffloadQueueIndex(const void *dstPtr, size_t dstSize, const NEO::GraphicsAllocation *explicitDstAlloc, std::optional<NEO::SvmAllocationData *> &dstSvmAlloc) const {
    if (this->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadWriteIndex] == nullptr) {
        return DualStreamCopyOffload::copyOffloadReadIndex;
    }

    NEO::SvmAllocationData *dstAllocData = nullptr;
    if (explicitDstAlloc == nullptr) {
        this->device->getDriverHandle()->findAllocationDataForRange(dstPtr, dstSize, dstAllocData);
        dstSvmAlloc = dstAllocData;
    }

    return this->isCopyOffloadWriteOutsideOfDevice(explicitDstAlloc, dstAllocData) ? DualStreamCopyOffload::copyOffloadWriteIndex : DualStreamCopyOffload::copyOffloadReadIndex;
}

template <GFXCORE_FAMILY gfxCoreFamily>
CommandQueue *CommandListCoreFamilyImmediate<gfxCoreFamily>::getCmdQImmediate(CopyOffloadMode copyOffloadMode) const {
    return (copyOffloadMode == CopyOffloadModes::dualStream) ? this->cmdQImmediateCopyOffload[this->activeCopyOffloadQueueIndex] : this->cmdQImmediate;
}

template <GFXCORE_FAMILY gfxCoreFamily>
NEO::LinearStream *CommandListCoreFamilyImmediate<gfxCoreFamily>::getOptionalEpilogueCmdStream(NEO::LinearStream *taskCmdStream, NEO::AppendOperations appendOperation) {
    if (appendOperation == NEO::AppendOperations::cmdList && this->dispatchCmdListBatchBufferAsPrimary) {
        auto commandStream = this->commandContainer.getCommandStream();
        // when regular cmd list is present as main command buffer, provide immediate command stream for epilogue
        if (commandStream != taskCmdStream) {
            return commandStream;
        }
    }
    return nullptr;
}

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t CommandListCoreFamilyImmediate<gfxCoreFamily>::flushImmediate(ze_result_t inputRet, bool performMigration, bool hasStallingCmds, bool hasRelaxedOrderingDependencies,
                                                                          NEO::AppendOperations appendOperation, bool copyOffloadSubmission, ze_event_handle_t hSignalEvent, bool requireTaskCountUpdate,
                                                                          MutexLock *outerLock,
                                                                          std::unique_lock<std::mutex> *outerLockForIndirect) {
    auto signalEvent = Event::fromHandle(hSignalEvent);

    const auto copyOffloadModeForOperation = getCopyOffloadModeForOperation(copyOffloadSubmission);
    auto queue = getCmdQImmediate(copyOffloadModeForOperation);
    this->latestFlushIsDualCopyOffload = (copyOffloadModeForOperation == CopyOffloadModes::dualStream);
    if (this->latestFlushIsDualCopyOffload) {
        this->latestCopyOffloadQueueIndex = this->activeCopyOffloadQueueIndex;
    }
    this->latestFlushIsHostVisible = !this->dcFlushSupport;

    if (signalEvent) {
        signalEvent->setCsr(queue->getCsr(), isInOrderExecutionEnabled());
        signalEvent->setCsrForCacheFlush(this->getCsr(false));
        signalEvent->setSignalerPreviousContexts(this->previousCsrsAwaitingCompletion);

        if (!this->latestFlushIsDualCopyOffload) {
            this->latestFlushIsHostVisible |= signalEvent->isFlushRequiredForSignal() || (this->isHeaplessModeEnabled() && signalEvent->isSignalScope(ZE_EVENT_SCOPE_FLAG_HOST));
        }
    }

    if (inputRet == ZE_RESULT_SUCCESS) {
        if (signalEvent && (NEO::debugManager.flags.TrackNumCsrClientsOnSyncPoints.get() != 0)) {
            signalEvent->setLatestUsedCmdQueue(queue);
        }
        inputRet = executeCommandListImmediateWithFlushTask(performMigration, hasStallingCmds, hasRelaxedOrderingDependencies, appendOperation, copyOffloadSubmission, requireTaskCountUpdate,
                                                            outerLock, outerLockForIndirect);
        if (signalEvent && inputRet == ZE_RESULT_SUCCESS) {
            // Record this operation's completed task count on the signaling CSR so that a later
            // host synchronization on the event cleans temporary allocations up to this event's
            // own completion, instead of a live (possibly stale) tag read that can under-clean.
            signalEvent->setCleanupTaskCount(queue->getCsr(), queue->getTaskCount());
            signalEvent->setSignalCompletesPriorWork(this->dcFlushSupport && this->latestFlushIsHostVisible && !signalEvent->isEventTimestampFlagSet() && !isInOrderExecutionEnabled() && !this->isHeaplessModeEnabled());
            signalEvent->setSignalFlushStamp(queue->getFlushStamp());
        }
        if (inputRet == ZE_RESULT_SUCCESS && this->externalDependencyProgrammed) {
            recordStagingDependency();
        }
    }

    return inputRet;
}

template <GFXCORE_FAMILY gfxCoreFamily>
bool CommandListCoreFamilyImmediate<gfxCoreFamily>::hasPendingInOrderWork() const {
    if (!isInOrderExecutionEnabled()) {
        return false;
    }

    if (this->isInOrderCounterSignalPending()) {
        return !this->areTaskCountsReady(this->cmdQImmediate->getTaskCount(), 0);
    }

    return !this->inOrderExecInfo->isCounterDone(this->inOrderExecInfo->getCounterValue(), this->inOrderExecInfo->getAllocationOffset(), this->inOrderExecInfo->getLastSignalHostSlot());
}

template <GFXCORE_FAMILY gfxCoreFamily>
void CommandListCoreFamilyImmediate<gfxCoreFamily>::recordStagingDependency() {
    this->externalDependencyProgrammed = false;
    if (isInOrderExecutionEnabled()) {
        if (!this->isInOrderCounterSignalPending()) {
            this->stagingDependencyCounterValue = this->inOrderExecInfo->getCounterValue();
            this->stagingDependencyAllocationOffset = this->inOrderExecInfo->getAllocationOffset();
            this->stagingDependencyHostCounterSlot = this->inOrderExecInfo->getLastSignalHostSlot();
            return;
        }
        this->stagingDependencyCounterValue = 0;
    }

    const auto copyOffloadQueue = this->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex];
    const bool dualStreamCopyOffload = isDualStreamCopyOffloadOperation(true) && copyOffloadQueue != nullptr;
    this->stagingDependencyTaskCounts.store(this->cmdQImmediate->getTaskCount(),
                                            dualStreamCopyOffload ? copyOffloadQueue->getTaskCount() : 0);
}

template <GFXCORE_FAMILY gfxCoreFamily>
bool CommandListCoreFamilyImmediate<gfxCoreFamily>::hasPendingStagingDependency() const {
    if (isInOrderExecutionEnabled() && this->stagingDependencyCounterValue != 0) {
        const bool counterRestartedAfterRecord = this->stagingDependencyAllocationOffset == this->inOrderExecInfo->getAllocationOffset() &&
                                                 this->stagingDependencyCounterValue > this->inOrderExecInfo->getCounterValue();
        if (counterRestartedAfterRecord) {
            return false;
        }
        return !this->inOrderExecInfo->isCounterDone(this->stagingDependencyCounterValue, this->stagingDependencyAllocationOffset, this->stagingDependencyHostCounterSlot);
    }

    return !this->areTaskCountsReady(this->stagingDependencyTaskCounts);
}

template <GFXCORE_FAMILY gfxCoreFamily>
bool CommandListCoreFamilyImmediate<gfxCoreFamily>::areTaskCountsReady(TaskCountType mainTaskCount, TaskCountType copyOffloadTaskCount) const {
    if (mainTaskCount != 0) {
        auto mainCsr = getCsr(false);
        if (mainCsr->peekHostObservedCompletedTaskCount() < mainTaskCount && !mainCsr->testTaskCountReady(mainCsr->getTagAddress(), mainTaskCount)) {
            return false;
        }
    }

    const auto copyOffloadQueue = this->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex];
    if (copyOffloadTaskCount != 0 && copyOffloadQueue != nullptr) {
        auto copyOffloadCsr = copyOffloadQueue->getCsr();
        if (!copyOffloadCsr->testTaskCountReady(copyOffloadCsr->getTagAddress(), copyOffloadTaskCount)) {
            return false;
        }
    }
    return true;
}

template <GFXCORE_FAMILY gfxCoreFamily>
bool CommandListCoreFamilyImmediate<gfxCoreFamily>::areTaskCountsReady(const SynchronizationTaskCounts &taskCounts) const {
    return this->areTaskCountsReady(taskCounts.main.load(), taskCounts.copyOffload.load());
}

template <GFXCORE_FAMILY gfxCoreFamily>
bool CommandListCoreFamilyImmediate<gfxCoreFamily>::waitForPreviousBarrierCompletion(TaskCountType mainTaskCount, TaskCountType copyOffloadTaskCount) {
    constexpr int64_t waitTimeoutInMicroseconds = 1000;
    const NEO::WaitParams boundedWait{false, true, false, waitTimeoutInMicroseconds};
    const auto copyOffloadQueue = this->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex];
    const bool completed = (mainTaskCount == 0 || this->getCsr(false)->waitForCompletionWithTimeout(boundedWait, mainTaskCount) == NEO::WaitStatus::ready) &&
                           (copyOffloadTaskCount == 0 || copyOffloadQueue == nullptr ||
                            copyOffloadQueue->getCsr()->waitForCompletionWithTimeout(boundedWait, copyOffloadTaskCount) == NEO::WaitStatus::ready);
    if (!completed) {
        this->lastBarrierDependencyTaskCounts.invalidate();
    }
    return completed;
}

template <GFXCORE_FAMILY gfxCoreFamily>
bool CommandListCoreFamilyImmediate<gfxCoreFamily>::preferCopyThroughLockedPtr(CpuMemCopyInfo &cpuMemCopyInfo, ze_event_handle_t hSignalEvent, uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents) {
    if (NEO::debugManager.flags.ExperimentalForceCopyThroughLock.get() == 1) {
        return true;
    }

    if (hSignalEvent != nullptr) {
        auto signalEvent = Event::fromHandle(hSignalEvent);
        if (signalEvent->isEventTimestampFlagSet() || (signalEvent->isCounterBased() && this->isInOrderCounterSignalPending())) {
            return false;
        }
    }

    if (!this->copyThroughLockedPtrEnabled || this->isSmallBarConfigPresent) {
        return false;
    }

    if (!getCsr(false)->isHardwareMode()) {
        return false;
    }

    if (((cpuMemCopyInfo.srcAllocInfo.svmAlloc != nullptr) && (cpuMemCopyInfo.srcAllocInfo.svmAlloc->isImportedAllocation)) ||
        ((cpuMemCopyInfo.dstAllocInfo.svmAlloc != nullptr) && (cpuMemCopyInfo.dstAllocInfo.svmAlloc->isImportedAllocation))) {
        return false;
    }

    auto isAllocationCompressed = [](const MemAllocInfo &allocInfo) {
        if (allocInfo.svmAlloc == nullptr) {
            return false;
        }
        auto graphicsAllocation = allocInfo.svmAlloc->gpuAllocations.getDefaultGraphicsAllocation();
        if (graphicsAllocation == nullptr) {
            return false;
        }
        return graphicsAllocation->isCompressionEnabled();
    };

    if (isAllocationCompressed(cpuMemCopyInfo.srcAllocInfo) || isAllocationCompressed(cpuMemCopyInfo.dstAllocInfo)) {
        return false;
    }

    for (uint32_t i = 0; phWaitEvents != nullptr && i < numWaitEvents; i++) {
        auto *waitEvent = Event::fromHandle(phWaitEvents[i]);
        const auto &waitEventHelper = waitEvent->getInOrderExecEventHelper();
        if (waitEvent->isCounterBased() && waitEventHelper.isDataAssigned() && waitEventHelper.getBaseHostCpuAddress() == nullptr) {
            return false;
        }
        // producers of an aggregated event may not be submitted yet, so a host wait for it could never finish
        if (Event::isAggregatedEvent(waitEvent) && waitEvent->queryStatus(0) != ZE_RESULT_SUCCESS) {
            return false;
        }
    }

    const TransferType transferType = getTransferType(cpuMemCopyInfo);
    bool isHostPtrStaged = true;
    if (transferType == TransferType::hostNonUsmToDeviceUsm) {
        isHostPtrStaged = isHostPtrStagedForCopy(cpuMemCopyInfo, cpuMemCopyInfo.srcPtr, numWaitEvents);
    } else if (transferType == TransferType::deviceUsmToHostNonUsm) {
        isHostPtrStaged = isHostPtrStagedForCopy(cpuMemCopyInfo, cpuMemCopyInfo.dstPtr, numWaitEvents);
    }
    const size_t transferThreshold = getCpuCopyThreshold(transferType, isHostPtrStaged);
    if (cpuMemCopyInfo.size > transferThreshold) {
        return false;
    }

    bool cpuMemCopyEnabled = false;

    switch (transferType) {
    case TransferType::hostUsmToDeviceUsm:
    case TransferType::deviceUsmToHostUsm: {
        if (this->dependenciesPresent || (!this->isSyncModeQueue && hasPendingInOrderWork())) {
            cpuMemCopyEnabled = false;
            break;
        }
        bool allEventsCompleted = true;
        for (uint32_t i = 0; i < numWaitEvents; i++) {
            if (!Event::fromHandle(phWaitEvents[i])->isAlreadyCompleted()) {
                allEventsCompleted = false;
                break;
            }
        }
        cpuMemCopyEnabled = allEventsCompleted;
        break;
    }
    case TransferType::hostNonUsmToDeviceUsm:
        cpuMemCopyEnabled = NEO::isValidCpuVirtualAddressRange(cpuMemCopyInfo.srcPtr, cpuMemCopyInfo.size);
        break;
    case TransferType::deviceUsmToHostNonUsm:
        cpuMemCopyEnabled = NEO::isValidCpuVirtualAddressRange(cpuMemCopyInfo.dstPtr, cpuMemCopyInfo.size);
        break;
    default:
        cpuMemCopyEnabled = false;
        break;
    }

    return cpuMemCopyEnabled;
}

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t CommandListCoreFamilyImmediate<gfxCoreFamily>::flushInOrderCounterSignal() {
    ze_result_t ret = ZE_RESULT_SUCCESS;
    if (this->latestOperationSignaledOutsideInOrderCounter || this->isInOrderCounterSignalPending()) {
        if (auto status = this->ensureDualStreamCsrInitialized(false); status != ZE_RESULT_SUCCESS) {
            return status;
        }
        this->appendSignalInOrderDependencyCounter(nullptr, false, true, false, false);
        this->inOrderExecInfo->addCounterValue(this->getInOrderIncrementValue());
        this->inOrderExecInfo->setLastSignalHostSlot(DualStreamCopyOffload::mainStreamHostCounterSlot);
        this->handleInOrderCounterOverflow(false);
        ret = flushImmediate(ret, false, true, false, NEO::AppendOperations::nonKernel, false, nullptr, false, nullptr, nullptr);
    }
    return ret;
}

template <GFXCORE_FAMILY gfxCoreFamily>
bool CommandListCoreFamilyImmediate<gfxCoreFamily>::isSuitableUSMHostAlloc(NEO::SvmAllocationData *alloc) {
    return alloc && (alloc->memoryType == InternalMemoryType::hostUnifiedMemory);
}

template <GFXCORE_FAMILY gfxCoreFamily>
bool CommandListCoreFamilyImmediate<gfxCoreFamily>::isSuitableUSMDeviceAlloc(NEO::SvmAllocationData *alloc) {
    return alloc && (alloc->memoryType == InternalMemoryType::deviceUnifiedMemory) &&
           alloc->gpuAllocations.getGraphicsAllocation(this->device->getRootDeviceIndex()) &&
           alloc->gpuAllocations.getGraphicsAllocation(this->device->getRootDeviceIndex())->storageInfo.getNumBanks() == 1;
}

template <GFXCORE_FAMILY gfxCoreFamily>
bool CommandListCoreFamilyImmediate<gfxCoreFamily>::isSuitableUSMSharedAlloc(NEO::SvmAllocationData *alloc) {
    return alloc && (alloc->memoryType == InternalMemoryType::sharedUnifiedMemory);
}

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t CommandListCoreFamilyImmediate<gfxCoreFamily>::performCpuMemcpy(const CpuMemCopyInfo &cpuMemCopyInfo, ze_event_handle_t hSignalEvent, uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents) {
    if (hSignalEvent && Event::isAggregatedEvent(Event::fromHandle(hSignalEvent))) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    bool lockingFailed = false;
    auto srcLockPointer = obtainLockedPtrFromDevice(cpuMemCopyInfo.srcAllocInfo.svmAlloc, const_cast<void *>(cpuMemCopyInfo.srcPtr), lockingFailed);
    if (lockingFailed) {
        return ZE_RESULT_ERROR_UNKNOWN;
    }

    auto dstLockPointer = obtainLockedPtrFromDevice(cpuMemCopyInfo.dstAllocInfo.svmAlloc, const_cast<void *>(cpuMemCopyInfo.dstPtr), lockingFailed);
    if (lockingFailed) {
        return ZE_RESULT_ERROR_UNKNOWN;
    }

    if (isInOrderExecutionEnabled()) {
        this->dependenciesPresent = false; // wait only for waitlist and in-order sync value
    }

    if (numWaitEvents > 0) {
        uint32_t numEventsThreshold = 5;
        if (NEO::debugManager.flags.ExperimentalCopyThroughLockWaitlistSizeThreshold.get() != -1) {
            numEventsThreshold = static_cast<uint32_t>(NEO::debugManager.flags.ExperimentalCopyThroughLockWaitlistSizeThreshold.get());
        }

        bool waitOnHost = !this->dependenciesPresent && (numWaitEvents < numEventsThreshold);

        if (waitOnHost) {
            this->synchronizeEventList(numWaitEvents, phWaitEvents);
        } else {
            CmdListWaitEventParameters waitEventsParameters = {
                .outWaitCmds = nullptr,
                .relaxedOrderingAllowed = false,
                .trackDependencies = true,
                .waitForImplicitInOrderDependency = true,
                .skipAddingWaitEventsToResidency = false,
                .dualStreamCopyOffloadOperation = false,
            };
            CmdListSignalEventParameters signalEventParameters = {
                .relaxedOrderingDispatch = false};
            this->appendBarrier(nullptr, numWaitEvents, phWaitEvents, waitEventsParameters, signalEventParameters);
        }
    }

    if (this->dependenciesPresent) {
        if (auto status = this->ensureDualStreamCsrInitialized(false); status != ZE_RESULT_SUCCESS) {
            return status;
        }
        auto submissionStatus = getCsr(false)->flushTagUpdate();
        if (submissionStatus != NEO::SubmissionStatus::success) {
            return getErrorCodeForSubmissionStatus(submissionStatus);
        }
    }

    Event *signalEvent = nullptr;
    if (hSignalEvent) {
        signalEvent = Event::fromHandle(hSignalEvent);
    }

    if (!this->handleCounterBasedEventOperations(signalEvent, false)) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    const void *cpuMemcpySrcPtr = srcLockPointer ? srcLockPointer : cpuMemCopyInfo.srcPtr;
    void *cpuMemcpyDstPtr = dstLockPointer ? dstLockPointer : cpuMemCopyInfo.dstPtr;

    if (this->dependenciesPresent || isInOrderExecutionEnabled()) {
        auto waitStatus = hostSynchronize(std::numeric_limits<uint64_t>::max(), false);

        if (waitStatus != ZE_RESULT_SUCCESS) {
            return waitStatus;
        }
        this->dependenciesPresent = false;
    }

    if (signalEvent) {
        CommandList::addToMappedEventList(signalEvent);
        CommandList::storeReferenceTsToMappedEvents(true);
        signalEvent->setGpuStartTimestamp();
    }

    auto *copyCsr = getCsr(false);
    const bool copyThroughLockSimMode = copyCsr->isTbxMode() || copyCsr->isAubMode();

    if (copyThroughLockSimMode && srcLockPointer != nullptr) {
        auto *srcGfxAllocation = cpuMemCopyInfo.srcAllocInfo.svmAlloc->gpuAllocations.getGraphicsAllocation(this->device->getRootDeviceIndex());
        copyCsr->downloadAllocation(*srcGfxAllocation);
    }

    if (NEO::debugManager.flags.EnableCpuStreamMemcpy.get() != 0) {
        NEO::streamCopy<false>(cpuMemcpyDstPtr, cpuMemcpySrcPtr, cpuMemCopyInfo.size, srcLockPointer != nullptr);
    } else {
        memcpy_s(cpuMemcpyDstPtr, cpuMemCopyInfo.size, cpuMemcpySrcPtr, cpuMemCopyInfo.size);
    }

    const bool isTransferToLocalMemory = (dstLockPointer != nullptr);
    if (isTransferToLocalMemory) {
        NEO::CpuIntrinsics::sfence();
    }

    if (copyThroughLockSimMode && dstLockPointer != nullptr) {
        auto *dstGfxAllocation = cpuMemCopyInfo.dstAllocInfo.svmAlloc->gpuAllocations.getGraphicsAllocation(this->device->getRootDeviceIndex());
        const auto dstOffset = ptrDiff(cpuMemCopyInfo.dstPtr, dstGfxAllocation->getGpuAddress());
        copyCsr->writeAllocationChunkToSimulation(*dstGfxAllocation, dstOffset, cpuMemCopyInfo.size);
    }

    if (signalEvent) {
        signalEvent->setGpuEndTimestamp();

        if (signalEvent->isCounterBased()) {
            assignInOrderExecInfoToEvent(signalEvent, false);
        }

        signalEvent->hostSignal(true);
    }

    return ZE_RESULT_SUCCESS;
}

template <GFXCORE_FAMILY gfxCoreFamily>
void *CommandListCoreFamilyImmediate<gfxCoreFamily>::obtainLockedPtrFromDevice(NEO::SvmAllocationData *allocData, void *ptr, bool &lockingFailed) {
    if (!allocData) {
        return nullptr;
    }

    auto alloc = allocData->gpuAllocations.getGraphicsAllocation(this->device->getRootDeviceIndex());
    if (alloc->getMemoryPool() != NEO::MemoryPool::localMemory) {
        return nullptr;
    }

    if (!alloc->isLocked()) {
        this->device->getDriverHandle()->getMemoryManager()->lockResource(alloc);
        if (!alloc->isLocked()) {
            lockingFailed = true;
            return nullptr;
        }
    }

    auto gpuAddress = allocData->gpuAllocations.getGraphicsAllocation(this->device->getRootDeviceIndex())->getGpuAddress();
    auto offset = ptrDiff(ptr, gpuAddress);
    return ptrOffset(alloc->getLockedPtr(), offset);
}

template <GFXCORE_FAMILY gfxCoreFamily>
TransferType CommandListCoreFamilyImmediate<gfxCoreFamily>::getTransferType(const CpuMemCopyInfo &cpuMemCopyInfo) {
    const bool srcHostUSM = isSuitableUSMHostAlloc(cpuMemCopyInfo.srcAllocInfo.svmAlloc) || cpuMemCopyInfo.srcIsImportedHostPtr;
    const bool srcDeviceUSM = isSuitableUSMDeviceAlloc(cpuMemCopyInfo.srcAllocInfo.svmAlloc);
    const bool srcSharedUSM = isSuitableUSMSharedAlloc(cpuMemCopyInfo.srcAllocInfo.svmAlloc);
    const bool srcHostNonUSM = (cpuMemCopyInfo.srcAllocInfo.svmAlloc == nullptr) && !cpuMemCopyInfo.srcIsImportedHostPtr;

    const bool dstHostUSM = isSuitableUSMHostAlloc(cpuMemCopyInfo.dstAllocInfo.svmAlloc) || cpuMemCopyInfo.dstIsImportedHostPtr;
    const bool dstDeviceUSM = isSuitableUSMDeviceAlloc(cpuMemCopyInfo.dstAllocInfo.svmAlloc);
    const bool dstSharedUSM = isSuitableUSMSharedAlloc(cpuMemCopyInfo.dstAllocInfo.svmAlloc);
    const bool dstHostNonUSM = (cpuMemCopyInfo.dstAllocInfo.svmAlloc == nullptr) && !cpuMemCopyInfo.dstIsImportedHostPtr;

    if (srcHostNonUSM && dstHostUSM) {
        return TransferType::hostNonUsmToHostUsm;
    }
    if (srcHostNonUSM && dstDeviceUSM) {
        return TransferType::hostNonUsmToDeviceUsm;
    }
    if (srcHostNonUSM && dstSharedUSM) {
        return TransferType::hostNonUsmToSharedUsm;
    }
    if (srcHostNonUSM && dstHostNonUSM) {
        return TransferType::hostNonUsmToHostNonUsm;
    }

    if (srcHostUSM && dstHostUSM) {
        return TransferType::hostUsmToHostUsm;
    }
    if (srcHostUSM && dstDeviceUSM) {
        return TransferType::hostUsmToDeviceUsm;
    }
    if (srcHostUSM && dstSharedUSM) {
        return TransferType::hostUsmToSharedUsm;
    }
    if (srcHostUSM && dstHostNonUSM) {
        return TransferType::hostUsmToHostNonUsm;
    }

    if (srcDeviceUSM && dstHostUSM) {
        return TransferType::deviceUsmToHostUsm;
    }
    if (srcDeviceUSM && dstDeviceUSM) {
        return TransferType::deviceUsmToDeviceUsm;
    }
    if (srcDeviceUSM && dstSharedUSM) {
        return TransferType::deviceUsmToSharedUsm;
    }
    if (srcDeviceUSM && dstHostNonUSM) {
        return TransferType::deviceUsmToHostNonUsm;
    }

    if (srcSharedUSM && dstHostUSM) {
        return TransferType::sharedUsmToHostUsm;
    }
    if (srcSharedUSM && dstDeviceUSM) {
        return TransferType::sharedUsmToDeviceUsm;
    }
    if (srcSharedUSM && dstSharedUSM) {
        return TransferType::sharedUsmToSharedUsm;
    }
    if (srcSharedUSM && dstHostNonUSM) {
        return TransferType::sharedUsmToHostNonUsm;
    }

    return TransferType::unknown;
}

template <GFXCORE_FAMILY gfxCoreFamily>
size_t CommandListCoreFamilyImmediate<gfxCoreFamily>::getCpuCopyThreshold(TransferType transferType, bool isHostPtrStaged) {
    const auto &productHelper = this->device->getProductHelper();
    size_t retVal = isHostPtrStaged ? productHelper.getCpuCopyThreshold(transferType) : productHelper.getCpuCopyThresholdForNonStagedHostPtr(transferType);

    if (transferType == TransferType::hostNonUsmToDeviceUsm && NEO::debugManager.flags.ExperimentalH2DCpuCopyThreshold.get() != -1) {
        retVal = NEO::debugManager.flags.ExperimentalH2DCpuCopyThreshold.get();
    } else if (transferType == TransferType::deviceUsmToHostNonUsm && NEO::debugManager.flags.ExperimentalD2HCpuCopyThreshold.get() != -1) {
        retVal = NEO::debugManager.flags.ExperimentalD2HCpuCopyThreshold.get();
    }

    return retVal;
}

template <GFXCORE_FAMILY gfxCoreFamily>
bool CommandListCoreFamilyImmediate<gfxCoreFamily>::isBarrierRequired() {
    return *getCsr(false)->getBarrierCountTagAddress() < getCsr(false)->peekBarrierCount();
}

template <GFXCORE_FAMILY gfxCoreFamily>
void CommandListCoreFamilyImmediate<gfxCoreFamily>::printKernelsPrintfOutput(bool hangDetected) {
    for (auto &kernelWeakPtr : this->printfKernelContainer) {
        std::lock_guard<std::mutex> lock(this->device->printfKernelMutex);
        if (!kernelWeakPtr.expired()) {
            kernelWeakPtr.lock()->printPrintfOutput(hangDetected);
        }
    }
    this->printfKernelContainer.clear();
}

template <GFXCORE_FAMILY gfxCoreFamily>
void CommandListCoreFamilyImmediate<gfxCoreFamily>::handlePostSyncPrintfAndAssert(bool hangDetected) {
    this->printKernelsPrintfOutput(hangDetected);
    this->checkAssert();
    {
        this->cmdQImmediate->printKernelsPrintfOutput(hangDetected);
        this->cmdQImmediate->checkAssert();
    }
};

template <GFXCORE_FAMILY gfxCoreFamily>
void CommandListCoreFamilyImmediate<gfxCoreFamily>::checkAssert() {
    if (this->hasKernelWithAssert()) {
        UNRECOVERABLE_IF(this->device->getNEODevice()->getRootDeviceEnvironment().assertHandler.get() == nullptr);
        this->device->getNEODevice()->getRootDeviceEnvironment().assertHandler->printAssertAndAbort();
    }
}

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t CommandListCoreFamilyImmediate<gfxCoreFamily>::synchronizeInOrderExecution(uint64_t timeout, bool copyOffloadSync) const {
    uint64_t timeDiff = 0;

    ze_result_t status = ZE_RESULT_NOT_READY;

    auto waitValue = inOrderExecInfo->getCounterValue();
    const auto hostCounterSlot = inOrderExecInfo->getLastSignalHostSlot();

    const auto waitStartTime = NEO::HostClock::getCurrentTimeInNs();
    auto lastHangCheckTime = waitStartTime;

    auto csr = copyOffloadSync ? this->cmdQImmediateCopyOffload[this->latestCopyOffloadQueueIndex]->getCsr() : getCsr(false);
    std::vector<NEO::CommandStreamReceiver::TimeType> previousCsrsLastHangCheckTimes(this->previousCsrsAwaitingCompletion.size(), lastHangCheckTime);

    const bool useHostSyncWaitpkgParams = !NEO::WaitUtils::ullsLightWaitpkgParamsActive;
    const int64_t waitpkgThresholdInMicroSeconds = useHostSyncWaitpkgParams ? NEO::WaitUtils::waitPkgThresholdForHostSyncInMicroSeconds : NEO::WaitUtils::waitPkgThresholdInMicroSeconds;

    do {
        if (auto hostCounterAllocation = inOrderExecInfo->getHostCounterAllocation(hostCounterSlot)) {
            csr->downloadAllocation(*hostCounterAllocation);
        } else {
            UNRECOVERABLE_IF(!inOrderExecInfo->getDeviceCounterAllocation());
            csr->downloadAllocation(*inOrderExecInfo->getDeviceCounterAllocation());
        }

        bool signaled = true;

        if (csr->getType() != NEO::CommandStreamReceiverType::aub) {
            const auto waitTimeInMicroSeconds = (this->queueThrottle == NEO::QueueThrottle::HIGH) ? 0u : timeDiff / 1000;
            const uint64_t waitpkgCounterValue = useHostSyncWaitpkgParams ? NEO::WaitUtils::getCounterValueForHostSync(waitTimeInMicroSeconds) : NEO::WaitUtils::waitpkgCounterValue;
            signaled = inOrderExecInfo->pollCounterCompletion(waitValue, inOrderExecInfo->getAllocationOffset(), hostCounterSlot, waitTimeInMicroSeconds, true,
                                                              waitpkgCounterValue, waitpkgThresholdInMicroSeconds);
        }

        if (signaled) {
            csr->pollForAubCompletion();
            status = ZE_RESULT_SUCCESS;
            break;
        }

        const auto hangCheckTime = NEO::HostClock::getCurrentTimeInNs();
        bool gpuHangDetected = csr->checkGpuHangDetected(hangCheckTime, lastHangCheckTime);
        for (size_t previousCsrIndex = 0; !gpuHangDetected && (previousCsrIndex < this->previousCsrsAwaitingCompletion.size()); previousCsrIndex++) {
            gpuHangDetected = this->previousCsrsAwaitingCompletion[previousCsrIndex].first->checkGpuHangDetected(hangCheckTime, previousCsrsLastHangCheckTimes[previousCsrIndex]);
        }
        if (gpuHangDetected) {
            status = ZE_RESULT_ERROR_DEVICE_LOST;
            break;
        }

        timeDiff = static_cast<uint64_t>(hangCheckTime - waitStartTime);
        if (timeout == 0) {
            break;
        }
    } while (timeDiff < timeout);

    return status;
}

template <GFXCORE_FAMILY gfxCoreFamily>
void CommandListCoreFamilyImmediate<gfxCoreFamily>::setupFlushMethod(const NEO::RootDeviceEnvironment &rootDeviceEnvironment) {
    if (L0GfxCoreHelper::useImmediateComputeFlushTask(rootDeviceEnvironment)) {

        if (this->isHeaplessModeEnabled()) {
            this->computeFlushMethod = &CommandListCoreFamilyImmediate<gfxCoreFamily>::flushImmediateRegularTaskHeapless;
        } else {

            this->computeFlushMethod = &CommandListCoreFamilyImmediate<gfxCoreFamily>::flushImmediateRegularTask;
        }
    }
}

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t CommandListCoreFamilyImmediate<gfxCoreFamily>::allocateOrReuseKernelPrivateMemoryIfNeeded(Kernel *kernel, uint32_t sizePerHwThread) {
    L0::KernelImp *kernelImp = static_cast<KernelImp *>(kernel);
    if (sizePerHwThread != 0U && kernelImp->getParentModule().shouldAllocatePrivateMemoryPerDispatch()) {
        auto ownership = getCsr(false)->obtainUniqueOwnership();
        return this->allocateOrReuseKernelPrivateMemory(kernel, sizePerHwThread, getCsr(false)->getOwnedPrivateAllocations());
    }
    return ZE_RESULT_SUCCESS;
}

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t CommandListCoreFamilyImmediate<gfxCoreFamily>::appendCommandLists(uint32_t numCommandLists, ze_command_list_handle_t *phCommandLists,
                                                                              ze_event_handle_t hSignalEvent, uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents,
                                                                              CommandListExecutionInternalOptions &internalOptions) {
    constexpr bool copyOffloadOperation = false;
    constexpr bool relaxedOrderingDispatch = false;
    constexpr bool requireTaskCountUpdate = true;
    constexpr bool hasStallingCmds = true;

    auto additionalSize = estimateAdditionalSizeAppendRegularCommandLists(numCommandLists, phCommandLists, internalOptions);
    auto spaceCheckStatus = checkAvailableSpace(numWaitEvents,
                                                relaxedOrderingDispatch,
                                                additionalSize + commonImmediateCommandSize,
                                                this->dispatchCmdListBatchBufferAsPrimary);
    if (spaceCheckStatus != ZE_RESULT_SUCCESS) {
        return spaceCheckStatus;
    }
    auto copyOffloadQueueStatus = this->cmdQImmediate->ensureCopyOffloadQueue(numCommandLists, phCommandLists);
    if (copyOffloadQueueStatus != ZE_RESULT_SUCCESS) {
        return copyOffloadQueueStatus;
    }
    auto mainAppendLock = this->cmdQImmediate->getCsr()->obtainUniqueOwnership();
    auto metricActivationStatus = this->device->activateMetricGroups();
    if (metricActivationStatus != ZE_RESULT_SUCCESS) {
        return metricActivationStatus;
    }

    bool copyEngineExecution = isCopyOnly(copyOffloadOperation);

    auto ret = ZE_RESULT_SUCCESS;

    CmdListWaitEventParameters waitEventsParameters = {
        .outWaitCmds = nullptr,
        .relaxedOrderingAllowed = relaxedOrderingDispatch,
        .trackDependencies = false,
        .waitForImplicitInOrderDependency = true,
        .skipAddingWaitEventsToResidency = false,
        .dualStreamCopyOffloadOperation = copyOffloadOperation,
    };
    ret = CommandListCoreFamily<gfxCoreFamily>::addEventsToCmdList(numWaitEvents, phWaitEvents,
                                                                   waitEventsParameters);
    if (ret != ZE_RESULT_SUCCESS) {
        return ret;
    }

    Event *signalEvent = nullptr;
    bool dcFlush = false;
    if (hSignalEvent) {
        signalEvent = Event::fromHandle(hSignalEvent);
        dcFlush = this->getDcFlushRequired(signalEvent->isFlushRequiredForSignal());
    }

    if (!this->handleCounterBasedEventOperations(signalEvent, false)) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    CommandListCoreFamily<gfxCoreFamily>::appendEventForProfiling(signalEvent,
                                                                  nullptr,
                                                                  true,
                                                                  false,
                                                                  false,
                                                                  copyEngineExecution);

    std::unique_lock<std::mutex> mainLockForIndirect;

    if (this->dispatchCmdListBatchBufferAsPrimary) {
        // check if wait event preamble or implicit synchronization is present and force bb start jump in queue, even when no queue's internal preamble is required
        if (this->commandContainer.getCommandStream()->getUsed() != this->cmdListCurrentStartOffset) {
            this->cmdQImmediate->triggerBbStartJump();
        }
    }
    internalOptions.performMigration = true;
    internalOptions.parentImmediateCommandlistLinearStream = this->commandContainer.getCommandStream();
    internalOptions.outerLockForIndirect = &mainLockForIndirect;

    ret = this->cmdQImmediate->executeCommandLists(numCommandLists, phCommandLists,
                                                   nullptr,
                                                   internalOptions);
    if (ret != ZE_RESULT_SUCCESS) {
        return ret;
    }

    this->isWalkerWithProfilingEnqueued |= this->cmdQImmediate->getAndClearIsWalkerWithProfilingEnqueued();
    for (uint32_t i = 0; i < numCommandLists; i++) {
        this->midThreadPreemptionKernelAppended |= CommandList::fromHandle(phCommandLists[i])->hasMidThreadPreemptionKernel();
        this->externalDependencyProgrammed |= CommandList::fromHandle(phCommandLists[i])->hasExternalDependency();
    }

    CommandListCoreFamily<gfxCoreFamily>::appendSignalEventPostWalker(signalEvent,
                                                                      nullptr,
                                                                      nullptr,
                                                                      false,
                                                                      false,
                                                                      copyEngineExecution);
    if (isInOrderExecutionEnabled()) {
        CommandListCoreFamily<gfxCoreFamily>::dispatchInOrderPostOperationBarrier(signalEvent,
                                                                                  dcFlush,
                                                                                  copyEngineExecution);
        CommandListCoreFamily<gfxCoreFamily>::appendSignalInOrderDependencyCounter(signalEvent,
                                                                                   copyOffloadOperation,
                                                                                   false,
                                                                                   false,
                                                                                   false);
    }

    CmdListHandleInOrderDependencyParams inOrderDependencyParams{
        .nonWalkerInOrderCmdsChaining = false,
        .copyOffloadOperation = copyOffloadOperation,
        .apiRequiredExternalGraphEvent = false};
    CommandListCoreFamily<gfxCoreFamily>::handleInOrderDependencyCounter(signalEvent, inOrderDependencyParams);

    auto retCode = flushImmediate(ret,
                                  true,
                                  hasStallingCmds,
                                  relaxedOrderingDispatch,
                                  NEO::AppendOperations::cmdList,
                                  copyOffloadOperation,
                                  hSignalEvent,
                                  requireTaskCountUpdate,
                                  &mainAppendLock,
                                  &mainLockForIndirect);
    this->cmdQImmediate->saveTagAndTaskCountForCommandLists(numCommandLists, phCommandLists, this->cmdQImmediate->getCsr()->getTagAllocation(), this->cmdQImmediate->getTaskCount());
    return retCode;
}

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t CommandListCoreFamilyImmediate<gfxCoreFamily>::stagingStatusToL0(const NEO::StagingTransferStatus &status) const {
    if (status.waitStatus == NEO::WaitStatus::gpuHang) {
        return ZE_RESULT_ERROR_DEVICE_LOST;
    }
    if (status.chunkCopyStatus == NEO::stagingBufferAllocationFailedStatus) {
        return ZE_RESULT_ERROR_OUT_OF_HOST_MEMORY;
    }
    return static_cast<ze_result_t>(status.chunkCopyStatus);
}

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t CommandListCoreFamilyImmediate<gfxCoreFamily>::appendStagingMemoryCopy(const CpuMemCopyInfo &cpuMemCopyInfo, ze_event_handle_t hSignalEvent, CmdListMemoryCopyParams &memoryCopyParams) {
    auto relaxedOrdering = memoryCopyParams.relaxedOrderingDispatch;
    bool hasStallingCmds = hasStallingCmdsForRelaxedOrdering(0, relaxedOrdering);
    bool isWriteToImageFromBuffer = false;
    memoryCopyParams.copyOffloadAllowed = this->isCopyOffloadEnabled() && this->isCopyOffloadForFillOrStagingPreferred(isWriteToImageFromBuffer);
    if (auto status = this->ensureDualStreamCsrInitialized(memoryCopyParams.copyOffloadAllowed); status != ZE_RESULT_SUCCESS) {
        return status;
    }

    Event *event = Event::fromHandle(hSignalEvent);
    auto isRead = cpuMemCopyInfo.dstAllocInfo.svmAlloc == nullptr;
    auto isSingleTransfer = cpuMemCopyInfo.size <= NEO::getDefaultStagingBufferSize();
    NEO::ChunkCopyFunction chunkCopy = [&](void *stagingBuffer, void *usmBuffer, size_t chunkSize) -> int32_t {
        auto spaceCheckStatus = checkAvailableSpace(0, relaxedOrdering, commonImmediateCommandSize, false, true);
        if (spaceCheckStatus != ZE_RESULT_SUCCESS) {
            return spaceCheckStatus;
        }
        auto chunkSrc = stagingBuffer;
        auto chunkDst = usmBuffer;
        auto isFirstTransfer = (chunkDst == cpuMemCopyInfo.dstPtr);
        auto isLastTransfer = ptrOffset(chunkDst, chunkSize) == ptrOffset(cpuMemCopyInfo.dstPtr, cpuMemCopyInfo.size);
        if (isRead) {
            std::swap(chunkSrc, chunkDst);
            isFirstTransfer = (chunkSrc == cpuMemCopyInfo.srcPtr);
            isLastTransfer = ptrOffset(chunkSrc, chunkSize) == ptrOffset(cpuMemCopyInfo.srcPtr, cpuMemCopyInfo.size);
        }

        if (isFirstTransfer && !isSingleTransfer) {
            this->appendEventForProfiling(event, nullptr, true, false, false, isCopyOnly(memoryCopyParams.copyOffloadAllowed));
        }
        auto ret = CommandListCoreFamily<gfxCoreFamily>::appendMemoryCopy(chunkDst, chunkSrc, chunkSize, isSingleTransfer ? hSignalEvent : nullptr,
                                                                          0, nullptr, memoryCopyParams);
        if (ret != ZE_RESULT_SUCCESS) {
            return ret;
        }

        if (isLastTransfer && !isSingleTransfer) {
            this->appendEventForProfiling(event, nullptr, false, false, false, isCopyOnly(memoryCopyParams.copyOffloadAllowed));
            if (event && (event->isInterruptModeEnabled() || event->isSignalWithUserInterrupt())) {
                NEO::EncodeUserInterrupt<GfxFamily>::encode(*this->commandContainer.getCommandStream());
            }
            if (Event::isAggregatedEvent(event)) {
                this->appendSignalAggregatedEventAtomic(*event, isCopyOnly(memoryCopyParams.copyOffloadAllowed), 0);
            }
        }
        ret = flushImmediate(ret, true, hasStallingCmds, relaxedOrdering,
                             NEO::AppendOperations::kernel, memoryCopyParams.copyOffloadAllowed, hSignalEvent, true, nullptr, nullptr);
        return ret;
    };

    if (!isSingleTransfer && !this->handleCounterBasedEventOperations(event, false)) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }
    auto stagingBufferManager = this->getDevice()->getDriverHandle()->getStagingBufferManager();
    this->csrReassignmentSuspended = true;
    auto ret = stagingStatusToL0(stagingBufferManager->performCopy(cpuMemCopyInfo.dstPtr, cpuMemCopyInfo.srcPtr, cpuMemCopyInfo.size, chunkCopy, getCsr(memoryCopyParams.copyOffloadAllowed), isRead, this->queueThrottle));
    if (ret == ZE_RESULT_SUCCESS) {
        ret = handlePostStagingTransferSync(event, isSingleTransfer, hSignalEvent, relaxedOrdering);
    }
    this->csrReassignmentSuspended = false;
    return ret;
}

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t CommandListCoreFamilyImmediate<gfxCoreFamily>::handlePostStagingTransferSync(Event *event, bool isSingleTransfer, ze_event_handle_t hSignalEvent, bool relaxedOrdering) {
    ze_result_t ret = ZE_RESULT_SUCCESS;
    if (event && !isSingleTransfer) {
        if (this->isInOrderExecutionEnabled()) {
            ret = this->flushInOrderCounterSignal();
            if (ret != ZE_RESULT_SUCCESS) {
                return ret;
            }
        }
        if (event->isCounterBased() && event->getInOrderIncrementValue(this->partitionCount) == 0) {
            this->assignInOrderExecInfoToEvent(event, false);
        } else if (!event->isCounterBased() && !event->isEventTimestampFlagSet()) {
            CmdListWaitEventParameters waitEventsParameters = {
                .outWaitCmds = nullptr,
                .relaxedOrderingAllowed = relaxedOrdering,
                .trackDependencies = true,
                .waitForImplicitInOrderDependency = true,
                .skipAddingWaitEventsToResidency = false,
                .dualStreamCopyOffloadOperation = false,
            };
            CmdListSignalEventParameters signalEventParameters = {
                .relaxedOrderingDispatch = false};
            ret = this->appendBarrier(hSignalEvent, 0, nullptr, waitEventsParameters, signalEventParameters);
        }
    }
    return ret;
}

template <GFXCORE_FAMILY gfxCoreFamily>
bool CommandListCoreFamilyImmediate<gfxCoreFamily>::isStagingAllowedForCopy(const CpuMemCopyInfo &cpuMemCopyInfo) {
    if (!this->stagingCopiesAllowed) {
        return false;
    }
    if (this->isSharedSystemEnabled()) {
        return false;
    }
    if (cpuMemCopyInfo.dstIsImportedHostPtr || cpuMemCopyInfo.srcIsImportedHostPtr) {
        return false;
    }
    if (cpuMemCopyInfo.dstIsPartialOverlapNonUsmHostPtr || cpuMemCopyInfo.srcIsPartialOverlapNonUsmHostPtr) {
        return false;
    }
    auto stagingBufferManager = this->getDevice()->getDriverHandle()->getStagingBufferManager();
    return stagingBufferManager->isStagingEnabled(*this->getDevice()->getNEODevice());
}

template <GFXCORE_FAMILY gfxCoreFamily>
bool CommandListCoreFamilyImmediate<gfxCoreFamily>::isValidForStagingTransfer(const CpuMemCopyInfo &cpuMemCopyInfo, uint32_t numWaitEvents) {
    if (!isStagingAllowedForCopy(cpuMemCopyInfo)) {
        return false;
    }
    auto neoDevice = this->getDevice()->getNEODevice();
    auto stagingBufferManager = this->getDevice()->getDriverHandle()->getStagingBufferManager();
    const bool hasDependencies = numWaitEvents > 0 || hasPendingStagingDependency();
    return stagingBufferManager->isValidForCopy(*neoDevice, cpuMemCopyInfo.dstPtr, cpuMemCopyInfo.srcPtr, cpuMemCopyInfo.size, hasDependencies);
}

template <GFXCORE_FAMILY gfxCoreFamily>
bool CommandListCoreFamilyImmediate<gfxCoreFamily>::isHostPtrStagedForCopy(const CpuMemCopyInfo &cpuMemCopyInfo, const void *hostPtr, uint32_t numWaitEvents) {
    if (!isStagingAllowedForCopy(cpuMemCopyInfo)) {
        return false;
    }
    auto neoDevice = this->getDevice()->getNEODevice();
    auto stagingBufferManager = this->getDevice()->getDriverHandle()->getStagingBufferManager();
    const bool hasDependencies = numWaitEvents > 0 || hasPendingStagingDependency();
    return stagingBufferManager->isStagingPossible(*neoDevice, hostPtr, cpuMemCopyInfo.size, hasDependencies);
}

template <GFXCORE_FAMILY gfxCoreFamily>
bool CommandListCoreFamilyImmediate<gfxCoreFamily>::hasDependenciesForStaging(uint32_t numWaitEvents) const {
    if (numWaitEvents > 0) {
        return true;
    }
    return this->device->getNEODevice()->areSharedSystemAllocationsAllowed() && (this->hasPendingInOrderWork() || this->dependenciesPresent);
}

template <GFXCORE_FAMILY gfxCoreFamily>
bool CommandListCoreFamilyImmediate<gfxCoreFamily>::isValidForStagingImageTransfer(const void *ptr, size_t size, uint32_t numWaitEvents) {
    if (!this->stagingCopiesAllowed) {
        return false;
    }
    if (this->isSharedSystemEnabled()) {
        return false;
    }
    auto stagingBufferManager = this->getDevice()->getDriverHandle()->getStagingBufferManager();
    auto neoDevice = this->getDevice()->getNEODevice();
    if (!stagingBufferManager->isStagingEnabled(*neoDevice)) {
        return false;
    }
    const bool hasDependencies = hasDependenciesForStaging(numWaitEvents) || hasPendingStagingDependency();
    return stagingBufferManager->isValidForStagingTransfer(*neoDevice, ptr, size, hasDependencies);
}

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t CommandListCoreFamilyImmediate<gfxCoreFamily>::appendStagingImageTransfer(
    ze_image_handle_t hImage, const void *ptr, const ze_image_region_t *pRegion, size_t rowPitch, size_t slicePitch, bool isRead,
    ze_event_handle_t hSignalEvent, CmdListMemoryCopyParams &memoryCopyParams) {
    auto relaxedOrdering = memoryCopyParams.relaxedOrderingDispatch;
    bool hasStallingCmds = hasStallingCmdsForRelaxedOrdering(0, relaxedOrdering);

    Event *event = Event::fromHandle(hSignalEvent);
    this->addToMappedEventList(event);

    auto image = Image::fromHandle(hImage);
    const auto &imgInfo = image->getImageInfo();
    const auto bytesPerPixel = static_cast<uint32_t>(Image::getHostElementSize(imgInfo.surfaceFormat->imageElementSizeInBytes, image->isMimickedImage()));

    // Must match decision made by chunk copy, so that staging buffers are tracked on the same CSR as chunks are flushed to
    bool imageToBuffer = isRead || imgInfo.imgDesc.imageType == NEO::ImageType::image1DBuffer;
    memoryCopyParams.copyOffloadAllowed = this->canUseCopyEngineForImageTransfer(image) && this->imageCopyOffloadAllowed &&
                                          this->isCopyOffloadAllowed(nullptr, image->getAllocation(), false, imageToBuffer, imgInfo.imgDesc.numMipLevels) &&
                                          this->isCopyOffloadForFillOrStagingPreferred(imageToBuffer);
    if (auto status = this->ensureDualStreamCsrInitialized(memoryCopyParams.copyOffloadAllowed); status != ZE_RESULT_SUCCESS) {
        return status;
    }

    size_t globalOrigin[3] = {pRegion->originX, pRegion->originY, pRegion->originZ};
    size_t globalRegion[3] = {pRegion->width, pRegion->height, pRegion->depth};

    uint32_t resolvedRowPitch = static_cast<uint32_t>(rowPitch);
    uint64_t resolvedSlicePitch = slicePitch;
    uint64_t bufferSize = 0;
    this->resolveImagePitchesAndBufferSize(image, pRegion, resolvedRowPitch, resolvedSlicePitch, bufferSize);
    rowPitch = resolvedRowPitch;
    slicePitch = resolvedSlicePitch;

    const auto stagingBufferSize = NEO::getDefaultStagingBufferSize();
    auto fillRegion = [](ze_image_region_t &imgRegion, const size_t *origin, const size_t *region) {
        imgRegion.originX = static_cast<uint32_t>(origin[0]);
        imgRegion.originY = static_cast<uint32_t>(origin[1]);
        imgRegion.originZ = static_cast<uint32_t>(origin[2]);
        imgRegion.width = static_cast<uint32_t>(region[0]);
        imgRegion.height = static_cast<uint32_t>(region[1]);
        imgRegion.depth = static_cast<uint32_t>(region[2]);
    };

    auto isSingleTransfer = (static_cast<uint64_t>(pRegion->height) * rowPitch <= stagingBufferSize) &&
                            (static_cast<uint64_t>(pRegion->depth) * slicePitch <= stagingBufferSize);
    NEO::ChunkTransferImageFunc chunkTransfer = [&](void *stagingBuffer, const size_t *origin, const size_t *region) -> int32_t {
        ze_image_region_mip_level_exp_desc_t chunkRegion = {};
        fillRegion(chunkRegion, origin, region);
        chunkRegion.mipLevel = getRegionMipLevel(pRegion, imgInfo.imgDesc.numMipLevels);

        auto spaceCheckStatus = checkAvailableSpace(0, relaxedOrdering, estimateCommandSizeForImageCopyBlit(hImage, &chunkRegion), false, true);
        if (spaceCheckStatus != ZE_RESULT_SUCCESS) {
            return spaceCheckStatus;
        }

        auto isFirstTransfer = (globalOrigin[1] == origin[1] && globalOrigin[2] == origin[2]);
        auto isLastTransfer = (globalOrigin[1] + globalRegion[1] == origin[1] + region[1]) &&
                              (globalOrigin[2] + globalRegion[2] == origin[2] + region[2]);

        if (isFirstTransfer && !isSingleTransfer) {
            this->appendEventForProfiling(event, nullptr, true, false, false, isCopyOnly(memoryCopyParams.copyOffloadAllowed));
        }

        ze_result_t ret;
        if (isRead) {
            ret = CommandListCoreFamily<gfxCoreFamily>::appendImageCopyToMemoryExt(stagingBuffer, hImage, &chunkRegion, resolvedRowPitch, static_cast<uint32_t>(resolvedSlicePitch),
                                                                                   isSingleTransfer ? hSignalEvent : nullptr, 0, nullptr, memoryCopyParams);
        } else {
            ret = CommandListCoreFamily<gfxCoreFamily>::appendImageCopyFromMemoryExt(hImage, stagingBuffer, &chunkRegion, resolvedRowPitch, static_cast<uint32_t>(resolvedSlicePitch),
                                                                                     isSingleTransfer ? hSignalEvent : nullptr, 0, nullptr, memoryCopyParams);
        }

        if (ret != ZE_RESULT_SUCCESS) {
            return ret;
        }

        if (isLastTransfer && !isSingleTransfer) {
            this->appendEventForProfiling(event, nullptr, false, false, false, isCopyOnly(memoryCopyParams.copyOffloadAllowed));
            if (event && (event->isInterruptModeEnabled() || event->isSignalWithUserInterrupt())) {
                NEO::EncodeUserInterrupt<GfxFamily>::encode(*this->commandContainer.getCommandStream());
            }
            if (Event::isAggregatedEvent(event)) {
                this->appendSignalAggregatedEventAtomic(*event, isCopyOnly(memoryCopyParams.copyOffloadAllowed), 0);
            }
        }

        ret = flushImmediate(ret, true, hasStallingCmds, relaxedOrdering, NEO::AppendOperations::kernel, memoryCopyParams.copyOffloadAllowed, hSignalEvent, true, nullptr, nullptr);
        return ret;
    };

    if (!isSingleTransfer && !this->handleCounterBasedEventOperations(event, false)) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    auto stagingBufferManager = this->getDevice()->getDriverHandle()->getStagingBufferManager();
    this->csrReassignmentSuspended = true;
    auto ret = stagingStatusToL0(stagingBufferManager->performImageTransfer(ptr, globalOrigin, globalRegion, rowPitch, slicePitch, bytesPerPixel, false, chunkTransfer, getCsr(memoryCopyParams.copyOffloadAllowed), isRead, this->queueThrottle));
    if (ret == ZE_RESULT_SUCCESS) {
        ret = handlePostStagingTransferSync(event, isSingleTransfer, hSignalEvent, relaxedOrdering);
    }
    this->csrReassignmentSuspended = false;
    return ret;
}

template <GFXCORE_FAMILY gfxCoreFamily>
size_t CommandListCoreFamilyImmediate<gfxCoreFamily>::estimateAdditionalSizeAppendRegularCommandLists(uint32_t numCommandLists, ze_command_list_handle_t *phCommandLists, CommandListExecutionInternalOptions &internalOptions) {
    size_t additionalSize = 0;
    const bool patchPreambleEnabled = this->cmdQImmediate &&
                                      (this->cmdQImmediate->getPatchingPreamble() ||
                                       std::any_of(phCommandLists, phCommandLists + numCommandLists, [](ze_command_list_handle_t hCmdList) { return CommandList::fromHandle(hCmdList)->isPatchPreambleEnabled(); }));
    if (patchPreambleEnabled) {
        constexpr size_t bbStartSize = NEO::EncodeBatchBufferStartOrEnd<GfxFamily>::getBatchBufferStartSize();
        size_t singleBbStartEncodeSize = NEO::EncodeDataMemory<GfxFamily>::getCommandSizeForEncode(bbStartSize);
        additionalSize = singleBbStartEncodeSize * numCommandLists;

        for (uint32_t i = 0; i < numCommandLists; i++) {
            auto cmdList = CommandList::fromHandle(phCommandLists[i]);

            additionalSize += cmdList->getHostFunctionsPatchSize();
            additionalSize += cmdList->getAsyncPatchlistPatchSize();
            additionalSize += cmdList->getActiveScratchPatchElemsPatchSize();
            additionalSize += cmdList->getFrontEndPatchSize();
            additionalSize += cmdList->getTotalNoopSpacePatchSize();
        }
        if (internalOptions.countersCrossSyncContainer != nullptr) {
            auto cmdQHw = static_cast<CommandQueueHw<gfxCoreFamily> *>(this->cmdQImmediate);
            additionalSize += cmdQHw->estimatePatchPreambleCrossSyncSize(internalOptions.countersCrossSyncContainer->patchPreambleCrossSyncList.size());
            // for immediate command list driver needs high-level estimate for bb_start: each command list will have the jump - here its better to have little overestimate
            additionalSize += bbStartSize * numCommandLists;

            // for immediate command list driver needs high-level estimate immediate completion cross-sync
            additionalSize += cmdQHw->estimateSingleImmediateCompletionCrossSyncSize(internalOptions.countersCrossSyncContainer->immediateCompletionCrossSyncList.size(), this->partitionCount);

            additionalSize += cmdQHw->estimatePatchPreambleBarrierSize(*internalOptions.countersCrossSyncContainer);
        }
    }

    if (NEO::debugManager.flags.PauseOnEnqueue.get() != -1 || NEO::debugManager.flags.PauseOnBlitCopy.get() != -1) [[unlikely]] {
        const auto &rootDeviceEnvironment = this->device->getNEODevice()->getRootDeviceEnvironment();
        additionalSize += 2 * NEO::EncodeDebugPause<GfxFamily>::getSize(rootDeviceEnvironment, this->isCopyOnly(false)) + NEO::EncodeBatchBufferStartOrEnd<GfxFamily>::getBatchBufferStartSize();
    }
    return additionalSize;
}

template <GFXCORE_FAMILY gfxCoreFamily>
bool CommandListCoreFamilyImmediate<gfxCoreFamily>::isRelaxedOrderingDispatchAllowed(uint32_t numWaitEvents, bool copyOffload) {
    return false;
}

template <GFXCORE_FAMILY gfxCoreFamily>
void CommandListCoreFamilyImmediate<gfxCoreFamily>::obtainAllocData(CpuMemCopyInfo &cpuMemCopyInfo, bool copyOffload, const std::optional<NEO::SvmAllocationData *> &dstSvmAlloc) {
    this->device->getDriverHandle()->findAllocationDataForRange(const_cast<void *>(cpuMemCopyInfo.srcPtr), cpuMemCopyInfo.size, cpuMemCopyInfo.srcAllocInfo.svmAlloc);
    if (dstSvmAlloc.has_value()) {
        cpuMemCopyInfo.dstAllocInfo.svmAlloc = dstSvmAlloc.value();
    } else {
        this->device->getDriverHandle()->findAllocationDataForRange(cpuMemCopyInfo.dstPtr, cpuMemCopyInfo.size, cpuMemCopyInfo.dstAllocInfo.svmAlloc);
    }

    if (cpuMemCopyInfo.srcAllocInfo.svmAlloc == nullptr) {
        auto hostAlloc = this->device->getDriverHandle()->findHostPointerAllocation(cpuMemCopyInfo.srcPtr, cpuMemCopyInfo.size, this->device->getRootDeviceIndex());
        if (hostAlloc != nullptr) {
            cpuMemCopyInfo.srcIsImportedHostPtr = true;
            cpuMemCopyInfo.srcAllocInfo.importedHostAlloc = hostAlloc;
        } else {
            auto cachedAlloc = this->getAllocationFromHostPtrMap(cpuMemCopyInfo.srcPtr, cpuMemCopyInfo.size, copyOffload, &cpuMemCopyInfo.srcIsPartialOverlapNonUsmHostPtr);
            cpuMemCopyInfo.srcIsImportedHostPtr = cachedAlloc != nullptr;
            cpuMemCopyInfo.srcAllocInfo.cachedHostAlloc = cachedAlloc;
        }
    }

    if (cpuMemCopyInfo.dstAllocInfo.svmAlloc == nullptr) {
        auto hostAlloc = this->device->getDriverHandle()->findHostPointerAllocation(cpuMemCopyInfo.dstPtr, cpuMemCopyInfo.size, this->device->getRootDeviceIndex());
        if (hostAlloc != nullptr) {
            cpuMemCopyInfo.dstIsImportedHostPtr = true;
            cpuMemCopyInfo.dstAllocInfo.importedHostAlloc = hostAlloc;
        } else {
            auto cachedAlloc = this->getAllocationFromHostPtrMap(cpuMemCopyInfo.dstPtr, cpuMemCopyInfo.size, copyOffload, &cpuMemCopyInfo.dstIsPartialOverlapNonUsmHostPtr, true);
            cpuMemCopyInfo.dstIsImportedHostPtr = cachedAlloc != nullptr;
            cpuMemCopyInfo.dstAllocInfo.cachedHostAlloc = cachedAlloc;
        }
    }
}

} // namespace L0
