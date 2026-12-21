/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/core/source/cmdqueue/cmdqueue.h"

#include "shared/source/assert_handler/assert_handler.h"
#include "shared/source/command_stream/command_stream_receiver.h"
#include "shared/source/command_stream/csr_definitions.h"
#include "shared/source/command_stream/linear_stream.h"
#include "shared/source/command_stream/queue_throttle.h"
#include "shared/source/command_stream/submissions_aggregator.h"
#include "shared/source/command_stream/wait_status.h"
#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/debugger/debugger_l0.h"
#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/source/helpers/aligned_memory.h"
#include "shared/source/helpers/compiler_product_helper.h"
#include "shared/source/helpers/gfx_core_helper.h"
#include "shared/source/memory_manager/allocation_properties.h"
#include "shared/source/memory_manager/memory_manager.h"
#include "shared/source/memory_manager/unified_memory_manager.h"
#include "shared/source/os_interface/os_context.h"
#include "shared/source/os_interface/product_helper.h"
#include "shared/source/page_fault_manager/cpu_page_fault_manager.h"
#include "shared/source/utilities/buffer_pool_allocator.inl"
#include "shared/source/utilities/generic_pool.h"
#include "shared/source/utilities/pool_allocators.h"

#include "level_zero/core/source/cmdlist/cmdlist.h"
#include "level_zero/core/source/cmdqueue/cmdqueue_cmdlist_execution_context.h"
#include "level_zero/core/source/cmdqueue/cmdqueue_cmdlist_execution_internal_options.h"
#include "level_zero/core/source/cmdqueue/counters_cross_sync_definitions.h"
#include "level_zero/core/source/cmdqueue/internal_queue_throttle_ext.h"
#include "level_zero/core/source/device/bcs_split.h"
#include "level_zero/core/source/device/device.h"
#include "level_zero/core/source/driver/driver_handle.h"
#include "level_zero/core/source/gfx_core_helpers/l0_gfx_core_helper.h"
#include "level_zero/core/source/helpers/error_code_helper_l0.h"
#include "level_zero/core/source/helpers/properties_parser.h"
#include "level_zero/core/source/kernel/kernel.h"

