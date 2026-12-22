/*
 * Copyright (C) 2021-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/command_container/encode_surface_state.h"
#include "shared/source/command_container/implicit_scaling.h"
#include "shared/source/command_stream/command_stream_receiver.h"
#include "shared/source/command_stream/scratch_space_controller.h"
#include "shared/source/helpers/cache_flush_xehp_and_later.inl"
#include "shared/source/helpers/flush_caches_bitmask.h"
#include "shared/source/helpers/pause_on_gpu_properties.h"
#include "shared/source/indirect_heap/indirect_heap.h"
#include "shared/source/program/kernel_info.h"
#include "shared/source/unified_memory/unified_memory.h"
#include "shared/source/utilities/software_tags_manager.h"
#include "shared/source/utilities/tag_allocator.h"

#include "level_zero/core/source/cmdlist/cmdlist_hw.h"
#include "level_zero/core/source/device/device.h"
#include "level_zero/core/source/driver/driver_handle.h"
#include "level_zero/core/source/event/event.h"
#include "level_zero/core/source/gfx_core_helpers/l0_gfx_core_helper.h"
#include "level_zero/core/source/kernel/kernel_imp.h"
#include "level_zero/core/source/module/module_imp.h"

#include "encode_dispatch_kernel_args_ext.h"
#include "encode_surface_state_args.h"

namespace L0 {

template <GFXCORE_FAMILY gfxCoreFamily>
size_t CommandListCoreFamily<gfxCoreFamily>::getReserveSshSize() {
    return this->device->getNEODevice()->getDefaultEngine().commandStreamReceiver->getScratchSpaceController()->getReservedSshSize();
}

template <GFXCORE_FAMILY gfxCoreFamily>
bool CommandListCoreFamily<gfxCoreFamily>::isInOrderNonWalkerSignalingRequired(const Event *event) const {
    return this->isInOrderNonWalkerSignalingRequired(event, event && this->compactL3FlushEvent(this->getDcFlushRequired(this->isEventFlushRequiredForSignal(event))));
}

template <GFXCORE_FAMILY gfxCoreFamily>
bool CommandListCoreFamily<gfxCoreFamily>::isInOrderNonWalkerSignalingRequired(const Event *event, bool compactL3FlushSignal) const {
    if (!event) {
        return false;
    }

    const bool inOrderRequired = !this->duplicatedInOrderCounterStorageEnabled &&
                                 (event->isEventTimestampFlagSet() || !event->isCounterBased());

    const bool profilingCounterBasedEvent = this->heaplessModeEnabled && this->dcFlushSupport &&
                                            event->isCounterBased() && event->isEventTimestampFlagSet() &&
                                            !event->isExternalEvent() && !Event::isAggregatedEvent(event) && !event->isIpcImported();

    return compactL3FlushSignal || inOrderRequired || profilingCounterBasedEvent;
}

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t CommandListCoreFamily<gfxCoreFamily>::appendLaunchKernelWithParams(Kernel *kernel, const ze_group_count_t &threadGroupDimensions, Event *event,
                                                                               CmdListKernelLaunchParams &launchParams) {

    auto perfCounterNode = (event != nullptr && !launchParams.makeKernelCommandView)
                               ? event->getPerfCounterNode()
                               : nullptr;
    auto perfCounters = (perfCounterNode != nullptr)
                            ? this->device->getNEODevice()->getPerformanceCounters()
                            : nullptr;
    const bool dispatchPerfCounters = perfCounters != nullptr && perfCounterNode != nullptr;
    const bool signalEventAfterPerfCountersQueryEnd = dispatchPerfCounters && (!event->isCounterBased() || event->isEventTimestampFlagSet());
    const bool signalCounterAfterPerfCountersQueryEnd = dispatchPerfCounters && event->isCounterBased() && !event->isEventTimestampFlagSet();

    const bool compactL3FlushSignal = event && this->compactL3FlushEvent(this->getDcFlushRequired(this->isEventFlushRequiredForSignal(event)));
    launchParams.inOrderNonWalkerSignalingRequired = this->isInOrderNonWalkerSignalingRequired(event, compactL3FlushSignal) || signalEventAfterPerfCountersQueryEnd;

    if (!launchParams.makeKernelCommandView && NEO::debugManager.flags.ForcePipeControlPriorToWalker.get()) [[unlikely]] {
        NEO::PipeControlArgs args;
        NEO::MemorySynchronizationCommands<GfxFamily>::addSingleBarrier(*commandContainer.getCommandStream(), args);
    }

    NEO::Device *neoDevice = device->getNEODevice();
    const auto deviceHandle = device->getDriverHandle();

    UNRECOVERABLE_IF(kernel == nullptr);
    const auto kernelImmutableData = kernel->getImmutableData();
    auto &kernelDescriptor = kernel->getKernelDescriptor();
    if (kernelDescriptor.kernelAttributes.flags.isInvalid) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    KernelImp *kernelImp = static_cast<KernelImp *>(kernel);
    if (this->cmdListHeapAddressModel == NEO::HeapAddressModel::globalStateless) {
        if (kernelImp->checkKernelContainsStatefulAccess()) {
            return ZE_RESULT_ERROR_INVALID_ARGUMENT;
        }
    }

    const bool kernelUsesRayTracing = kernelImp->usesRayTracing();
    if (kernelUsesRayTracing) [[unlikely]] {
        NEO::GraphicsAllocation *memoryBackedBuffer = device->getNEODevice()->getRTMemoryBackedBuffer();
        if (memoryBackedBuffer == nullptr) {
            return ZE_RESULT_ERROR_UNINITIALIZED;
        }
    }

    // When the kernel's module carries an L1 cache policy override (native binary whose zeinfo policy
    // mismatched the driver default and could not be rebuilt), program SBA with the module's policy.
    // Modules without an override fall back to the driver default so a module's policy does not leak
    // onto kernels dispatched afterwards from modules that declare no policy.
    if (auto l1CachePolicyOverride = static_cast<const ModuleImp &>(kernelImp->getParentModule()).getL1CachePolicyOverride(); l1CachePolicyOverride.has_value()) {
        this->l1CachePolicyData.setCachingPolicy(l1CachePolicyOverride.value());
    } else {
        this->l1CachePolicyData.resetCachingPolicy();
    }

    auto kernelInfo = kernelImmutableData->getKernelInfo();

    NEO::IndirectHeap *ssh = nullptr;
    NEO::IndirectHeap *dsh = nullptr;

    DBG_LOG(PrintDispatchParameters, "Kernel: ", kernelInfo->kernelDescriptor.kernelMetadata.kernelName,
            ", Group size: ", kernel->getGroupSize()[0], ", ", kernel->getGroupSize()[1], ", ", kernel->getGroupSize()[2],
            ", Group count: ", threadGroupDimensions.groupCountX, ", ", threadGroupDimensions.groupCountY, ", ", threadGroupDimensions.groupCountZ,
            ", SIMD: ", kernelInfo->getMaxSimdSize());

    bool kernelNeedsImplicitArgs = kernel->getImplicitArgs() != nullptr;
    bool needScratchSpace = false;
    bool kernelNeedsScratchSpace = false;
    if (!launchParams.makeKernelCommandView) {
        for (uint32_t slotId = 0u; slotId < 2; slotId++) {
            auto currentPerThreadScratchSize = kernelDescriptor.kernelAttributes.perThreadScratchSize[slotId];
            if (launchParams.externalPerThreadScratchSize[slotId] > currentPerThreadScratchSize) {
                currentPerThreadScratchSize = launchParams.externalPerThreadScratchSize[slotId];
            }
            if (currentPerThreadScratchSize > commandListPerThreadScratchSize[slotId]) {
                commandListPerThreadScratchSize[slotId] = currentPerThreadScratchSize;
            }
            if (commandListPerThreadScratchSize[slotId] > 0) {
                needScratchSpace = true;
            }
            if (currentPerThreadScratchSize > 0) {
                kernelNeedsScratchSpace = true;
            }
        }

        auto requiredSshSize = kernel->getSurfaceStateHeapDataSize();
        if ((this->cmdListHeapAddressModel == NEO::HeapAddressModel::privateHeaps) && (requiredSshSize > 0 || needScratchSpace)) {
            if (!this->immediateCmdListHeapSharing && neoDevice->getBindlessHeapsHelper()) {
                commandContainer.prepareBindfulSsh();
                commandContainer.getHeapWithRequiredSizeAndAlignment(NEO::HeapType::surfaceState, requiredSshSize, NEO::EncodeDispatchKernel<GfxFamily>::getDefaultSshAlignment());
            }
        }

        if ((this->immediateCmdListHeapSharing || this->stateBaseAddressTracking) &&
            (this->cmdListHeapAddressModel == NEO::HeapAddressModel::privateHeaps)) {

            auto &sshReserveConfig = commandContainer.getSurfaceStateHeapReserve();
            NEO::HeapReserveArguments sshReserveArgs = {sshReserveConfig.indirectHeapReservation,
                                                        NEO::EncodeDispatchKernel<GfxFamily>::getSizeRequiredSsh(*kernelInfo),
                                                        NEO::EncodeDispatchKernel<GfxFamily>::getDefaultSshAlignment()};

            // update SSH size - when global bindless addressing is used, kernel args may not require ssh space
            if (requiredSshSize == 0) {
                sshReserveArgs.size = 0;
            }

            NEO::HeapReserveArguments dshReserveArgs = {};
            if (this->dynamicHeapRequired) {
                auto &dshReserveConfig = commandContainer.getDynamicStateHeapReserve();
                dshReserveArgs = {
                    dshReserveConfig.indirectHeapReservation,
                    NEO::EncodeDispatchKernel<GfxFamily>::getSizeRequiredDsh(kernelDescriptor, 0),
                    NEO::EncodeDispatchKernel<GfxFamily>::getDefaultDshAlignment()};
            }

            const bool heapReservationRequired = !this->heaplessModeEnabled || !this->immediateCmdListHeapSharing || sshReserveArgs.size > 0 ||
                                                 dshReserveArgs.size > 0 || needScratchSpace || this->device->getL0Debugger() != nullptr;
            if (heapReservationRequired) {
                commandContainer.reserveSpaceForDispatch(
                    sshReserveArgs,
                    dshReserveArgs, this->dynamicHeapRequired);

                ssh = sshReserveArgs.indirectHeapReservation;
                dsh = dshReserveArgs.indirectHeapReservation;
            } else if (!this->sharedHeapReservationsValid) {
                for (auto reservation : {sshReserveConfig.indirectHeapReservation, commandContainer.getDynamicStateHeapReserve().indirectHeapReservation}) {
                    reservation->replaceGraphicsAllocation(nullptr);
                    reservation->replaceBuffer(nullptr, 0);
                }
            }
            this->sharedHeapReservationsValid = true;
        }
    }

    auto kernelPreemptionMode = obtainKernelPreemptionMode(kernel);
    this->midThreadPreemptionKernelAppended |= (kernelPreemptionMode == NEO::PreemptionMode::MidThread);

    auto result = this->patchKernelProperties(launchParams, *kernel, threadGroupDimensions);
    if (result != ZE_RESULT_SUCCESS) {
        return result;
    }

    uint64_t eventAddress = 0;
    bool isTimestampEvent = false;
    bool isFlushL3AfterPostSync = false;
    bool isHostSignalScopeEvent = launchParams.isHostSignalScopeEvent;
    bool interruptEvent = false;
    Event *compactEvent = nullptr;
    if (event && !launchParams.makeKernelCommandView) {
        if (kernel->getPrintfBufferAllocation() != nullptr) {
            auto module = static_cast<const ModuleImp *>(&static_cast<KernelImp *>(kernel)->getParentModule());
            event->setKernelForPrintf(module->getPrintfKernelWeakPtr(kernel->toHandle()));
            event->setKernelWithPrintfDeviceMutex(kernel->getDevicePrintfKernelMutex());
        }
        isHostSignalScopeEvent = event->isSignalScope(ZE_EVENT_SCOPE_FLAG_HOST);
        if (signalEventAfterPerfCountersQueryEnd || compactL3FlushSignal) {
            compactEvent = event;
        } else {
            NEO::GraphicsAllocation *eventPoolAlloc = event->getAllocation(this->device);

            if (eventPoolAlloc && !signalCounterAfterPerfCountersQueryEnd) {
                if (!launchParams.omitAddingEventResidency) {
                    commandContainer.addToResidencyContainer(eventPoolAlloc);
                }
                eventAddress = event->getPacketAddress(this->device);
                isTimestampEvent = event->isEventTimestampFlagSet();
            }
            isFlushL3AfterPostSync = isHostSignalScopeEvent && this->l3FlushAfterPostSyncEnabled && !launchParams.isKernelSplitOperation;
            interruptEvent = event->isInterruptModeEnabled();
        }
    }

    constexpr bool l3FlushAfterWalkerSupported = checkIfAllocationImportedRequired();
    bool isKernelUsingSystemAllocation = false;
    bool isKernelUsingExternalAllocation = false;

    const bool externalAllocationScanRequired = l3FlushAfterWalkerSupported && isHostSignalScopeEvent && this->l3FlushAfterPostSyncEnabled;
    const bool systemAllocationScanRequired = isHostSignalScopeEvent && (this->systemMemoryFenceInPostSyncRequired || externalAllocationScanRequired);

    if (!launchParams.isBuiltInKernel) {
        if (!launchParams.makeKernelCommandView) {
            const auto &kernelState = kernelImp->getPrivateState();
            if (systemAllocationScanRequired) {
                isKernelUsingSystemAllocation = kernelState.execInfoUsesSystemMemory || CommandList::isKernelUsingSystemMemory(*kernelImp, this->sharedSystemAllocationsAllowed);
            }
            if (externalAllocationScanRequired) {
                isKernelUsingExternalAllocation = kernelState.execInfoUsesImportedAllocation || this->containsExternalAllocation(kernel->getArgumentsResidencyContainer());
            }
        }
    } else {
        isKernelUsingSystemAllocation = launchParams.isDestinationAllocationInSystemMemory;
        if constexpr (l3FlushAfterWalkerSupported) {
            isKernelUsingExternalAllocation = launchParams.isDestinationAllocationImported;
        }
    }

    if (kernel->hasIndirectAllocationsAllowed()) {
        UnifiedMemoryControls unifiedMemoryControls = kernel->getUnifiedMemoryControls();

        if (unifiedMemoryControls.indirectDeviceAllocationsAllowed) {
            this->unifiedMemoryControls.indirectDeviceAllocationsAllowed = true;
        }
        if (unifiedMemoryControls.indirectHostAllocationsAllowed) {
            this->unifiedMemoryControls.indirectHostAllocationsAllowed = true;
            isKernelUsingSystemAllocation = true;
        }
        if (unifiedMemoryControls.indirectSharedAllocationsAllowed) {
            this->unifiedMemoryControls.indirectSharedAllocationsAllowed = true;
        }

        this->indirectAllocationsAllowed = true;
    }

    if (!launchParams.makeKernelCommandView && this->swTagsEnabled) [[unlikely]] {
        neoDevice->getRootDeviceEnvironment().tagsManager->insertTag<GfxFamily, NEO::SWTags::KernelNameTag>(
            *commandContainer.getCommandStream(),
            *neoDevice,
            kernelDescriptor.kernelMetadata.kernelName.c_str(), 0u);
    }

    containsCooperativeKernelsFlag |= launchParams.isCooperative;

    if (!launchParams.makeKernelCommandView) {
        if (kernel->usesSyncBuffer()) {
            if (launchParams.isCooperative) {
                auto retVal = programSyncBuffer(*kernel, *neoDevice, threadGroupDimensions, launchParams.syncBufferPatchIndex);
                if (retVal) {
                    return retVal;
                }
            } else {
                kernel->resetSyncBuffer();
            }
            launchParams.isThreadDataHashValid = false;
        }
    }

    bool uncachedMocsKernel = isKernelUncachedMocsRequired(kernelImp->getKernelRequiresUncachedMocs());
    this->requiresQueueUncachedMocs |= kernelImp->getKernelRequiresQueueUncachedMocs();

    if (this->heaplessModeEnabled == false && !launchParams.makeKernelCommandView) {
        updateStreamProperties(*kernel, launchParams.isCooperative, threadGroupDimensions, launchParams.isIndirect);
    } else {
        if (!this->isImmediateType()) {
            containsAnyKernel = true;
        }
    }

    const auto slmTotalSizePerThreadGroup = kernelImp->getSlmTotalSizePerThreadGroup();
    if (slmTotalSizePerThreadGroup > 0) {
        const auto localMemSize = static_cast<uint32_t>(neoDevice->getDeviceInfo().localMemSize);
        if (localMemSize < slmTotalSizePerThreadGroup) [[unlikely]] {
            CREATE_DEBUG_STRING(str, "Size of SLM (%u) larger than available (%u)\n", slmTotalSizePerThreadGroup, localMemSize);
            deviceHandle->setErrorDescription(std::string(str.get()));
            PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Size of SLM (%u) larger than available (%u)\n", slmTotalSizePerThreadGroup, localMemSize);
            return ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY;
        }
    }

    if (compactEvent) {
        appendEventForProfilingAllWalkers(compactEvent, nullptr, launchParams.outListCommands, true, true, launchParams.omitAddingEventResidency, false);
    }

    bool inOrderExecSignalRequired = false;
    bool inOrderNonWalkerSignalling = false;

    uint64_t inOrderCounterValue = 0;
    uint64_t inOrderAtomicSignallingValue = 1;
    uint64_t inOrderIncrementValue = 0;
    uint64_t inOrderIncrementGpuAddress = 0;
    NEO::InOrderExecInfo *inOrderExecInfo = nullptr;

    const bool skipWalkerPostSync = this->isWalkerPostSyncSkipEnabled && !event && !launchParams.isKernelSplitOperation &&
                                    !(this->isImmediateType() && (this->getCsr(false)->getNumClients() >= 2u));

    if (!launchParams.makeKernelCommandView) {
        inOrderExecSignalRequired = (this->isInOrderExecutionEnabled() && !launchParams.isKernelSplitOperation && !launchParams.pipeControlSignalling);
        inOrderNonWalkerSignalling = launchParams.inOrderNonWalkerSignalingRequired;

        if (inOrderExecSignalRequired && !inOrderNonWalkerSignalling && !signalCounterAfterPerfCountersQueryEnd) {
            if (!skipWalkerPostSync) {
                inOrderCounterValue = this->inOrderExecInfo->getCounterValue() + getInOrderIncrementValue();
                if (this->inOrderAtomicSignalingEnabled) {
                    inOrderAtomicSignallingValue = getInOrderAtomicSignallingValue(true);
                }
                inOrderExecInfo = this->inOrderExecInfo.get();
                this->inOrderExecInfo->setProgrammedCounterValue(inOrderCounterValue);
            }
            if (event && event->isCounterBased()) {
                if (interruptEvent && !NEO::ImplicitScalingHelper::isImplicitScalingEnabled(neoDevice->getDeviceBitfield(), true)) {
                    inOrderExecInfo->setupInterruptFence();
                }

                if (event->getInOrderIncrementValue(this->partitionCount) > 0) {
                    inOrderIncrementGpuAddress = event->getInOrderExecEventHelper().getBaseDeviceAddress();
                    inOrderIncrementValue = event->getInOrderIncrementValue(this->partitionCount);
                }
            }
        }
    }

    if (!launchParams.makeKernelCommandView) {
        if (this->consumeTextureCacheFlushPending() ||
            (this->isPreImageReadFlushRequired &&
             (kernelDescriptor.kernelAttributes.hasImageReadArg || kernelDescriptor.kernelAttributes.flags.hasBindlessImageRead))) {
            NEO::PipeControlArgs args;
            args.textureCacheInvalidationEnable = true;
            NEO::MemorySynchronizationCommands<GfxFamily>::addSingleBarrier(*commandContainer.getCommandStream(), args);
        }
    }

    bool isFlushL3ForExternalAllocationRequired = false;
    bool isFlushL3ForHostUsmRequired = false;
    setupFlushL3Flags(isFlushL3ForExternalAllocationRequired, isFlushL3ForHostUsmRequired, isFlushL3AfterPostSync, isKernelUsingExternalAllocation, isKernelUsingSystemAllocation);

    NEO::EncodeKernelArgsExt dispatchKernelArgsExt = {};
    const auto pauseOnEnqueue = launchParams.makeKernelCommandView ? NEO::PauseOnGpuProperties::PauseSelection{} : NEO::PauseOnGpuProperties::selectPauseSpace(NEO::debugManager.flags.PauseOnEnqueue.get(), neoDevice->debugExecutionCounter.load(), !this->isImmediateType());

    NEO::EncodeDispatchKernelArgs dispatchKernelArgs{
        .device = neoDevice,
        .dispatchInterface = kernel,
        .surfaceStateHeap = ssh,
        .dynamicStateHeap = dsh,
        .threadGroupDimensions = reinterpret_cast<const void *>(&threadGroupDimensions),
        .threadGroupStart = launchParams.nonUniformLaunchRegion ? launchParams.nonUniformLaunchRegion->groupStart : nullptr,
        .outWalkerPtr = nullptr,
        .outWalkerGpuVa = 0,
        .cpuWalkerBuffer = launchParams.cmdWalkerBuffer,
        .cpuPayloadBuffer = launchParams.hostPayloadBuffer,
        .outImplicitArgsPtr = nullptr,
        .outImplicitArgsGpuVa = 0,
        .extendedArgs = &dispatchKernelArgsExt,
        .threadDataHash = launchParams.threadDataHash,
        .postSyncArgs = {
            .eventPacketSize = event ? event->getSinglePacketSize() : 0u,
            .eventPacketsCount = event ? 1u : 0u,
            .eventAddress = eventAddress,
            .postSyncImmValue = static_cast<uint64_t>(Event::STATE_SIGNALED),
            .inOrderCounterValue = inOrderCounterValue,
            .inOrderAtomicSignallingValue = inOrderAtomicSignallingValue,
            .inOrderIncrementGpuAddress = inOrderIncrementGpuAddress,
            .inOrderIncrementValue = inOrderIncrementValue,
            .device = neoDevice,
            .inOrderExecInfo = inOrderExecInfo,
            .tsNode = nullptr,
            .dcFlushEnable = this->dcFlushSupport,
            .interruptEvent = interruptEvent,
            .isFlushL3ForExternalAllocationRequired = isFlushL3ForExternalAllocationRequired,
            .isFlushL3ForHostUsmRequired = isFlushL3ForHostUsmRequired,
            .isHostScopeSignalEvent = isHostSignalScopeEvent,
            .isTimestampEvent = isTimestampEvent,
            .isUsingSystemAllocation = isKernelUsingSystemAllocation,
        },
        .pauseOnEnqueue = pauseOnEnqueue,
        .preemptionMode = kernelPreemptionMode,
        .requiredPartitionDim = launchParams.requiredPartitionDim,
        .requiredDispatchWalkOrder = launchParams.requiredDispatchWalkOrder,
        .partitionCount = this->partitionCount,
        .reserveExtraPayloadSpace = launchParams.reserveExtraPayloadSpace,
        .defaultPipelinedThreadArbitrationPolicy = this->defaultPipelinedThreadArbitrationPolicy,
        .isIndirect = launchParams.isIndirect,
        .isPredicate = launchParams.isPredicate,
        .requiresUncachedMocs = uncachedMocsKernel,
        .isInternal = internalUsage,
        .isCooperative = launchParams.isCooperative,
        .isKernelDispatchedFromImmediateCmdList = isImmediateType(),
        .isRcs = engineGroupType == NEO::EngineGroupType::renderCompute,
        .isHeaplessModeEnabled = this->heaplessModeEnabled,
        .immediateScratchAddressPatching = !this->scratchAddressPatchingEnabled,
        .makeCommandView = launchParams.makeKernelCommandView,
        .kernelUsesRayTracing = kernelUsesRayTracing,
        .threadDataCacheHitOnPrefetch = launchParams.threadDataCacheHitOnPrefetch,
        .isThreadDataHashValid = std::exchange(launchParams.isThreadDataHashValid, false),
    };
    setAdditionalDispatchKernelArgsFromLaunchParams(dispatchKernelArgs, launchParams);
    setAdditionalDispatchKernelArgsFromKernel(dispatchKernelArgs, kernel);

    if (this->postSyncRequiredForAllWalkers) {
        auto dummyAllocation = neoDevice->getRootDeviceEnvironment().getDummyAllocation();
        dispatchKernelArgs.postSyncArgs.dummyPostSyncAddress = dummyAllocation->getGpuAddress();
        commandContainer.addToResidencyContainer(dummyAllocation);
    }

    if (dispatchPerfCounters) {
        appendPerfCountersCommands(*perfCounters, *perfCounterNode, true);
    }

    if (!NEO::EncodeDispatchKernel<GfxFamily>::encodeCommon(commandContainer, dispatchKernelArgs)) {
        return ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY;
    }
    launchParams.outWalker = dispatchKernelArgs.outWalkerPtr;
    if (launchParams.outDispatchKernelArgsExt) {
        *launchParams.outDispatchKernelArgsExt = dispatchKernelArgsExt;
    }

    if (dispatchPerfCounters) {
        appendPerfCountersCommands(*perfCounters, *perfCounterNode, false);

        if (inOrderExecSignalRequired && signalCounterAfterPerfCountersQueryEnd) {
            appendSignalInOrderDependencyCounter(event, false, true, false, false);
            if (interruptEvent) {
                NEO::EncodeUserInterrupt<GfxFamily>::encode(*commandContainer.getCommandStream());
            }
        }
    }

    addPatchScratchAddress(commandsToPatch, dispatchKernelArgs, kernelDescriptor, launchParams, kernelNeedsScratchSpace, kernelNeedsImplicitArgs);

    if (!isImmediateType()) {
        this->containsStatelessUncachedResource = dispatchKernelArgs.requiresUncachedMocs;
    }

    bool textureFlushRequired = false;
    if (this->isPostImageWriteFlushRequired &&
        kernelInfo->kernelDescriptor.kernelAttributes.hasImageWriteArg) {
        if (this->isImmediateType()) {
            textureFlushRequired = true;
        } else {
            this->setTextureCacheFlushPending(true);
        }
    }

    if (!launchParams.makeKernelCommandView) {
        if (compactEvent) {
            void **syncCmdBuffer = nullptr;
            if (launchParams.outSyncCommand != nullptr) {
                auto &patch = std::get<PatchSignalEventPostSyncPipeControl>(*launchParams.outSyncCommand);
                syncCmdBuffer = &patch.pDestination;
            }
            appendEventForProfilingAllWalkers(compactEvent, syncCmdBuffer, launchParams.outListCommands, false, true, launchParams.omitAddingEventResidency, false);
            if (compactEvent->isInterruptModeEnabled() || (compactEvent->isSignalWithUserInterrupt() && !compactEvent->getAllocation(this->device))) {
                NEO::EncodeUserInterrupt<GfxFamily>::encode(*commandContainer.getCommandStream());
            }
        } else if (event) {
            event->setPacketsInUse(partitionCount);

            if (!launchParams.isKernelSplitOperation) {
                dispatchEventRemainingPacketsPostSyncOperation(event, false);
            }
            if (event->isSignalWithUserInterrupt() && !launchParams.isKernelSplitOperation) {
                NEO::EncodeUserInterrupt<GfxFamily>::encode(*commandContainer.getCommandStream());
            }
        }
    }

    if (inOrderExecSignalRequired) {
        if (inOrderNonWalkerSignalling) {
            this->latestOperationSignaledOutsideInOrderCounter = true;
            if (event->isCounterBased()) {
                event->setCbEventWithProfiling(true);
            }
        } else {
            UNRECOVERABLE_IF(!dispatchKernelArgs.outWalkerPtr);
        }
    }

    if (!launchParams.makeKernelCommandView && textureFlushRequired) {
        NEO::PipeControlArgs args;
        args.textureCacheInvalidationEnable = true;
        NEO::MemorySynchronizationCommands<GfxFamily>::addSingleBarrier(*commandContainer.getCommandStream(), args);
    }

    if (!launchParams.makeKernelCommandView) {
        if (neoDevice->getDebugger() && !this->immediateCmdListHeapSharing && !neoDevice->getBindlessHeapsHelper() && this->cmdListHeapAddressModel == NEO::HeapAddressModel::privateHeaps) {
            auto *ssh = commandContainer.getIndirectHeap(NEO::HeapType::surfaceState);
            auto surfaceStateSpace = neoDevice->getDebugger()->getDebugSurfaceReservedSurfaceState(*ssh);

            NEO::EncodeSurfaceStateArgs args;
            args.outMemory = surfaceStateSpace;
            args.graphicsAddress = device->getDebugSurface()->getGpuAddress();
            args.size = device->getDebugSurface()->getUnderlyingBufferSize();
            args.mocs = device->getMOCS(false, false);
            args.numAvailableDevices = neoDevice->getNumGenericSubDevices();
            args.allocation = device->getDebugSurface();
            args.gmmHelper = neoDevice->getGmmHelper();
            args.areMultipleSubDevicesInContext = args.numAvailableDevices > 1;
            args.implicitScaling = this->partitionCount > 1;
            args.isDebuggerActive = true;

            neoDevice->getGfxCoreHelper().encodeBufferSurfaceState(args);
        }
    }

    // Attach kernel residency to our CommandList residency
    {
        if (!launchParams.omitAddingKernelInternalResidency) {
            commandContainer.addToResidencyContainer(kernelImmutableData->getIsaGraphicsAllocation());
            auto &internalResidencyContainer = kernel->getInternalResidencyContainer();
            this->addResidency(internalResidencyContainer);
        }
        if (!launchParams.omitAddingKernelArgumentResidency) {
            auto &argumentsResidencyContainer = kernel->getArgumentsResidencyContainer();
            this->addResidency(argumentsResidencyContainer);
        }
    }

    // Store PrintfBuffer from a kernel
    {
        if (kernelImp->getPrintfBufferAllocation() != nullptr) {
            storePrintfKernel(kernel);
        }
    }

    if (kernelDescriptor.kernelAttributes.flags.usesAssert) {
        kernelWithAssertAppended = true;
    }

    const bool programStateCacheInvalidation = kernelUsesRayTracing || isStateCacheInvalidationWaRequired(*kernelImp);

    if (!launchParams.makeKernelCommandView && programStateCacheInvalidation) {
        NEO::PipeControlArgs args{};
        args.stateCacheInvalidationEnable = true;
        NEO::MemorySynchronizationCommands<GfxFamily>::addSingleBarrier(*commandContainer.getCommandStream(), args);
    }

    if (pauseOnEnqueue.beforeWorkload || pauseOnEnqueue.afterWorkload) [[unlikely]] {
        programPauseOnEnqueueCommands(dispatchKernelArgs.outPauseBeforeWorkloadPtr, dispatchKernelArgs.outPauseAfterWorkloadPtr);
    }

    return ZE_RESULT_SUCCESS;
}

template <GFXCORE_FAMILY gfxCoreFamily>
void CommandListCoreFamily<gfxCoreFamily>::appendMultiPartitionPrologue(uint32_t partitionDataSize) {
    NEO::ImplicitScalingDispatch<GfxFamily>::dispatchOffsetRegister(*commandContainer.getCommandStream(),
                                                                    partitionDataSize,
                                                                    isCopyOnly(false));
}

template <GFXCORE_FAMILY gfxCoreFamily>
void CommandListCoreFamily<gfxCoreFamily>::appendMultiPartitionEpilogue() {
    NEO::ImplicitScalingDispatch<GfxFamily>::dispatchOffsetRegister(*commandContainer.getCommandStream(),
                                                                    NEO::ImplicitScalingDispatch<GfxFamily>::getImmediateWritePostSyncOffset(),
                                                                    isCopyOnly(false));
}

template <GFXCORE_FAMILY gfxCoreFamily>
void CommandListCoreFamily<gfxCoreFamily>::appendComputeBarrierCommand() {
    if (this->partitionCount > 1) {
        auto neoDevice = device->getNEODevice();
        appendMultiTileBarrier(*neoDevice);
    } else {
        NEO::PipeControlArgs args = createBarrierFlags();
        NEO::PostSyncMode postSyncMode = NEO::PostSyncMode::noWrite;
        uint64_t gpuWriteAddress = 0;
        uint64_t writeValue = 0;

        NEO::MemorySynchronizationCommands<GfxFamily>::addSingleBarrier(*commandContainer.getCommandStream(), postSyncMode, gpuWriteAddress, writeValue, args);
    }
}

template <GFXCORE_FAMILY gfxCoreFamily>
NEO::PipeControlArgs CommandListCoreFamily<gfxCoreFamily>::createBarrierFlags() {
    NEO::PipeControlArgs args;
    args.hdcPipelineFlush = true;
    args.unTypedDataPortCacheFlush = true;
    args.textureCacheInvalidationEnable = this->consumeTextureCacheFlushPending();
    args.isWalkerWithProfilingEnqueued = this->getAndClearIsWalkerWithProfilingEnqueued();
    return args;
}

template <GFXCORE_FAMILY gfxCoreFamily>
void CommandListCoreFamily<gfxCoreFamily>::appendMultiTileBarrier(NEO::Device &neoDevice) {
    NEO::PipeControlArgs args = createBarrierFlags();
    NEO::ImplicitScalingDispatch<GfxFamily>::dispatchBarrierCommands(*commandContainer.getCommandStream(),
                                                                     neoDevice.getDeviceBitfield(),
                                                                     args,
                                                                     neoDevice.getRootDeviceEnvironment(),
                                                                     0,
                                                                     0,
                                                                     !isImmediateType(),
                                                                     !(isImmediateType() || this->dispatchCmdListBatchBufferAsPrimary));
}

template <GFXCORE_FAMILY gfxCoreFamily>
inline size_t CommandListCoreFamily<gfxCoreFamily>::estimateBufferSizeMultiTileBarrier(const NEO::RootDeviceEnvironment &rootDeviceEnvironment) {
    return NEO::ImplicitScalingDispatch<GfxFamily>::getBarrierSize(rootDeviceEnvironment, !isImmediateType(), false);
}

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t CommandListCoreFamily<gfxCoreFamily>::appendLaunchKernelSplit(Kernel *kernel,
                                                                          const ze_group_count_t &threadGroupDimensions,
                                                                          Event *event,
                                                                          CmdListKernelLaunchParams &launchParams) {
    if (event && eventSignalPipeControl(launchParams.isKernelSplitOperation, this->getDcFlushRequired(this->isEventFlushRequiredForSignal(event)))) {
        event = nullptr;
    }
    return appendLaunchKernelWithParams(kernel, threadGroupDimensions, event, launchParams);
}

template <GFXCORE_FAMILY gfxCoreFamily>
void CommandListCoreFamily<gfxCoreFamily>::appendDispatchOffsetRegister(bool workloadPartitionEvent, bool beforeProfilingCmds) {
    if (workloadPartitionEvent && !device->getL0GfxCoreHelper().hasUnifiedPostSyncAllocationLayout()) {
        auto offset = beforeProfilingCmds ? NEO::ImplicitScalingDispatch<GfxFamily>::getTimeStampPostSyncOffset() : NEO::ImplicitScalingDispatch<GfxFamily>::getImmediateWritePostSyncOffset();

        NEO::ImplicitScalingDispatch<GfxFamily>::dispatchOffsetRegister(*commandContainer.getCommandStream(), offset, isCopyOnly(false));
    }
}

template <GFXCORE_FAMILY gfxCoreFamily>
bool CommandListCoreFamily<gfxCoreFamily>::singleEventPacketRequired(bool inputSinglePacketEventRequest) const {
    return inputSinglePacketEventRequest;
}

} // namespace L0
