/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/command_container/command_encoder.h"
#include "shared/source/command_stream/command_stream_receiver.h"
#include "shared/source/command_stream/submissions_aggregator.h"
#include "shared/source/command_stream/tag_allocation_layout.h"
#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/device/device.h"
#include "shared/source/direct_submission/direct_submission_controller.h"
#include "shared/source/direct_submission/direct_submission_hw.h"
#include "shared/source/direct_submission/relaxed_ordering_helper.h"
#include "shared/source/execution_environment/execution_environment.h"
#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/source/helpers/aligned_memory.h"
#include "shared/source/helpers/async_launch_mode.h"
#include "shared/source/helpers/compiler_product_helper.h"
#include "shared/source/helpers/fence_type.h"
#include "shared/source/helpers/flush_stamp.h"
#include "shared/source/helpers/gfx_core_helper.h"
#include "shared/source/helpers/ptr_math.h"
#include "shared/source/helpers/queue_priority.h"
#include "shared/source/memory_manager/allocation_properties.h"
#include "shared/source/memory_manager/graphics_allocation.h"
#include "shared/source/memory_manager/memory_manager.h"
#include "shared/source/memory_manager/memory_operations_handler.h"
#include "shared/source/os_interface/os_context.h"
#include "shared/source/os_interface/product_helper.h"
#include "shared/source/utilities/software_tags_manager.h"

#include "create_direct_submission_hw.inl"

#include <algorithm>
#include <cstring>
#include <future>
#include <sstream>