namespace L0 {

CommandQueueAllocatorFn commandQueueFactory[NEO::maxCoreEnumValue] = {};

bool CommandQueue::frontEndTrackingEnabled() const {
    return NEO::debugManager.flags.AllowPatchingVfeStateInCommandLists.get() || this->frontEndStateTracking;
}

void CommandQueue::saveTagAndTaskCountForCommandLists(uint32_t numCommandLists, ze_command_list_handle_t *commandListHandles,
                                                      NEO::GraphicsAllocation *tagGpuAllocation, TaskCountType submittedTaskCount) {
    if (this->saveWaitForPreamble) {
        for (uint32_t i = 0; i < numCommandLists; i++) {
            auto commandList = CommandList::fromHandle(commandListHandles[i]);
            commandList->saveLatestTagAndTaskCount(tagGpuAllocation, submittedTaskCount);
        }
    }
}

CommandQueue::CommandQueue(Device *device, NEO::CommandStreamReceiver *csr, const ze_command_queue_desc_t *desc)
    : desc(*desc), device(device), csr(csr) {
    int overrideCmdQueueSyncMode = NEO::debugManager.flags.OverrideCmdQueueSynchronousMode.get();
    if (overrideCmdQueueSyncMode != -1) {
        this->desc.mode = static_cast<ze_command_queue_mode_t>(overrideCmdQueueSyncMode);
    }

    int overrideUseKmdWaitFunction = NEO::debugManager.flags.OverrideUseKmdWaitFunction.get();
    if (overrideUseKmdWaitFunction != -1) {
        useKmdWaitFunction = !!(overrideUseKmdWaitFunction);
    }
}

void CommandQueue::setQueueThrottle(NEO::QueueThrottle throttle) {
    this->queueThrottle = throttle;
    this->useKmdWaitFunction |= (throttle == NEO::QueueThrottle::LOW);
}

bool CommandQueue::isCsrReassignmentEnabled() const {
    return this->csrReassignmentEnabled && this->csrQueueOwnershipTaken;
}

bool CommandQueue::isCsrOversubscribed() const {
    return (this->csr->getOwningQueueCount() > 1) && (this->csr->peekLatestFlushedTaskCount() > this->taskCount) &&
           (this->csr->getOutstandingWorkCount() > csrReassignmentLoadThreshold);
}

bool CommandQueue::isSubmittedWorkCompleted() const {
    return this->csr->isTagReached(this->csr->getTagAddress(), this->taskCount, false);
}

bool CommandQueue::reassignCsr() {
    NEO::CommandStreamReceiver *candidateCsr = nullptr;
    bool candidateOwnershipTaken = false;
    const auto result = this->device->getCsrForReassignment(&candidateCsr, this->desc.ordinal, this->desc.index, this->desc.priority,
                                                            this->csrSelectionPriorityLevel, this->csrSelectionPowerHint, &candidateOwnershipTaken);
    if (result != ZE_RESULT_SUCCESS || !candidateOwnershipTaken) {
        return false;
    }

    if (candidateCsr == this->csr) {
        candidateCsr->releaseQueueOwnership();
        return false;
    }

    unregisterCsrClient();
    this->csr->releaseQueueOwnership();

    this->csr = candidateCsr;
    this->taskCount = 0u;
    initializeCsrResources();

    return true;
}

ze_result_t CommandQueue::destroy() {
    for (auto &copyOffloadQueue : copyOffloadQueues) {
        if (copyOffloadQueue) {
            if (const auto copyOffloadTaskCount = copyOffloadQueue->getTaskCount(); copyOffloadTaskCount != 0) {
                copyOffloadQueue->getCsr()->waitForCompletionWithTimeout(NEO::WaitParams{false, false, false, NEO::TimeoutControls::maxTimeout}, copyOffloadTaskCount);
            }
            copyOffloadQueue->destroy();
            copyOffloadQueue = nullptr;
        }
    }

    unregisterCsrClient();

    if (csrQueueOwnershipTaken) {
        csrQueueOwnershipTaken = false;
        csr->releaseQueueOwnership();
    }

    if (commandStream.getCpuBase() != nullptr) {
        commandStream.replaceGraphicsAllocation(nullptr);
        commandStream.replaceBuffer(nullptr, 0);
    }
    buffers.destroy(this->getDevice());
    if (NEO::Debugger::isDebugEnabled(internalUsage) && device->getL0Debugger()) {
        device->getL0Debugger()->notifyCommandQueueDestroyed(device->getNEODevice());
    }

    delete this;
    return ZE_RESULT_SUCCESS;
}

ze_result_t CommandQueue::initialize(bool copyOnly, bool isInternal, bool immediateCmdListQueue) {
    ze_result_t returnValue;
    internalUsage = isInternal;
    returnValue = buffers.initialize(device, totalCmdBufferSize);
    if (returnValue == ZE_RESULT_SUCCESS) {
        NEO::GraphicsAllocation *bufferAllocation = buffers.getCurrentBufferAllocation();
        UNRECOVERABLE_IF(bufferAllocation == nullptr);
        commandStream.replaceBuffer(bufferAllocation->getUnderlyingBuffer(),
                                    defaultQueueCmdBufferSize);
        commandStream.replaceGraphicsAllocation(bufferAllocation);
        isCopyOnlyCommandQueue = copyOnly;
        preemptionCmdSyncProgramming = getPreemptionCmdProgramming();
        activeSubDevices = static_cast<uint32_t>(csr->getOsContext().getDeviceBitfield().count());
        if (!isInternal) {
            partitionCount = csr->getActivePartitions();
        }
        if (!immediateCmdListQueue && NEO::Debugger::isDebugEnabled(internalUsage) && device->getL0Debugger()) {
            device->getL0Debugger()->notifyCommandQueueCreated(device->getNEODevice());
        }
        auto &hwInfo = device->getHwInfo();
        auto &rootDeviceEnvironment = device->getNEODevice()->getRootDeviceEnvironment();
        this->stateComputeModeTracking = L0GfxCoreHelper::enableStateComputeModeTracking(rootDeviceEnvironment);
        this->frontEndStateTracking = L0GfxCoreHelper::enableFrontEndStateTracking(rootDeviceEnvironment);
        this->pipelineSelectStateTracking = L0GfxCoreHelper::enablePipelineSelectStateTracking(rootDeviceEnvironment);
        this->stateBaseAddressTracking = L0GfxCoreHelper::enableStateBaseAddressTracking(rootDeviceEnvironment);
        auto &productHelper = rootDeviceEnvironment.getHelper<NEO::ProductHelper>();
        this->doubleSbaWa = productHelper.isAdditionalStateBaseAddressWARequired(hwInfo);
        this->cmdListHeapAddressModel = L0GfxCoreHelper::getHeapAddressModel(rootDeviceEnvironment);
        this->dispatchCmdListBatchBufferAsPrimary = L0GfxCoreHelper::dispatchCmdListBatchBufferAsPrimary(true);
        auto &compilerProductHelper = rootDeviceEnvironment.getHelper<NEO::CompilerProductHelper>();
        this->heaplessModeEnabled = compilerProductHelper.isHeaplessModeEnabled(hwInfo);
        this->csrReassignmentEnabled = NEO::debugManager.flags.EnableDynamicQueueReassignment.get() != 0;
        this->saveWaitForPreamble = device->getGfxCoreHelper().getContextGroupContextsCount() > 1;
    }
    return returnValue;
}

ze_result_t CommandQueue::createCopyOffloadQueue(uint32_t queueIndex) {
    std::lock_guard<std::mutex> lock(this->copyOffloadQueueCreationMutex);
    if (this->copyOffloadQueues[queueIndex] != nullptr) {
        return ZE_RESULT_SUCCESS;
    }

    const auto ordinal = device->getCopyEngineOrdinal();

    NEO::CommandStreamReceiver *copyCsr = nullptr;
    bool queueOwnershipTaken = false;
    ze_result_t returnValue = device->getCsrForOrdinalAndIndex(&copyCsr, ordinal, queueIndex, desc.priority, std::nullopt, 0u, &queueOwnershipTaken);
    if (returnValue != ZE_RESULT_SUCCESS) {
        return returnValue;
    }

    ze_command_queue_desc_t copyQueueDesc = {ZE_STRUCTURE_TYPE_COMMAND_QUEUE_DESC};
    copyQueueDesc.ordinal = ordinal;
    copyQueueDesc.mode = ZE_COMMAND_QUEUE_MODE_ASYNCHRONOUS;
    copyQueueDesc.priority = desc.priority;

    auto newCopyOffloadQueue = CommandQueue::create(device, copyCsr, &copyQueueDesc, true, true, false, returnValue);
    if (newCopyOffloadQueue == nullptr) {
        if (queueOwnershipTaken) {
            copyCsr->releaseQueueOwnership();
        }
        return returnValue;
    }
    if (queueOwnershipTaken) {
        newCopyOffloadQueue->takeCsrQueueOwnership(std::nullopt, 0u);
    }
    auto stateInitStatus = copyCsr->ensureStateInitSubmitted();
    if (stateInitStatus != NEO::SubmissionStatus::success) {
        newCopyOffloadQueue->destroy();
        return getErrorCodeForSubmissionStatus(stateInitStatus);
    }
    this->copyOffloadQueues[queueIndex] = newCopyOffloadQueue;
    return ZE_RESULT_SUCCESS;
}

void CommandQueue::addRequiredCopyOffloadQueues(const CommandList &commandList, std::array<bool, DualStreamCopyOffload::numCopyOffloadQueues> &queuesRequired) {
    queuesRequired[DualStreamCopyOffload::copyOffloadReadIndex] |= commandList.isCopyOffloadStreamUsed();
    queuesRequired[DualStreamCopyOffload::copyOffloadWriteIndex] |= (commandList.getCopyOffloadSubCmdList(DualStreamCopyOffload::copyOffloadWriteIndex) != nullptr);
}

ze_result_t CommandQueue::createCopyOffloadQueues(const std::array<bool, DualStreamCopyOffload::numCopyOffloadQueues> &queuesRequired) {
    for (uint32_t queueIndex = 0; queueIndex < DualStreamCopyOffload::numCopyOffloadQueues; queueIndex++) {
        if (queuesRequired[queueIndex] && this->copyOffloadQueues[queueIndex] == nullptr) {
            auto returnValue = createCopyOffloadQueue(queueIndex);
            if (returnValue != ZE_RESULT_SUCCESS) {
                return returnValue;
            }
        }
    }
    return ZE_RESULT_SUCCESS;
}

ze_result_t CommandQueue::ensureCopyOffloadQueue(uint32_t numCommandLists, ze_command_list_handle_t *phCommandLists) {
    if (this->copyOffloadQueues[DualStreamCopyOffload::copyOffloadWriteIndex] != nullptr) {
        return ZE_RESULT_SUCCESS;
    }

    std::array<bool, DualStreamCopyOffload::numCopyOffloadQueues> queuesRequired{};
    for (auto i = 0u; i < numCommandLists; i++) {
        addRequiredCopyOffloadQueues(*CommandList::fromHandle(phCommandLists[i]), queuesRequired);
    }

    // copy queue creation initializes direct submission, which locks direct submission controller.
    // Controller thread locks csrs while holding it, so this can't be done under ownership of this queue's csr.
    return createCopyOffloadQueues(queuesRequired);
}

ze_result_t CommandQueue::dispatchCopyOffloadCmdList(CommandList *commandList, const CommandListExecutionContext &ctx) {
    if (!commandList->isCopyOffloadStreamUsed()) {
        return ZE_RESULT_SUCCESS;
    }

    std::array<bool, DualStreamCopyOffload::numCopyOffloadQueues> queuesRequired{};
    addRequiredCopyOffloadQueues(*commandList, queuesRequired);
    for (size_t queueIndex = 0; queueIndex < DualStreamCopyOffload::numCopyOffloadQueues; queueIndex++) {
        if (queuesRequired[queueIndex] && this->copyOffloadQueues[queueIndex] == nullptr) {
            // copy queue is expected to be created by ensureCopyOffloadQueue() before csr ownership is taken
            DEBUG_BREAK_IF(true);
            auto returnValue = createCopyOffloadQueues(queuesRequired);
            if (returnValue != ZE_RESULT_SUCCESS) {
                return returnValue;
            }
            break;
        }
    }

    for (size_t queueIndex = 0; queueIndex < DualStreamCopyOffload::numCopyOffloadQueues; queueIndex++) {
        auto returnValue = dispatchCopyOffloadStream(commandList, commandList->getCopyOffloadSubCmdList(queueIndex), this->copyOffloadQueues[queueIndex], ctx);
        if (returnValue != ZE_RESULT_SUCCESS) {
            return returnValue;
        }
    }
    return ZE_RESULT_SUCCESS;
}

ze_result_t CommandQueue::dispatchCopyOffloadStream(CommandList *commandList, CommandList *copyOffloadCmdList, CommandQueue *copyQueue, const CommandListExecutionContext &ctx) {
    if (copyOffloadCmdList == nullptr) {
        return ZE_RESULT_SUCCESS;
    }

    CommandListExecutionInternalOptions internalOptions = {};
    internalOptions.performMigration = ctx.isMigrationRequested;

    copyOffloadCmdList->setupPatchPreambleEnabled(ctx.patchPreambleEnabled);
    internalOptions.countersCrossSyncContainer = preparePatchPreambleCrossSyncForSubCmdList(commandList, copyOffloadCmdList, ctx);

    auto copyOffloadCmdListHandle = copyOffloadCmdList->toHandle();
    return copyQueue->executeCommandLists(1, &copyOffloadCmdListHandle, nullptr, internalOptions);
}

ze_result_t CommandQueue::dispatchRecordedBcsSplit(CommandList *commandList, const CommandListExecutionContext &ctx) {
    const auto &subCmdLists = commandList->getSubCmdListsForRecordedBcsSplit();
    if (subCmdLists.empty()) {
        return ZE_RESULT_SUCCESS;
    }

    const bool resetCounterStorageOnHost = !ctx.patchPreambleEnabled;
    auto bcsSplit = this->device->bcsSplit.get();
    bcsSplit->events.resetAggregatedEventsStateForRecordedSubmission(commandList->getEventsForRecordedBcsSplit(), true, resetCounterStorageOnHost);

    auto &splitCmdLists = bcsSplit->getCmdListsForRecordedSplit(this->csr->getOsContext().isHighPriority());

    for (size_t engineIndex = 0; engineIndex < subCmdLists.size(); engineIndex++) {
        auto subCmdList = subCmdLists[engineIndex];

        CommandListExecutionInternalOptions internalOptions = {};
        subCmdList->setupPatchPreambleEnabled(ctx.patchPreambleEnabled);
        internalOptions.countersCrossSyncContainer = preparePatchPreambleCrossSyncForSubCmdList(commandList, subCmdList, ctx);

        auto subCmdListHandle = subCmdList->toHandle();
        auto splitCmdList = splitCmdLists[engineIndex];
        auto splitCsrLock = splitCmdList->getCsr(false)->obtainUniqueOwnership();
        splitCmdList->setQueueThrottle(this->queueThrottle);
        auto result = splitCmdList->appendCommandLists(1, &subCmdListHandle, nullptr, 0, nullptr, internalOptions);
        if (result != ZE_RESULT_SUCCESS) {
            return result;
        }
    }
    return ZE_RESULT_SUCCESS;
}

CountersCrossSyncContainer *CommandQueue::preparePatchPreambleCrossSyncForSubCmdList(CommandList *commandList, CommandList *subCmdList, const CommandListExecutionContext &ctx) {
    if (!ctx.patchPreambleEnabled) {
        return nullptr;
    }

    this->subCmdListPatchPreambleCounterSync.patchPreambleCrossSyncList.clear();
    // In-order counter is reset by compute stream patch preamble, so sub cmd list submitted to other engine could observe values from previous execution.
    // Sub cmd list starts after compute stream patch preamble signals patch preamble counter for current execution.
    UNRECOVERABLE_IF(ctx.patchPreambleRequiredCounter == 0 || ctx.patchPreambleRequiredDevicePostSyncGpuAddress == 0);
    NEO::GraphicsAllocation *counterHostAllocation = nullptr;
    uint64_t counterHostGpuAddress = 0;
    NEO::GraphicsAllocation *counterDeviceAllocation = nullptr;
    uint64_t counterDeviceGpuAddress = 0;
    patchPreambleCounter.getPatchPreambleNodeData(counterHostAllocation, counterHostGpuAddress, counterDeviceAllocation, counterDeviceGpuAddress);
    UNRECOVERABLE_IF(counterDeviceAllocation == nullptr);

    this->subCmdListPatchPreambleCounterSync.patchPreambleCrossSyncList.push_back({.counter = ctx.patchPreambleRequiredCounter,
                                                                                   .deviceGpuAddress = ctx.patchPreambleRequiredDevicePostSyncGpuAddress,
                                                                                   .deviceGraphicsAllocation = counterDeviceAllocation,
                                                                                   .appendedCommandListToSyncBefore = subCmdList});
    if (ctx.countersCrossSyncContainer) {
        for (const auto &crossSync : ctx.countersCrossSyncContainer->patchPreambleCrossSyncList) {
            if (crossSync.appendedCommandListToSyncBefore != commandList) {
                continue;
            }
            this->subCmdListPatchPreambleCounterSync.patchPreambleCrossSyncList.push_back({.counter = crossSync.counter,
                                                                                           .deviceGpuAddress = crossSync.deviceGpuAddress,
                                                                                           .deviceGraphicsAllocation = crossSync.deviceGraphicsAllocation,
                                                                                           .appendedCommandListToSyncBefore = subCmdList});
        }
    }
    return &this->subCmdListPatchPreambleCounterSync;
}

void CommandQueue::downloadAllocations() {
    csr->downloadAllocations(true);

    // destinations of operations offloaded from regular cmd lists are resident only on copy queue csr
    for (auto copyOffloadQueue : copyOffloadQueues) {
        if (copyOffloadQueue) {
            copyOffloadQueue->getCsr()->downloadAllocations(true);
        }
    }
}

NEO::WaitStatus CommandQueue::reserveLinearStreamSize(size_t size) {
    auto waitStatus{NEO::WaitStatus::ready};

    if (commandStream.getAvailableSpace() < size) {
        waitStatus = buffers.switchBuffers(csr);

        NEO::GraphicsAllocation *nextBufferAllocation = buffers.getCurrentBufferAllocation();
        commandStream.replaceBuffer(nextBufferAllocation->getUnderlyingBuffer(),
                                    defaultQueueCmdBufferSize);
        commandStream.replaceGraphicsAllocation(nextBufferAllocation);
    }

    return waitStatus;
}

NEO::SubmissionStatus CommandQueue::submitBatchBuffer(size_t offset, void *endingCmdPtr,
                                                      bool isCooperative) {
    UNRECOVERABLE_IF(csr == nullptr);

    NEO::BatchBuffer batchBuffer(this->startingCmdBuffer->getGraphicsAllocation(), offset, 0, 0, nullptr, false,
                                 NEO::getSubmissionThrottle(this->queueThrottle, csr->getUmdPowerHintValue()), NEO::QueueSliceCount::defaultSliceCount,
                                 this->startingCmdBuffer->getUsed(), this->startingCmdBuffer, endingCmdPtr, csr->getNumClients(), true, false, true, false);
    batchBuffer.disableFlatRingBuffer = true;

    if (this->startingCmdBuffer != &this->commandStream) {
        this->csr->makeResident(*this->commandStream.getGraphicsAllocation());
    }

    commandStream.getGraphicsAllocation()->updateTaskCount(csr->peekTaskCount() + 1, csr->getOsContext().getContextId());
    commandStream.getGraphicsAllocation()->updateResidencyTaskCount(csr->peekTaskCount() + 1, csr->getOsContext().getContextId());

    csr->setActivePartitions(partitionCount);
    auto ret = csr->submitBatchBuffer(batchBuffer, csr->getResidencyAllocations());
    if (ret != NEO::SubmissionStatus::success) {
        commandStream.getGraphicsAllocation()->updateTaskCount(csr->peekTaskCount(), csr->getOsContext().getContextId());
        commandStream.getGraphicsAllocation()->updateResidencyTaskCount(csr->peekTaskCount(), csr->getOsContext().getContextId());
        return ret;
    }
    buffers.setCurrentFlushStamp(csr->peekTaskCount(), csr->obtainCurrentFlushStamp());

    return ret;
}

ze_result_t CommandQueue::synchronize(uint64_t timeout) {
    if ((timeout == std::numeric_limits<uint64_t>::max()) && useKmdWaitFunction) {
        auto &waitPair = buffers.getCurrentFlushStamp();
        const auto waitStatus = csr->waitForTaskCountWithKmdNotifyFallback(waitPair.first, waitPair.second, false, this->queueThrottle);
        if (waitStatus == NEO::WaitStatus::gpuHang) {
            postSyncOperations(true);
            return ZE_RESULT_ERROR_DEVICE_LOST;
        }
        if (csr->isTbxMode()) {
            downloadAllocations();
        }
        postSyncOperations(false);

        return ZE_RESULT_SUCCESS;
    } else {
        return synchronizeByPollingForTaskCount(timeout);
    }
}

ze_result_t CommandQueue::synchronizeByPollingForTaskCount(uint64_t timeoutNanoseconds) {
    UNRECOVERABLE_IF(csr == nullptr);

    auto taskCountToWait = getTaskCount();
    bool enableTimeout = true;
    auto microsecondResolution = device->getNEODevice()->getMicrosecondResolution();
    int64_t timeoutMicroseconds = static_cast<int64_t>(timeoutNanoseconds / microsecondResolution);
    if (timeoutNanoseconds == std::numeric_limits<uint64_t>::max()) {
        enableTimeout = false;
        timeoutMicroseconds = NEO::TimeoutControls::maxTimeout;
    }

    const auto waitStatus = csr->waitForCompletionWithTimeout(NEO::WaitParams{false, enableTimeout, false, timeoutMicroseconds}, taskCountToWait);
    if (waitStatus == NEO::WaitStatus::notReady) {
        return ZE_RESULT_NOT_READY;
    }
    if (waitStatus == NEO::WaitStatus::gpuHang) {
        postSyncOperations(true);
        return ZE_RESULT_ERROR_DEVICE_LOST;
    }

    if (csr->isTbxMode()) {
        downloadAllocations();
    }
    postSyncOperations(false);
    getCsr()->pollForAubCompletion();

    return ZE_RESULT_SUCCESS;
}

void CommandQueue::printKernelsPrintfOutput(bool hangDetected) {
    for (auto &kernelWeakPtr : this->printfKernelContainer) {
        std::lock_guard<std::mutex> lock(this->getDevice()->printfKernelMutex);
        if (!kernelWeakPtr.expired()) {
            kernelWeakPtr.lock()->printPrintfOutput(hangDetected);
        }
    }
    this->printfKernelContainer.clear();
}

void CommandQueue::checkAssert() {
    bool valueExpected = true;
    bool hadAssert = cmdListWithAssertExecuted.compare_exchange_strong(valueExpected, false);

    if (hadAssert) {
        UNRECOVERABLE_IF(device->getNEODevice()->getRootDeviceEnvironment().assertHandler.get() == nullptr);
        device->getNEODevice()->getRootDeviceEnvironment().assertHandler->printAssertAndAbort();
    }
}

void CommandQueue::postSyncOperations(bool hangDetected) {
    printKernelsPrintfOutput(hangDetected);
    checkAssert();

    if (NEO::Debugger::isDebugEnabled(internalUsage) && device->getL0Debugger() && NEO::debugManager.flags.DebuggerLogBitmask.get()) {
        device->getL0Debugger()->printTrackedAddresses(csr->getOsContext().getContextId());
    }

    unregisterCsrClient();
}

CommandQueue *CommandQueue::create(Device *device, NEO::CommandStreamReceiver *csr,
                                   const ze_command_queue_desc_t *desc, bool isCopyOnly, bool isInternal, bool immediateCmdListQueue, ze_result_t &returnValue) {
    CommandQueueAllocatorFn allocator = nullptr;
    auto gfxCoreFamily = device->getNEODevice()->getRenderCoreFamily();
    if (gfxCoreFamily < NEO::maxCoreEnumValue) {
        allocator = commandQueueFactory[gfxCoreFamily];
    }

    CommandQueue *commandQueue = nullptr;
    returnValue = ZE_RESULT_ERROR_UNINITIALIZED;
    if (!allocator) {
        return nullptr;
    }

    commandQueue = (*allocator)(device, csr, desc);
    returnValue = commandQueue->initialize(isCopyOnly, isInternal, immediateCmdListQueue);
    if (returnValue != ZE_RESULT_SUCCESS) {
        commandQueue->destroy();
        commandQueue = nullptr;
        return nullptr;
    }

    commandQueue->initializeCsrResources();

    return commandQueue;
}

void CommandQueue::initializeCsrResources() {
    this->csr->initializeResourcesAndDirectSubmission(this->device->getDevicePreemptionMode());
    if (this->cmdListHeapAddressModel == NEO::HeapAddressModel::globalStateless) {
        this->csr->createGlobalStatelessHeap();
    }
}

void CommandQueue::unregisterCsrClient() {
    this->csr->unregisterClient(this);
}

void CommandQueue::registerCsrClient() {
    if (this->csrClientRegistered.load()) {
        return;
    }
    this->csr->registerClient(this, this->csrClientRegistered);
}

ze_result_t CommandBufferManager::initialize(Device *device, size_t sizeRequested) {
    size_t alignedSize = alignUp<size_t>(sizeRequested, MemoryConstants::pageSize64k);

    auto &rootDeviceEnvironment = device->getNEODevice()->getRootDeviceEnvironment();
    auto &productHelper = rootDeviceEnvironment.getHelper<NEO::ProductHelper>();

    if (NEO::CommandBufferPoolAllocator::isEnabled(productHelper)) {
        auto &poolAllocator = device->getNEODevice()->getCommandBufferPoolAllocator();
        buffers[BufferAllocation::first] = poolAllocator.allocate(alignedSize);
        buffers[BufferAllocation::second] = poolAllocator.allocate(alignedSize);
    }

    NEO::AllocationProperties properties{device->getRootDeviceIndex(), true, alignedSize,
                                         NEO::AllocationType::commandBuffer,
                                         (device->getNEODevice()->getNumGenericSubDevices() > 1u) /* multiOsContextCapable */,
                                         false,
                                         device->getNEODevice()->getDeviceBitfield()};

    if (!buffers[BufferAllocation::first]) {
        buffers[BufferAllocation::first] = device->obtainReusableAllocation(alignedSize, NEO::AllocationType::commandBuffer);
        if (!buffers[BufferAllocation::first]) {
            buffers[BufferAllocation::first] = device->getNEODevice()->getMemoryManager()->allocateGraphicsMemoryWithProperties(properties);
        }
    }

    if (!buffers[BufferAllocation::second]) {
        buffers[BufferAllocation::second] = device->obtainReusableAllocation(alignedSize, NEO::AllocationType::commandBuffer);
        if (!buffers[BufferAllocation::second]) {
            buffers[BufferAllocation::second] = device->getNEODevice()->getMemoryManager()->allocateGraphicsMemoryWithProperties(properties);
        }
    }

    if (!buffers[BufferAllocation::first] || !buffers[BufferAllocation::second]) {
        return ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY;
    }

    flushId[BufferAllocation::first] = std::make_pair(0u, 0u);
    flushId[BufferAllocation::second] = std::make_pair(0u, 0u);

    return ZE_RESULT_SUCCESS;
}

void CommandBufferManager::destroy(Device *device) {
    auto &poolAllocator = device->getNEODevice()->getCommandBufferPoolAllocator();

    if (auto firstBA = buffers[BufferAllocation::first]) {
        if (firstBA->getParentAllocation() &&
            poolAllocator.isPoolBuffer(firstBA->getParentAllocation())) {
            DEBUG_BREAK_IF(!firstBA->isView());
            poolAllocator.free(firstBA);
        } else {
            device->storeReusableAllocation(*firstBA);
        }
        buffers[BufferAllocation::first] = nullptr;
    }

    if (auto secondBA = buffers[BufferAllocation::second]) {
        if (secondBA->getParentAllocation() &&
            poolAllocator.isPoolBuffer(secondBA->getParentAllocation())) {
            DEBUG_BREAK_IF(!secondBA->isView());
            poolAllocator.free(secondBA);
        } else {
            device->storeReusableAllocation(*secondBA);
        }
        buffers[BufferAllocation::second] = nullptr;
    }
}

NEO::WaitStatus CommandBufferManager::switchBuffers(NEO::CommandStreamReceiver *csr) {
    if (bufferUse == BufferAllocation::first) {
        bufferUse = BufferAllocation::second;
    } else {
        bufferUse = BufferAllocation::first;
    }

    auto waitStatus{NEO::WaitStatus::ready};
    auto completionId = flushId[bufferUse];
    if (completionId.second != 0u) {
        UNRECOVERABLE_IF(csr == nullptr);
        waitStatus = csr->waitForTaskCountWithKmdNotifyFallback(completionId.first, completionId.second, false, NEO::QueueThrottle::MEDIUM);
    }

    return waitStatus;
}

void CommandQueue::handleIndirectAllocationResidency(UnifiedMemoryControls unifiedMemoryControls, std::unique_lock<std::mutex> &lockForIndirect, bool performMigration) {
    NEO::Device *neoDevice = this->device->getNEODevice();
    auto svmAllocsManager = this->device->getDriverHandle()->getSvmAllocsManager();
    auto submittedAsPack = svmAllocsManager->submitIndirectAllocationsAsPack(*(this->csr));

    if (!submittedAsPack) {
        lockForIndirect = this->device->getDriverHandle()->getSvmAllocsManager()->obtainOwnership();
        NEO::ResidencyContainer residencyAllocations;
        svmAllocsManager->addInternalAllocationsToResidencyContainer(neoDevice->getRootDeviceIndex(),
                                                                     residencyAllocations,
                                                                     unifiedMemoryControls.generateMask());
        makeResidentAndMigrate(performMigration, residencyAllocations);
    }
}

void CommandQueue::makeResidentAndMigrate(bool performMigration, const NEO::ResidencyContainer &residencyContainer) {
    if (performMigration) {
        auto pageFaultManager = device->getDriverHandle()->getMemoryManager()->getPageFaultManager();
        for (auto alloc : residencyContainer) {
            if (alloc->getAllocationType() == NEO::AllocationType::svmGpu ||
                alloc->getAllocationType() == NEO::AllocationType::svmCpu) {
                pageFaultManager->moveAllocationToGpuDomain(reinterpret_cast<void *>(alloc->getGpuAddress()));
            }
        }
    }
    for (auto alloc : residencyContainer) {
        alloc->prepareHostPtrForResidency(csr);
        csr->makeResident(*alloc);
    }
}

ze_result_t CommandQueue::getOrdinal(uint32_t *pOrdinal) {
    *pOrdinal = desc.ordinal;
    return ZE_RESULT_SUCCESS;
}

ze_result_t CommandQueue::getIndex(uint32_t *pIndex) {
    *pIndex = desc.index;
    return ZE_RESULT_SUCCESS;
}

ze_result_t CommandQueue::getFlags(ze_command_queue_flags_t *pFlags) {
    *pFlags = desc.flags;
    return ZE_RESULT_SUCCESS;
}

ze_result_t CommandQueue::getMode(ze_command_queue_mode_t *pMode) {
    *pMode = desc.mode;
    return ZE_RESULT_SUCCESS;
}

ze_result_t CommandQueue::getPriority(ze_command_queue_priority_t *pPriority) {
    *pPriority = desc.priority;
    return ZE_RESULT_SUCCESS;
}

QueueProperties CommandQueue::extractQueueProperties(const ze_command_queue_desc_t &desc) {
    QueueProperties queueProperties = {};

    auto baseProperties = static_cast<const ze_base_desc_t *>(desc.pNext);

    if ((desc.flags & ZE_COMMAND_QUEUE_FLAG_COPY_OFFLOAD_HINT) == ZE_COMMAND_QUEUE_FLAG_COPY_OFFLOAD_HINT) {
        queueProperties.copyOffloadHint = true;
    }

    while (baseProperties) {
        if (auto syncDispatchMode = getSyncDispatchMode(baseProperties)) {
            if (syncDispatchMode.has_value()) {
                queueProperties.synchronizedDispatchMode = syncDispatchMode.value();
            }
        } else if (static_cast<uint32_t>(baseProperties->stype) == ZEX_INTEL_STRUCTURE_TYPE_QUEUE_COPY_OPERATIONS_OFFLOAD_HINT_EXP_PROPERTIES) {
            queueProperties.copyOffloadHint = static_cast<const zex_intel_queue_copy_operations_offload_hint_exp_desc_t *>(desc.pNext)->copyOffloadEnabled;
        } else if (static_cast<uint32_t>(baseProperties->stype) == ZE_STRUCTURE_TYPE_QUEUE_PRIORITY_DESC) {
            queueProperties.priorityLevel = static_cast<const ze_queue_priority_desc_t *>(desc.pNext)->priority;
        } else if (static_cast<uint32_t>(baseProperties->stype) == static_cast<uint32_t>(ZE_STRUCTURE_TYPE_QUEUE_THROTTLE_EXT_DESC)) {
            auto throttleDesc = reinterpret_cast<const ze_queue_throttle_ext_desc_t *>(baseProperties);
            queueProperties.throttle = throttleDesc->throttle;
        }

        baseProperties = static_cast<const ze_base_desc_t *>(baseProperties->pNext);
    }

    return queueProperties;
}

void CommandQueue::makeResidentForResidencyContainer(const NEO::ResidencyContainer &residencyContainer) {
    for (auto alloc : residencyContainer) {
        alloc->prepareHostPtrForResidency(csr);
        csr->makeResident(*alloc);
    }
}

} // namespace L0