namespace NEO {

template <typename GfxFamily, typename Dispatcher>
DirectSubmissionHw<GfxFamily, Dispatcher>::DirectSubmissionHw(const DirectSubmissionInputParams &inputParams)
    : ringBuffers(RingBufferUse::initialRingBufferCount), csr(inputParams.csr), osContext(inputParams.osContext), rootDeviceIndex(inputParams.rootDeviceIndex),
      memoryManager(inputParams.memoryManager), memoryOperationHandler(inputParams.rootDeviceEnvironment.memoryOperationsInterface.get()),
      hwInfo(inputParams.rootDeviceEnvironment.getHardwareInfo()), rootDeviceEnvironment(inputParams.rootDeviceEnvironment),
      globalFenceAllocation(inputParams.globalFenceAllocation), completionFenceAllocation(inputParams.completionFenceAllocation) {

    auto &productHelper = rootDeviceEnvironment.getHelper<ProductHelper>();
    auto &compilerProductHelper = rootDeviceEnvironment.getHelper<CompilerProductHelper>();
    auto &gfxCoreHelper = rootDeviceEnvironment.getHelper<GfxCoreHelper>();

    debugManager.flags.DirectSubmissionMaxRingBuffers.assignIfNotDefault(this->maxRingBufferCount);
    debugManager.flags.DirectSubmissionDetectGpuHang.assignIfNotDefault(this->detectGpuHang);

    this->miMemFenceRequired = productHelper.isAcquireGlobalFenceInDirectSubmissionRequired(*hwInfo);
    debugManager.flags.DirectSubmissionInsertExtraMiMemFenceCommands.assignIfNotDefault(this->miMemFenceRequired);
    this->systemMemoryFenceAddressSet = this->miMemFenceRequired && compilerProductHelper.isHeaplessModeEnabled(*hwInfo);

    this->isDisablePrefetcherRequired = productHelper.isPrefetcherDisablingInDirectSubmissionRequired();
    debugManager.flags.DirectSubmissionDisablePrefetcher.assignIfNotDefault(this->isDisablePrefetcherRequired);

    setImmWritePostSyncOffset();

    this->dcFlushRequired = MemorySynchronizationCommands<GfxFamily>::getDcFlushEnable(true, rootDeviceEnvironment);
    this->relaxedOrderingEnabled = gfxCoreHelper.isRelaxedOrderingSupported() && csr.isHardwareMode();

    this->currentRelaxedOrderingQueueSize = RelaxedOrderingHelper::queueSizeMultiplier;

    if (debugManager.flags.DirectSubmissionRelaxedOrdering.get() != -1) {
        relaxedOrderingEnabled = (debugManager.flags.DirectSubmissionRelaxedOrdering.get() == 1);
    }

    if (Dispatcher::isCopy() && relaxedOrderingEnabled) {
        relaxedOrderingEnabled = (debugManager.flags.DirectSubmissionRelaxedOrderingForBcs.get() != 0);
    }

    if (relaxedOrderingEnabled && SWTagsManager::countersEnabled()) {
        // Software tag counters are written to CS_GPR R10/R11, which the relaxed ordering scheduler owns.
        relaxedOrderingEnabled = false;
        PRINT_STRING(debugManager.flags.PrintDebugMessages.get(), stderr, "%s",
                     "WARNING: EnableExtendedSoftwareTags disables direct submission relaxed ordering\n");
    }

    if (!this->osContext.isExclusivelyHpContext()) {
        if (this->osContext.isHighPriority()) {
            this->isSwitchOnUnsuccessful = true;
        } else if (this->osContext.hasHwPriority()) {
            this->isSwitchOnUnsuccessful = this->osContext.getHwPriority() == gfxCoreHelper.getHwQueuePriority(getHighestQueuePriorityLevel(gfxCoreHelper));
        }
    }
    debugManager.flags.DirectSubmissionSwitchSemaphoreMode.assignIfNotDefault(this->isSwitchOnUnsuccessful);

    this->currentQueueWorkCount = getInitialSemaphoreValue();
    this->useSemaphore64bCmd = compilerProductHelper.isAvailableSemaphore64(*hwInfo);
}

template <typename GfxFamily, typename Dispatcher>
DirectSubmissionHw<GfxFamily, Dispatcher>::~DirectSubmissionHw() = default;

template <typename GfxFamily, typename Dispatcher>
bool DirectSubmissionHw<GfxFamily, Dispatcher>::allocateResources() {
    DirectSubmissionAllocations allocations;

    for (auto &ringBufferUse : this->ringBuffers) {
        auto ringBuffer = allocateRingBuffer();
        UNRECOVERABLE_IF(ringBuffer == nullptr);
        ringBufferUse.ringBuffer = ringBuffer;
        allocations.push_back(ringBuffer);
        memset(ringBuffer->getUnderlyingBuffer(), 0, ringBuffer->getUnderlyingBufferSize());
    }

    const bool isMultiOsContextCapable = osContext.getNumSupportedDevices() > 1u;
    auto createAllocationProperties = [&](size_t size, AllocationType type) {
        return AllocationProperties{rootDeviceIndex, true, size, type, isMultiOsContextCapable, false, osContext.getDeviceBitfield()};
    };

    const auto semaphoreAllocationProperties = createAllocationProperties(MemoryConstants::pageSize, AllocationType::semaphoreBuffer);
    auto device = this->csr.getDevice();
    if (device && this->rootDeviceEnvironment.getProductHelper().is2MBLocalMemAlignmentEnabled() &&
        !this->memoryManager->isSystemMemoryPreferred(semaphoreAllocationProperties)) {
        this->semaphores = device->getSemaphorePoolAllocator().allocate(semaphoreAllocationProperties.size);
    }
    if (!this->semaphores) {
        this->semaphores = this->memoryManager->allocateGraphicsMemoryWithProperties(semaphoreAllocationProperties);
    }
    UNRECOVERABLE_IF(semaphores == nullptr);
    semaphores->setWriteMemoryOnly(true);
    allocations.push_back(semaphores);

    if (this->workPartitionAllocation != nullptr) {
        allocations.push_back(workPartitionAllocation);
    }
    UNRECOVERABLE_IF(completionFenceAllocation == nullptr);
    allocations.push_back(completionFenceAllocation);

    if (this->globalFenceAllocation != nullptr && isGlobalFenceResidentAtInit()) {
        allocations.push_back(this->globalFenceAllocation);
    }

    if (this->relaxedOrderingEnabled) {
        deferredTasksListAllocation = memoryManager->allocateGraphicsMemoryWithProperties(createAllocationProperties(MemoryConstants::pageSize64k, AllocationType::deferredTasksList));
        UNRECOVERABLE_IF(deferredTasksListAllocation == nullptr);

        allocations.push_back(deferredTasksListAllocation);

        auto relaxedOrderingSchedulerAllocationProperties = createAllocationProperties(MemoryConstants::pageSize64k, AllocationType::commandBuffer);
        relaxedOrderingSchedulerAllocationProperties.flags.cantBeReadOnly = true;
        relaxedOrderingSchedulerAllocation = memoryManager->allocateGraphicsMemoryWithProperties(relaxedOrderingSchedulerAllocationProperties);
        UNRECOVERABLE_IF(relaxedOrderingSchedulerAllocation == nullptr);

        allocations.push_back(relaxedOrderingSchedulerAllocation);
    }

    if (debugManager.flags.DirectSubmissionPrintBuffers.get()) {
        for (uint32_t ringBufferIndex = 0; ringBufferIndex < this->ringBuffers.size(); ringBufferIndex++) {
            const auto ringBuffer = this->ringBuffers[ringBufferIndex].ringBuffer;

            PRINT_STRING(true, stdout, "Ring buffer %u - gpu address: %" PRIx64 " - %" PRIx64 ", cpu address: %p - %p, size: %zu \n",
                         ringBufferIndex,
                         ringBuffer->getGpuAddress(),
                         ptrOffset(ringBuffer->getGpuAddress(), ringBuffer->getUnderlyingBufferSize()),
                         ringBuffer->getUnderlyingBuffer(),
                         ptrOffset(ringBuffer->getUnderlyingBuffer(), ringBuffer->getUnderlyingBufferSize()),
                         ringBuffer->getUnderlyingBufferSize());
        }
    }

    handleResidency(nullptr);
    setCurrentRingBuffer(*this->ringBuffers[0].ringBuffer);

    semaphoreGpuVa = semaphores->getGpuAddress();
    memset(semaphores->getUnderlyingBuffer(), 0, sizeof(RingSemaphoreData));
    semaphoreData = static_cast<volatile RingSemaphoreData *>(semaphores->getUnderlyingBuffer());

    this->gpuVaForMiFlush = this->semaphoreGpuVa + offsetof(RingSemaphoreData, miFlushSpace);
    this->gpuVaForPagingFenceSemaphore = this->semaphoreGpuVa + offsetof(RingSemaphoreData, pagingFenceCounter);
    auto ret = makeResourcesResident(allocations);

    return ret && allocateOsResources();
}

template <typename GfxFamily, typename Dispatcher>
bool DirectSubmissionHw<GfxFamily, Dispatcher>::makeResourcesResident(DirectSubmissionAllocations &allocations) {
    auto ret = memoryOperationHandler->makeResidentWithinOsContext(&this->osContext, std::span<GraphicsAllocation *>(allocations), false, false, true) == MemoryOperationsStatus::success;

    return ret;
}

template <typename GfxFamily, typename Dispatcher>
bool DirectSubmissionHw<GfxFamily, Dispatcher>::allocateOsResources() {
    auto ringTagPtr = reinterpret_cast<uint8_t *>(this->completionFenceAllocation->getUnderlyingBuffer()) + TagAllocationLayout::ringBufferCompletionOffset;
    auto bytesToClear = std::max<size_t>(sizeof(TagAddressType), this->immWritePostSyncOffset * this->activeTiles);
    memset(ringTagPtr, 0, bytesToClear);
    this->tagAddress = reinterpret_cast<volatile TagAddressType *>(ringTagPtr);
    return true;
}

template <typename GfxFamily, typename Dispatcher>
inline void DirectSubmissionHw<GfxFamily, Dispatcher>::updateMemoryFenceOverPciBarrier() {
    this->isPreviousMemoryFenceProgrammed = this->memoryFenceOverPciBarrier;
    this->memoryFenceOverPciBarrier = this->pciBarrierPtr &&
                                      this->asyncNewRingBufferAllocation.valid() &&
                                      this->asyncNewRingBufferAllocation.wait_for(std::chrono::microseconds(0)) == std::future_status::timeout;
    if (debugManager.flags.DirectSubmissionMemoryFenceOverPciBarrier.get() != -1) [[unlikely]] {
        this->memoryFenceOverPciBarrier = !!debugManager.flags.DirectSubmissionMemoryFenceOverPciBarrier.get();
    }
}

template <typename GfxFamily, typename Dispatcher>
inline void DirectSubmissionHw<GfxFamily, Dispatcher>::unblockGpu() {
    SemaphoreFenceHelper fence(*this);
    if (this->pciBarrierPtr && !this->isPreviousMemoryFenceProgrammed) {
        *this->pciBarrierPtr = 0u;
    }

    PRINT_STRING(debugManager.flags.DirectSubmissionPrintSemaphoreUsage.get() == 1, stdout, "DirectSubmission semaphore %" PRIx64 " unlocked with value: %u\n", semaphoreGpuVa, currentQueueWorkCount);

    // In AUB mode the ring section ends with BB_END; there is no spinning GPU to unblock,
    // so write currentQueueWorkCount+1 to pre-satisfy the MI_SEMAPHORE_WAIT that was
    // written into the ring section with that threshold.
    semaphoreData->queueWorkCount = this->isAubWritingDirectSubmission() ? currentQueueWorkCount + 1 : currentQueueWorkCount;
}

template <typename GfxFamily, typename Dispatcher>
bool DirectSubmissionHw<GfxFamily, Dispatcher>::initialize(bool submitOnInit) {
    bool ret = allocateResources();

    if (ret && submitOnInit) {
        size_t startBufferSize = Dispatcher::getSizePreemption() +
                                 getSizeSemaphoreSection(false);

        Dispatcher::dispatchPreemption(ringCommandStream);
        if (this->partitionedMode) {
            startBufferSize += getSizePartitionRegisterConfigurationSection();
            dispatchPartitionRegisterConfiguration();

            this->partitionConfigSet = true;
        }
        if (this->globalFenceAllocation && !this->systemMemoryFenceAddressSet) {
            startBufferSize += getSizeSystemMemoryFenceAddress();
            dispatchSystemMemoryFenceAddress();

            this->systemMemoryFenceAddressSet = true;
        }
        if (this->relaxedOrderingEnabled) {
            preinitializeRelaxedOrderingSections();

            initRelaxedOrderingRegisters();
            dispatchStaticRelaxedOrderingScheduler();
            startBufferSize += RelaxedOrderingHelper::getSizeRegistersInit<GfxFamily>();

            this->relaxedOrderingInitialized = true;
        }

        dispatchSemaphoreSection(currentQueueWorkCount);

        ringStart = submit(ringCommandStream.getGraphicsAllocation()->getGpuAddress(), startBufferSize, nullptr);
        return ringStart;
    }
    return ret;
}

template <typename GfxFamily, typename Dispatcher>
bool DirectSubmissionHw<GfxFamily, Dispatcher>::stopRingBuffer(bool blocking) {
    if (!ringStart) {
        if (blocking) {
            this->ensureRingCompletion();
        }
        return true;
    }

    this->updateMemoryFenceOverPciBarrier();

    if (isRelaxedOrderingSchedulerActive()) {
        dispatchRelaxedOrderingQueueStall();
    }

    dispatchStopRingBufferSection();
    Dispatcher::dispatchStopCommandBuffer(ringCommandStream);

    auto bytesToPad = Dispatcher::getSizeStartCommandBuffer() - Dispatcher::getSizeStopCommandBuffer();
    EncodeNoop<GfxFamily>::emitNoop(ringCommandStream, bytesToPad);
    EncodeNoop<GfxFamily>::alignToCacheLine(ringCommandStream);

    this->unblockGpu();

    this->handleStopRingBuffer();
    this->ringStart = false;

    if (blocking) {
        this->ensureRingCompletion();
    }

    return true;
}

template <typename GfxFamily, typename Dispatcher>
inline void DirectSubmissionHw<GfxFamily, Dispatcher>::dispatchSemaphoreSection(uint32_t value) {
    using COMPARE_OPERATION = typename GfxFamily::MI_SEMAPHORE_WAIT::COMPARE_OPERATION;

    PRINT_STRING(debugManager.flags.DirectSubmissionPrintSemaphoreUsage.get() == 1, stdout,
                 "DirectSubmission semaphore %" PRIx64 " programmed with value: %u\n", semaphoreGpuVa, value);

    dispatchDisablePrefetcher(true);

    if (isRelaxedOrderingSchedulerActive()) {
        dispatchRelaxedOrderingSchedulerSection(value);
    } else {
        EncodeSemaphore<GfxFamily>::addMiSemaphoreWaitCommand(ringCommandStream,
                                                              semaphoreGpuVa,
                                                              value,
                                                              COMPARE_OPERATION::COMPARE_OPERATION_SAD_GREATER_THAN_OR_EQUAL_SDD, false, false, false, this->isSwitchOnUnsuccessful, this->useSemaphore64bCmd, nullptr);
    }

    if (isAcquireFenceInSemaphoreSectionRequired()) {
        MemorySynchronizationCommands<GfxFamily>::addAdditionalSynchronizationForDirectSubmission(ringCommandStream, this->completionFenceAllocation->getGpuAddress() + TagAllocationLayout::additionalSynchronizationOffset, NEO::FenceType::acquire, rootDeviceEnvironment);
    }

    dispatchPrefetchMitigation();
    dispatchDisablePrefetcher(false);
}

template <typename GfxFamily, typename Dispatcher>
inline size_t DirectSubmissionHw<GfxFamily, Dispatcher>::getSizeSemaphoreSection(bool relaxedOrderingSchedulerRequired) {
    size_t semaphoreSize = (this->relaxedOrderingEnabled && relaxedOrderingSchedulerRequired) ? RelaxedOrderingHelper::DynamicSchedulerSizeAndOffsetSection<GfxFamily>::getTotalSize()
                                                                                              : EncodeSemaphore<GfxFamily>::getSizeMiSemaphoreWait();
    semaphoreSize += getSizePrefetchMitigation();

    if (isDisablePrefetcherRequired) {
        semaphoreSize += 2 * getSizeDisablePrefetcher();
    }

    if (isAcquireFenceInSemaphoreSectionRequired()) {
        semaphoreSize += MemorySynchronizationCommands<GfxFamily>::getSizeForSingleAdditionalSynchronizationForDirectSubmission(rootDeviceEnvironment);
    }

    return semaphoreSize;
}

template <typename GfxFamily, typename Dispatcher>
bool DirectSubmissionHw<GfxFamily, Dispatcher>::isAcquireFenceInSemaphoreSectionRequired() const {
    return this->miMemFenceRequired && (!this->pciBarrierPtr || this->memoryFenceOverPciBarrier);
}

template <typename GfxFamily, typename Dispatcher>
inline void DirectSubmissionHw<GfxFamily, Dispatcher>::dispatchStartSection(uint64_t gpuStartAddress) {
    Dispatcher::dispatchStartCommandBuffer(ringCommandStream, gpuStartAddress);
}

template <typename GfxFamily, typename Dispatcher>
inline size_t DirectSubmissionHw<GfxFamily, Dispatcher>::getSizeStartSection() {
    return Dispatcher::getSizeStartCommandBuffer();
}

template <typename GfxFamily, typename Dispatcher>
inline void DirectSubmissionHw<GfxFamily, Dispatcher>::dispatchSwitchRingBufferSection(uint64_t nextBufferGpuAddress) {
    programMonitorFence(getRingTagData(), false);
    Dispatcher::dispatchStartCommandBuffer(ringCommandStream, nextBufferGpuAddress);
}

template <typename GfxFamily, typename Dispatcher>
void DirectSubmissionHw<GfxFamily, Dispatcher>::programMonitorFence(const TagData &tagData, bool notifyKmd) {
    Dispatcher::dispatchMonitorFence(ringCommandStream, tagData.tagAddress, tagData.tagValue, this->rootDeviceEnvironment, this->partitionedMode, this->dcFlushRequired, notifyKmd);
}

template <typename GfxFamily, typename Dispatcher>
TagData DirectSubmissionHw<GfxFamily, Dispatcher>::getRingTagData() const {
    return {this->completionFenceAllocation->getGpuAddress() + TagAllocationLayout::ringBufferCompletionOffset, this->ringTagValue + 1};
}

template <typename GfxFamily, typename Dispatcher>
TagData DirectSubmissionHw<GfxFamily, Dispatcher>::getTagAddressValue() {
    return getRingTagData();
}

template <typename GfxFamily, typename Dispatcher>
bool DirectSubmissionHw<GfxFamily, Dispatcher>::isRingTagReached(uint64_t value) const {
    auto pollAddress = this->tagAddress;
    for (uint32_t tile = 0; tile < this->activeTiles; tile++) {
        if (*pollAddress < value) {
            return false;
        }
        pollAddress = ptrOffset(pollAddress, this->immWritePostSyncOffset);
    }
    return true;
}

template <typename GfxFamily, typename Dispatcher>
bool DirectSubmissionHw<GfxFamily, Dispatcher>::isCompleted(uint32_t ringBufferIndex) {
    return isRingTagReached(this->ringBuffers[ringBufferIndex].completionFence);
}

template <typename GfxFamily, typename Dispatcher>
void DirectSubmissionHw<GfxFamily, Dispatcher>::dispatchStopRingBufferSection() {
    programMonitorFence(getTagAddressValue(), false);
}

template <typename GfxFamily, typename Dispatcher>
size_t DirectSubmissionHw<GfxFamily, Dispatcher>::dispatchStopRingBufferSectionSize() {
    return Dispatcher::getSizeMonitorFence(this->rootDeviceEnvironment);
}

template <typename GfxFamily, typename Dispatcher>
inline size_t DirectSubmissionHw<GfxFamily, Dispatcher>::getSizeSwitchRingBufferSection() {
    return Dispatcher::getSizeStartCommandBuffer() + Dispatcher::getSizeMonitorFence(rootDeviceEnvironment);
}

template <typename GfxFamily, typename Dispatcher>
inline size_t DirectSubmissionHw<GfxFamily, Dispatcher>::getSizeEnd(bool relaxedOrderingSchedulerRequired) {
    size_t size = Dispatcher::getSizeStartCommandBuffer() + MemoryConstants::cacheLineSize + dispatchStopRingBufferSectionSize();
    if (this->relaxedOrderingEnabled && relaxedOrderingSchedulerRequired) {
        size += getSizeDispatchRelaxedOrderingQueueStall();
    }
    return size;
}

template <typename GfxFamily, typename Dispatcher>
inline size_t DirectSubmissionHw<GfxFamily, Dispatcher>::getSizeDispatch(bool relaxedOrderingSchedulerRequired, bool returnPtrsRequired, bool dispatchMonitorFence) {
    size_t size = getSizeSemaphoreSection(relaxedOrderingSchedulerRequired) + getSizeStartSection();
    if (this->relaxedOrderingEnabled && returnPtrsRequired) {
        size += RelaxedOrderingHelper::getSizeReturnPtrRegs<GfxFamily>();
    }

    if (dispatchMonitorFence) {
        size += Dispatcher::getSizeMonitorFence(rootDeviceEnvironment);
    }

    size += getSizeNewResourceHandler();

    return size;
}

template <typename GfxFamily, typename Dispatcher>
void *DirectSubmissionHw<GfxFamily, Dispatcher>::dispatchWorkloadSection(BatchBuffer &batchBuffer, bool dispatchMonitorFence, bool copyCmdBuffer) {
    void *currentPosition = ringCommandStream.getSpace(0);

    if (debugManager.flags.DirectSubmissionPrintBuffers.get()) [[unlikely]] {
        std::ostringstream ss;
        // clang-format off
        ss << std::showbase
        << "Client buffer:\n"
        << "Command buffer allocation - gpu address: " << std::hex
            << batchBuffer.commandBufferAllocation->getGpuAddress()
            << " - "
            << ptrOffset(batchBuffer.commandBufferAllocation->getGpuAddress(), batchBuffer.commandBufferAllocation->getUnderlyingBufferSize())
            << ", cpu address: "
            << batchBuffer.commandBufferAllocation->getUnderlyingBuffer()
            << " - "
            << ptrOffset(batchBuffer.commandBufferAllocation->getUnderlyingBuffer(), batchBuffer.commandBufferAllocation->getUnderlyingBufferSize())
            << ", size: " << std::dec
            << batchBuffer.commandBufferAllocation->getUnderlyingBufferSize()
            << "\n"
        << "Command buffer - start gpu address: " << std::hex
            << ptrOffset(batchBuffer.commandBufferAllocation->getGpuAddress(), batchBuffer.startOffset)
            << " - "
            << ptrOffset(batchBuffer.commandBufferAllocation->getGpuAddress(), batchBuffer.usedSize)
            << ", start cpu address: "
            << ptrOffset(batchBuffer.commandBufferAllocation->getUnderlyingBuffer(), batchBuffer.startOffset)
            << " - "
            << ptrOffset(batchBuffer.commandBufferAllocation->getUnderlyingBuffer(), batchBuffer.usedSize)
            << ", start offset: " << std::dec
            << batchBuffer.startOffset
            << ", used size: "
            << batchBuffer.usedSize
            << "\n"
        << "Ring buffer for submission - start gpu address: " << std::hex
            << ringCommandStream.getGraphicsAllocation()->getGpuAddress()
            << " - "
            << ptrOffset(ringCommandStream.getGraphicsAllocation()->getGpuAddress(), ringCommandStream.getGraphicsAllocation()->getUnderlyingBufferSize())
            << ", start cpu address: "
            << ringCommandStream.getGraphicsAllocation()->getUnderlyingBuffer()
            << " - "
            << ptrOffset(ringCommandStream.getGraphicsAllocation()->getUnderlyingBuffer(), ringCommandStream.getGraphicsAllocation()->getUnderlyingBufferSize())
            << ", size: " << std::dec
            << ringCommandStream.getGraphicsAllocation()->getUnderlyingBufferSize()
            << ",  submission address: " << std::hex
            << ptrOffset(ringCommandStream.getGraphicsAllocation()->getGpuAddress(), ringCommandStream.getUsed())
            << ", used size: " << std::dec
            << ringCommandStream.getUsed()
            << ", copyCmdBuffer: "
            << copyCmdBuffer
            << "\n";
        // clang-format on
        PRINT_STRING(true, stdout, "%s", ss.str().c_str());
    }

    if (batchBuffer.pagingFenceSemInfo.requiresProgrammingSemaphore()) {
        dispatchSemaphoreForPagingFence(batchBuffer.pagingFenceSemInfo.pagingFenceValue);
    }

    auto commandStreamAddress = ptrOffset(batchBuffer.commandBufferAllocation->getGpuAddress(), batchBuffer.startOffset);
    void *returnCmd = batchBuffer.endCmdPtr;

    LinearStream relaxedOrderingReturnPtrCmdStream;
    if (this->relaxedOrderingEnabled && batchBuffer.hasRelaxedOrderingDependencies) {
        // preallocate and patch after start section
        auto relaxedOrderingReturnPtrCmds = ringCommandStream.getSpace(RelaxedOrderingHelper::getSizeReturnPtrRegs<GfxFamily>());
        relaxedOrderingReturnPtrCmdStream.replaceBuffer(relaxedOrderingReturnPtrCmds, RelaxedOrderingHelper::getSizeReturnPtrRegs<GfxFamily>());
    }

    if (copyCmdBuffer) {
        auto cmdStreamTaskPtr = ptrOffset(batchBuffer.stream->getCpuBase(), batchBuffer.startOffset);
        auto sizeToCopy = ptrDiff(returnCmd, cmdStreamTaskPtr);
        auto ringPtr = ringCommandStream.getSpace(sizeToCopy);
        memcpy(ringPtr, cmdStreamTaskPtr, sizeToCopy);
        batchBuffer.stream->reclaimSpace(batchBuffer.usedSize - batchBuffer.startOffset);
    } else {
        dispatchStartSection(commandStreamAddress);
    }

    uint64_t returnGpuPointer = ringCommandStream.getCurrentGpuAddressPosition();

    if (this->relaxedOrderingEnabled && batchBuffer.hasRelaxedOrderingDependencies) {
        dispatchRelaxedOrderingReturnPtrRegs(relaxedOrderingReturnPtrCmdStream, returnGpuPointer);
    } else if (!copyCmdBuffer) {
        setReturnAddress(returnCmd, returnGpuPointer);
        if (this->csr.isTbxMode() || this->isAubWritingDirectSubmission()) {
            // update command buffer whose BB START was modified to point to ring buffer semaphore
            this->csr.writeCommandBufferPatchToSimulation(*batchBuffer.commandBufferAllocation, batchBuffer.allocationsForResidency, returnCmd, sizeof(typename GfxFamily::MI_BATCH_BUFFER_START));
        }
    }

    if (this->relaxedOrderingEnabled && batchBuffer.hasRelaxedOrderingDependencies) {
        dispatchTaskStoreSection(batchBuffer.taskStartAddress);

        uint32_t expectedQueueSize = batchBuffer.numCsrClients * RelaxedOrderingHelper::queueSizeMultiplier;
        expectedQueueSize = std::min(expectedQueueSize, RelaxedOrderingHelper::maxQueueSize);

        if (expectedQueueSize > this->currentRelaxedOrderingQueueSize && debugManager.flags.DirectSubmissionRelaxedOrderingQueueSizeLimit.get() == -1) {
            updateRelaxedOrderingQueueSize(expectedQueueSize);
        }
    }

    if (dispatchMonitorFence) {
        programMonitorFence(getTagAddressValue(), false);
    }

    dispatchSemaphoreSection(currentQueueWorkCount + 1);
    if (this->isAubWritingDirectSubmission()) {
        // In AUB mode the semaphore will be pre-satisfied via unblockGpu() before the
        // ring is submitted. Terminate the ring section with BB_END to stop executing here
        // instead of spinning on the next (not-yet-written) section.
        Dispatcher::dispatchStopCommandBuffer(this->ringCommandStream);
    }
    return currentPosition;
}

template <typename GfxFamily, typename Dispatcher>
bool DirectSubmissionHw<GfxFamily, Dispatcher>::copyCommandBufferIntoRing(BatchBuffer &batchBuffer) {
    /* Command buffer can't be copied into ring if implicit scaling or metrics are enabled,
       because those features uses GPU VAs of command buffer which would be invalid after copy.*/

    auto ret = !batchBuffer.disableFlatRingBuffer &&
               this->osContext.getNumSupportedDevices() == 1u &&
               !this->rootDeviceEnvironment.executionEnvironment.areMetricsEnabled() &&
               !batchBuffer.chainedBatchBuffer &&
               batchBuffer.commandBufferAllocation &&
               MemoryPoolHelper::isSystemMemoryPool(batchBuffer.commandBufferAllocation->getMemoryPool()) &&
               !batchBuffer.hasRelaxedOrderingDependencies;

    if (debugManager.flags.DirectSubmissionFlatRingBuffer.get() != -1) [[unlikely]] {
        ret &= !!debugManager.flags.DirectSubmissionFlatRingBuffer.get();
    }

    return ret;
}

template <typename GfxFamily, typename Dispatcher>
size_t DirectSubmissionHw<GfxFamily, Dispatcher>::getUllsStateSize() {
    size_t startSize = 0u;
    if (!this->partitionConfigSet) {
        startSize += getSizePartitionRegisterConfigurationSection();
    }
    if (this->miMemFenceRequired && !this->systemMemoryFenceAddressSet) {
        startSize += getSizeSystemMemoryFenceAddress();
    }
    if (this->relaxedOrderingEnabled && !this->relaxedOrderingInitialized) {
        startSize += RelaxedOrderingHelper::getSizeRegistersInit<GfxFamily>();
    }
    return startSize;
}

template <typename GfxFamily, typename Dispatcher>
void DirectSubmissionHw<GfxFamily, Dispatcher>::dispatchUllsState() {
    if (!this->partitionConfigSet) {
        dispatchPartitionRegisterConfiguration();
        this->partitionConfigSet = true;
    }
    if (this->globalFenceAllocation && !this->systemMemoryFenceAddressSet) {
        dispatchSystemMemoryFenceAddress();
        this->systemMemoryFenceAddressSet = true;
    }
    if (this->relaxedOrderingEnabled && !this->relaxedOrderingInitialized) {
        preinitializeRelaxedOrderingSections();
        dispatchStaticRelaxedOrderingScheduler();
        initRelaxedOrderingRegisters();

        this->relaxedOrderingInitialized = true;
    }
}

template <typename GfxFamily, typename Dispatcher>
uint32_t DirectSubmissionHw<GfxFamily, Dispatcher>::getInitialSemaphoreValue() const {
    return debugManager.flags.DirectSubmissionInitialSemaphoreValue.getIfNotDefault<uint32_t>(1);
}

template <typename GfxFamily, typename Dispatcher>
void DirectSubmissionHw<GfxFamily, Dispatcher>::handleSemaphoreDataOverflow() {
    stopRingBuffer(true);
    currentQueueWorkCount = 0;
    unblockGpu(); // set gpu allocation to 0

    currentQueueWorkCount = getInitialSemaphoreValue();
}

template <typename GfxFamily, typename Dispatcher>
bool DirectSubmissionHw<GfxFamily, Dispatcher>::dispatchCommandBuffer(BatchBuffer &batchBuffer, FlushStampTracker &flushStamp) {
    this->dispatchStatus = SubmissionStatus::failed;
    this->updateMemoryFenceOverPciBarrier();

    // Handle overflow earlier (uint32_max - 3), in case of additional ring starts/stops
    if ((currentQueueWorkCount + 1) >= (std::numeric_limits<uint32_t>::max() - 3)) {
        handleSemaphoreDataOverflow();
        this->updateMemoryFenceOverPciBarrier();
    }

    this->handleRingRestartForUllsLightResidency(batchBuffer.allocationsForResidency);

    lastSubmittedThrottle = batchBuffer.throttle;
    bool relaxedOrderingSchedulerWillBeNeeded = (this->relaxedOrderingSchedulerRequired || batchBuffer.hasRelaxedOrderingDependencies);
    bool dispatchMonitorFence = this->dispatchMonitorFenceRequired(batchBuffer.dispatchMonitorFence);

    size_t dispatchSize = this->getUllsStateSize() + getSizeDispatch(relaxedOrderingSchedulerWillBeNeeded, batchBuffer.hasRelaxedOrderingDependencies, dispatchMonitorFence);

    if (batchBuffer.pagingFenceSemInfo.requiresProgrammingSemaphore()) {
        dispatchSize += getSizeSemaphoreForPagingFence();
    }

    size_t cycleSize = getSizeSwitchRingBufferSection();
    size_t requiredMinimalSize = dispatchSize + cycleSize + getSizeEnd(relaxedOrderingSchedulerWillBeNeeded);
    if (this->relaxedOrderingEnabled) {
        requiredMinimalSize += RelaxedOrderingHelper::getSizeReturnPtrRegs<GfxFamily>();

        if (batchBuffer.hasStallingCmds && this->relaxedOrderingSchedulerRequired) {
            requiredMinimalSize += getSizeDispatchRelaxedOrderingQueueStall();
        }
        if (batchBuffer.hasRelaxedOrderingDependencies) {
            requiredMinimalSize += RelaxedOrderingHelper::getSizeTaskStoreSection<GfxFamily>() + sizeof(typename GfxFamily::MI_STORE_DATA_IMM);
        }
    }

    // In AUB mode: semaphore section is written but the ring-switch section is not;
    // add one BB_END for the section terminator and skip cycleSize/endSize.
    if (this->isAubWritingDirectSubmission()) {
        requiredMinimalSize = alignUp(dispatchSize + Dispatcher::getSizeStopCommandBuffer(), MemoryConstants::cacheLineSize);
    }

    bool copyCmdBuffer = this->copyCommandBufferIntoRing(batchBuffer);
    if (copyCmdBuffer) {
        const auto copiedCommandBufferSize = (batchBuffer.stream->getUsed() - batchBuffer.startOffset) - 2 * getSizeStartSection();
        const auto isRingSpaceSufficient = (requiredMinimalSize + copiedCommandBufferSize) <= ringCommandStream.getMaxAvailableSpace();
        if (isRingSpaceSufficient) {
            requiredMinimalSize += copiedCommandBufferSize;
        } else {
            batchBuffer.disableFlatRingBuffer = true;
            copyCmdBuffer = false;
        }
    }

    auto needStart = !this->ringStart;

    if (!this->ensureRingBufferSpace(requiredMinimalSize, batchBuffer.allocationsForResidency)) {
        this->dispatchStatus = SubmissionStatus::outOfMemory;
        return false;
    }

    auto startVA = ringCommandStream.getCurrentGpuAddressPosition();

    this->dispatchUllsState();

    if (batchBuffer.hasStallingCmds && isRelaxedOrderingSchedulerActive()) {
        dispatchRelaxedOrderingQueueStall();
    }

    this->relaxedOrderingSchedulerRequired |= batchBuffer.hasRelaxedOrderingDependencies;

    handleNewResourcesSubmission();

    dispatchWorkloadSection(batchBuffer, dispatchMonitorFence, copyCmdBuffer);

    auto requiresBlockingResidencyHandling = batchBuffer.pagingFenceSemInfo.requiresBlockingResidencyHandling;
    if (!this->submitCommandBufferToGpu(needStart, startVA, requiredMinimalSize, requiresBlockingResidencyHandling, batchBuffer.allocationsForResidency)) {
        return false;
    }

    currentQueueWorkCount++;

    uint64_t flushValue = updateTagValue(dispatchMonitorFence);
    if (flushValue == DirectSubmissionHw<GfxFamily, Dispatcher>::updateTagValueFail) {
        return false;
    }
    flushStamp.setStamp(flushValue);

    this->dispatchStatus = SubmissionStatus::success;
    return this->ringStart;
}

template <typename GfxFamily, typename Dispatcher>
bool DirectSubmissionHw<GfxFamily, Dispatcher>::submitCommandBufferToGpu(bool needStart, uint64_t gpuAddress, size_t size, bool needWait, const ResidencyContainer *allocationsForResidency) {
    const bool aubWritingDirectSubmission = this->isAubWritingDirectSubmission();
    if (aubWritingDirectSubmission) {
        size = alignUp(static_cast<size_t>(this->ringCommandStream.getCurrentGpuAddressPosition() - gpuAddress), MemoryConstants::cacheLineSize);
    }
    if (needStart) {
        this->ringStart = this->submit(gpuAddress, size, allocationsForResidency);
        if (auto controller = rootDeviceEnvironment.executionEnvironment.directSubmissionController.get()) {
            controller->notifyNewSubmission(&csr);
        }
        return this->ringStart;
    }

    if (needWait) {
        handleResidency(nullptr);
    }
    if (!this->csr.isHardwareMode() && !aubWritingDirectSubmission) {
        handleResidency(allocationsForResidency);
    }

    this->unblockGpu();

    if (aubWritingDirectSubmission) {
        this->submit(gpuAddress, size, allocationsForResidency);
    }
    return true;
}

template <typename GfxFamily, typename Dispatcher>
bool DirectSubmissionHw<GfxFamily, Dispatcher>::isAubWritingDirectSubmission() const {
    const auto type = this->csr.getType();
    return type == CommandStreamReceiverType::aub ||
           type == CommandStreamReceiverType::nullAub;
}

template <typename GfxFamily, typename Dispatcher>
inline void DirectSubmissionHw<GfxFamily, Dispatcher>::setReturnAddress(void *returnCmd, uint64_t returnAddress) {
    using MI_BATCH_BUFFER_START = typename GfxFamily::MI_BATCH_BUFFER_START;

    MI_BATCH_BUFFER_START cmd = GfxFamily::cmdInitBatchBufferStart;
    cmd.setBatchBufferStartAddress(returnAddress);
    cmd.setAddressSpaceIndicator(MI_BATCH_BUFFER_START::ADDRESS_SPACE_INDICATOR_PPGTT);

    MI_BATCH_BUFFER_START *returnBBStart = static_cast<MI_BATCH_BUFFER_START *>(returnCmd);
    *returnBBStart = cmd;
}

template <typename GfxFamily, typename Dispatcher>
inline void DirectSubmissionHw<GfxFamily, Dispatcher>::handleNewResourcesSubmission() {
    if (isNewResourceHandleNeeded()) {
        auto tlbFlushCounter = this->osContext.peekTlbFlushCounter();
        Dispatcher::dispatchTlbFlush(this->ringCommandStream, this->gpuVaForMiFlush, this->rootDeviceEnvironment);
        this->osContext.setTlbFlushed(tlbFlushCounter);
    }
}

template <typename GfxFamily, typename Dispatcher>
size_t DirectSubmissionHw<GfxFamily, Dispatcher>::getSizeNewResourceHandler() {
    // Overestimate to avoid race
    return Dispatcher::getSizeTlbFlush(this->rootDeviceEnvironment);
}

template <typename GfxFamily, typename Dispatcher>
bool DirectSubmissionHw<GfxFamily, Dispatcher>::isNewResourceHandleNeeded() {
    auto newResourcesBound = this->osContext.isTlbFlushRequired();

    if (debugManager.flags.DirectSubmissionNewResourceTlbFlush.get() != -1) [[unlikely]] {
        newResourcesBound = debugManager.flags.DirectSubmissionNewResourceTlbFlush.get();
    }

    return newResourcesBound;
}

template <typename GfxFamily, typename Dispatcher>
bool DirectSubmissionHw<GfxFamily, Dispatcher>::ensureRingBufferSpace(size_t size, ResidencyContainer *allocationsForResidency) {
    if (this->ringCommandStream.getAvailableSpace() < size) {
        return this->switchRingBuffers(allocationsForResidency);
    }
    return true;
}

template <typename GfxFamily, typename Dispatcher>
inline bool DirectSubmissionHw<GfxFamily, Dispatcher>::switchRingBuffers(ResidencyContainer *allocationsForResidency) {
    GraphicsAllocation *nextRingBuffer = switchRingBuffersAllocations(allocationsForResidency);
    if (nextRingBuffer == nullptr) {
        return false;
    }

    this->handleRingRestartForUllsLightResidency(allocationsForResidency);

    if (ringStart) {
        dispatchSwitchRingBufferSection(nextRingBuffer->getGpuAddress());
    }

    setCurrentRingBuffer(*nextRingBuffer);

    handleSwitchRingBuffers();

    return true;
}

template <typename GfxFamily, typename Dispatcher>
void DirectSubmissionHw<GfxFamily, Dispatcher>::setCurrentRingBuffer(GraphicsAllocation &ringBuffer) {
    ringCommandStream.replaceBuffer(ringBuffer.getUnderlyingBuffer(), this->getRingBufferUsableSize(ringBuffer));
    ringCommandStream.replaceGraphicsAllocation(&ringBuffer);
}

template <typename GfxFamily, typename Dispatcher>
size_t DirectSubmissionHw<GfxFamily, Dispatcher>::getRingBufferUsableSize(const GraphicsAllocation &ringBuffer) const {
    if (this->rootDeviceEnvironment.getProductHelper().is2MBLocalMemAlignmentEnabled() && ringBuffer.isAllocatedInLocalMemoryPool()) {
        return ringBuffer.getUnderlyingBufferSize() - additionalRingAllocationSize;
    }
    return minimumRingRequiredSize;
}

template <typename GfxFamily, typename Dispatcher>
GraphicsAllocation *DirectSubmissionHw<GfxFamily, Dispatcher>::allocateRingBuffer() {
    bool isMultiOsContextCapable = osContext.getNumSupportedDevices() > 1u;
    const auto allocationSize = alignUp(minimumRingRequiredSize + additionalRingAllocationSize, MemoryConstants::pageSize64k);
    AllocationProperties commandStreamAllocationProperties{rootDeviceIndex,
                                                           true, allocationSize,
                                                           AllocationType::ringBuffer,
                                                           isMultiOsContextCapable, false, osContext.getDeviceBitfield()};
    if (this->rootDeviceEnvironment.getProductHelper().is2MBLocalMemAlignmentEnabled() &&
        this->memoryManager->isLocalMemorySupported(this->rootDeviceIndex) &&
        !this->memoryManager->isSystemMemoryPreferred(commandStreamAllocationProperties)) {
        commandStreamAllocationProperties.size = alignUp(allocationSize, MemoryConstants::pageSize2M);
    }
    auto ringBuffer = memoryManager->allocateGraphicsMemoryWithProperties(commandStreamAllocationProperties);
    if (ringBuffer) {
        ringBuffer->setWriteMemoryOnly(true);
    }
    return ringBuffer;
}

template <typename GfxFamily, typename Dispatcher>
GraphicsAllocation *DirectSubmissionHw<GfxFamily, Dispatcher>::fetchAsyncRingBuffer(bool blockingWait) {
    UNRECOVERABLE_IF(!this->asyncNewRingBufferAllocation.valid());
    if (blockingWait || this->asyncNewRingBufferAllocation.wait_for(std::chrono::microseconds(0)) != std::future_status::timeout) {
        auto alloc = this->asyncNewRingBufferAllocation.get();
        if (alloc) {
            this->memoryOperationHandler->waitForAsyncResidency(&this->osContext, alloc);
        }
        return alloc;
    }
    return nullptr;
}

template <typename GfxFamily, typename Dispatcher>
inline GraphicsAllocation *DirectSubmissionHw<GfxFamily, Dispatcher>::switchRingBuffersAllocations(ResidencyContainer *allocationsForResidency) {
    this->previousRingBuffer = this->currentRingBuffer;
    GraphicsAllocation *nextAllocation = nullptr;
    auto availableRingBuffersCount = 0u;

    auto addNewRingBufferToContainer = [&](GraphicsAllocation *allocation) {
        this->currentRingBuffer = static_cast<uint32_t>(this->ringBuffers.size());
        this->ringBuffers.push_back({allocation});
        this->handleResidencyContainerForUllsLightNewRingAllocation(allocationsForResidency);
    };

    if (this->asyncNewRingBufferAllocation.valid()) {
        nextAllocation = fetchAsyncRingBuffer(false);
        if (nextAllocation || this->asyncNewRingBufferAllocation.valid()) {
            availableRingBuffersCount++;
        }
        if (nextAllocation) {
            addNewRingBufferToContainer(nextAllocation);
        }
    }

    UNRECOVERABLE_IF(this->ringBuffers.empty());
    auto ringBuffersCount = this->ringBuffers.size();
    for (uint32_t ringBufferIndex = (this->previousRingBuffer + 1) % ringBuffersCount;
         ringBufferIndex != this->previousRingBuffer;
         ringBufferIndex = (ringBufferIndex + 1) % ringBuffersCount) {
        if (ringBufferIndex == this->currentRingBuffer) {
            continue;
        }
        if (this->isCompleted(ringBufferIndex)) {
            availableRingBuffersCount++;
            if (nextAllocation == nullptr) {
                this->currentRingBuffer = ringBufferIndex;
                nextAllocation = this->ringBuffers[ringBufferIndex].ringBuffer;
            }
        }

        if (availableRingBuffersCount > 1) {
            break;
        }
    }

    if (this->asyncNewRingBufferAllocation.valid() && nextAllocation == nullptr) {
        nextAllocation = fetchAsyncRingBuffer(true);
        if (nextAllocation) {
            addNewRingBufferToContainer(nextAllocation);
        }
    }

    if (nextAllocation == nullptr) {
        if (this->ringBuffers.size() == this->maxRingBufferCount) {
            this->currentRingBuffer = (this->currentRingBuffer + 1) % this->ringBuffers.size();
            nextAllocation = this->ringBuffers[this->currentRingBuffer].ringBuffer;
        } else {
            nextAllocation = allocateRingBuffer();
            if (nextAllocation == nullptr) {
                return nullptr;
            }
            if (memoryOperationHandler->makeResidentWithinOsContext(&this->osContext, std::span<GraphicsAllocation *>(&nextAllocation, 1u), false, false, false) != MemoryOperationsStatus::success) {
                this->memoryManager->freeGraphicsMemory(nextAllocation);
                return nullptr;
            }
            addNewRingBufferToContainer(nextAllocation);
        }
    }

    if (availableRingBuffersCount == 1 && this->ringBuffers.size() < this->maxRingBufferCount) {
        UNRECOVERABLE_IF(this->asyncNewRingBufferAllocation.valid());
        this->asyncNewRingBufferAllocation = std::async(getAsyncLaunchPolicy(), [this]() {
            auto asyncAllocation = this->allocateRingBuffer();
            if (asyncAllocation && memoryOperationHandler->makeResidentAsync(&this->osContext, asyncAllocation) != MemoryOperationsStatus::success) {
                this->memoryManager->freeGraphicsMemory(asyncAllocation);
                asyncAllocation = nullptr;
            }
            return asyncAllocation;
        });
    }

    UNRECOVERABLE_IF(this->currentRingBuffer == this->previousRingBuffer);
    return nextAllocation;
}

template <typename GfxFamily, typename Dispatcher>
bool DirectSubmissionHw<GfxFamily, Dispatcher>::dispatchMonitorFenceRequired(bool requireMonitorFence) {
    return false;
}

template <typename GfxFamily, typename Dispatcher>
void DirectSubmissionHw<GfxFamily, Dispatcher>::deallocateResources() {
    if (this->asyncNewRingBufferAllocation.valid()) {
        auto asyncAllocation = fetchAsyncRingBuffer(true);
        memoryManager->freeGraphicsMemory(asyncAllocation);
    }
    for (const auto &ringBufferUse : this->ringBuffers) {
        memoryManager->freeGraphicsMemory(ringBufferUse.ringBuffer);
    }
    this->ringBuffers.clear();
    if (this->semaphores) {
        if (this->semaphores->isView()) {
            this->csr.getDevice()->getSemaphorePoolAllocator().free(this->semaphores);
        } else {
            this->memoryManager->freeGraphicsMemory(this->semaphores);
        }
        this->semaphores = nullptr;
    }

    memoryManager->freeGraphicsMemory(deferredTasksListAllocation);
    memoryManager->freeGraphicsMemory(relaxedOrderingSchedulerAllocation);
}

template <typename GfxFamily, typename Dispatcher>
void DirectSubmissionHw<GfxFamily, Dispatcher>::dispatchSystemMemoryFenceAddress() {
    if (!isGlobalFenceResidentAtInit() && this->globalFenceAllocation != nullptr) {
        DirectSubmissionAllocations allocations;
        allocations.push_back(this->globalFenceAllocation);
        UNRECOVERABLE_IF(!this->makeResourcesResident(allocations));
    }
    EncodeMemoryFence<GfxFamily>::encodeSystemMemoryFence(ringCommandStream, this->globalFenceAllocation);
}

template <typename GfxFamily, typename Dispatcher>
size_t DirectSubmissionHw<GfxFamily, Dispatcher>::getSizeSystemMemoryFenceAddress() {
    return EncodeMemoryFence<GfxFamily>::getSystemMemoryFenceSize();
}

template <typename GfxFamily, typename Dispatcher>
inline void DirectSubmissionHw<GfxFamily, Dispatcher>::dispatchSemaphoreForPagingFence(uint64_t value) {
    using COMPARE_OPERATION = typename GfxFamily::MI_SEMAPHORE_WAIT::COMPARE_OPERATION;
    EncodeSemaphore<GfxFamily>::addMiSemaphoreWaitCommand(ringCommandStream,
                                                          this->gpuVaForPagingFenceSemaphore,
                                                          value,
                                                          COMPARE_OPERATION::COMPARE_OPERATION_SAD_GREATER_THAN_OR_EQUAL_SDD, false, false, false, false, this->useSemaphore64bCmd, nullptr);
}

template <typename GfxFamily, typename Dispatcher>
inline size_t DirectSubmissionHw<GfxFamily, Dispatcher>::getSizeSemaphoreForPagingFence() {
    return EncodeSemaphore<GfxFamily>::getSizeMiSemaphoreWait();
}

} // namespace NEO
