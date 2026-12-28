/*
 * Copyright (C) 2021-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/assert_handler/assert_handler.h"
#include "shared/source/command_container/implicit_scaling.h"
#include "shared/source/command_stream/command_stream_receiver.h"
#include "shared/source/command_stream/queue_throttle.h"
#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/device/sub_device.h"
#include "shared/source/helpers/basic_math.h"
#include "shared/source/helpers/compiler_product_helper.h"
#include "shared/source/helpers/gfx_core_helper.h"
#include "shared/source/helpers/hw_info.h"
#include "shared/source/helpers/in_order_cmd_helpers.h"
#include "shared/source/helpers/sleep.h"
#include "shared/source/memory_manager/internal_allocation_storage.h"
#include "shared/source/memory_manager/memory_operations_handler.h"
#include "shared/source/os_interface/os_context.h"
#include "shared/source/os_interface/os_time.h"
#include "shared/source/os_interface/product_helper.h"
#include "shared/source/os_interface/user_fence.h"
#include "shared/source/utilities/host_clock.h"
#include "shared/source/utilities/shared_pool_allocation.h"
#include "shared/source/utilities/staging_buffer_manager.h"
#include "shared/source/utilities/wait_util.h"

#include "level_zero/core/source/device/device.h"
#include "level_zero/core/source/event/event_host_synchronize_wait.h"
#include "level_zero/core/source/event/event_imp.h"
#include "level_zero/core/source/gfx_core_helpers/l0_gfx_core_helper.h"
#include "level_zero/core/source/kernel/kernel.h"
#include "level_zero/driver_experimental/zex_common.h"
#include "level_zero/tools/source/metrics/metric.h"

namespace L0 {
template <typename TagSizeT>
Event *Event::create(const EventDescriptor &eventDescriptor, Device *device, ze_result_t &result) {
    auto neoDevice = device->getNEODevice();
    auto csr = neoDevice->getDefaultEngine().commandStreamReceiver;
    auto &hwInfo = neoDevice->getHardwareInfo();

    auto event = std::make_unique<EventImp<TagSizeT>>(eventDescriptor.index, device, csr->isTbxMode());

    event->eventPoolAllocation = eventDescriptor.eventPoolAllocation;

    if (eventDescriptor.timestampPool) {
        event->setEventTimestampFlag(true);
        event->setSinglePacketSize(EventImp<TagSizeT>::TimestampPacketsT::getSinglePacketSize());
    }
    event->hasKernelMappedTsCapability = eventDescriptor.kernelMappedTsPoolFlag;

    void *baseHostAddress = event->eventPoolAllocation ? event->eventPoolAllocation->getGraphicsAllocation(neoDevice->getRootDeviceIndex())->getUnderlyingBuffer() : nullptr;

    event->totalEventSize = eventDescriptor.totalEventSize;
    event->eventPoolOffset = eventDescriptor.index * event->totalEventSize;
    event->offsetInSharedAlloc = eventDescriptor.offsetInSharedAlloc;
    event->hostAddressFromPool = ptrOffset(baseHostAddress, event->eventPoolOffset + event->offsetInSharedAlloc);
    event->signalScope = eventDescriptor.signalScope;

    if (const auto forceHostSignalScope = NEO::debugManager.flags.ForceHostSignalScope.get(); forceHostSignalScope == 1) {
        event->signalScope |= ZE_EVENT_SCOPE_FLAG_HOST;
    } else if (forceHostSignalScope == 0) {
        event->signalScope &= ~ZE_EVENT_SCOPE_FLAG_HOST;
    }

    event->waitScope = eventDescriptor.waitScope;
    event->csrs.push_back(csr);
    event->maxPacketCount = eventDescriptor.maxPacketsCount;
    event->isFromIpcPool = eventDescriptor.importedIpcPool;
    if ((event->isFromIpcPool || eventDescriptor.ipcPool) && (eventDescriptor.counterBasedFlags == 0)) {
        event->disableImplicitCounterBasedMode();
    }

    if (const auto refreshIntervalInMilliSec = NEO::debugManager.flags.EventTimestampRefreshIntervalInMilliSec.get(); refreshIntervalInMilliSec != -1) {
        constexpr uint32_t milliSecondsToNanoSeconds = 1000000u;
        event->timestampRefreshIntervalInNanoSec = static_cast<uint32_t>(refreshIntervalInMilliSec) * milliSecondsToNanoSeconds;
    } else {
        const auto maxKernelTsValue = maxNBitValue(hwInfo.capabilityTable.kernelTimestampValidBits);
        if (hwInfo.capabilityTable.kernelTimestampValidBits < 64u) {
            event->timestampRefreshIntervalInNanoSec = static_cast<uint64_t>(maxKernelTsValue * neoDevice->getDeviceInfo().profilingTimerResolution) / 2;
        } else {
            event->timestampRefreshIntervalInNanoSec = maxKernelTsValue / 2;
        }
    }

    if (eventDescriptor.counterBasedFlags != 0 || NEO::debugManager.flags.ForceInOrderEvents.get() == 1) {
        event->enableCounterBasedMode(true, eventDescriptor.counterBasedFlags);
        if (!event->isFromIpcPool) {
            if (eventDescriptor.ipcPool) {
                auto node = device->getInOrderSharableEventDataAllocator()->getTag();
                node->initialize();
                event->getInOrderExecEventHelper().initializeFromTagNode(*node, device->getRootDeviceIndex());
            } else {
                event->getInOrderExecEventHelper().initializeLocalTempStorage();
            }
        }
        event->isSharableCounterBased = eventDescriptor.ipcPool;
    }

    // do not reset even if it has been imported, since event pool
    // might have been imported after events being already signaled
    if (event->isFromIpcPool == false) {
        event->resetDeviceCompletionData(true);
    }

    result = event->enableExtensions(eventDescriptor);

    if (result != ZE_RESULT_SUCCESS) {
        return nullptr;
    }
    event->externalEvent = eventDescriptor.externalEvent;

    return event.release();
}

template <typename TagSizeT>
Event *Event::create(EventPool *eventPool, const ze_event_desc_t *desc, Device *device, ze_result_t &result) {
    const auto &sharedTimestampAllocation = eventPool->getSharedTimestampAllocation();
    const EventDescriptor eventDescriptor = {
        .eventPoolAllocation = (eventPool->getCounterBasedFlags() != 0) ? nullptr : &eventPool->getAllocation(),
        .extensions = desc->pNext,
        .offsetInSharedAlloc = sharedTimestampAllocation ? sharedTimestampAllocation->getOffset() : 0,
        .totalEventSize = eventPool->getEventSize(),
        .maxPacketsCount = eventPool->getEventMaxPackets(),
        .counterBasedFlags = eventPool->getCounterBasedFlags(),
        .index = desc->index,
        .signalScope = desc->signal,
        .waitScope = desc->wait,
        .timestampPool = eventPool->isEventPoolTimestampFlagSet(),
        .kernelMappedTsPoolFlag = eventPool->isEventPoolKernelMappedTsFlagSet(),
        .importedIpcPool = eventPool->getImportedIpcPool(),
        .ipcPool = eventPool->isIpcPoolFlagSet(),
        .externalEvent = false,
        .hostVisibleEventPoolAllocation = !eventPool->isEventPoolDeviceAllocationFlagSet(),
    };

    Event *event = Event::create<TagSizeT>(eventDescriptor, device, result);

    if (event) {
        event->setEventPool(eventPool);
    }

    return event;
}

template <typename TagSizeT>
EventImp<TagSizeT>::EventImp(int index, Device *device, bool tbxMode)
    : Event(index, device), tbxMode(tbxMode),
      isHeaplessModeEnabled(device->getCompilerProductHelper().isHeaplessModeEnabled(device->getHwInfo())),
      isDcFlushAllowed(device->getProductHelper().isDcFlushAllowed()),
      isNonCoherentTimestampsModeEnabled(device->getProductHelper().isNonCoherentTimestampsModeEnabled()) {
    contextStartOffset = TimestampPacketsT::getContextStartOffset();
    contextEndOffset = TimestampPacketsT::getContextEndOffset();
    globalStartOffset = TimestampPacketsT::getGlobalStartOffset();
    globalEndOffset = TimestampPacketsT::getGlobalEndOffset();
    timestampSizeInDw = (sizeof(TagSizeT) / sizeof(uint32_t));
    singlePacketSize = device->getL0GfxCoreHelper().getImmediateWritePostSyncOffset();
}

inline uint64_t getEndTimestamp(bool &isOverflowed, const std::pair<uint64_t, uint64_t> &currTs, uint64_t end) {
    const auto &[currStartTs, currEndTs] = currTs;

    if (currEndTs < currStartTs) {
        if (!isOverflowed) {
            isOverflowed = true;
            return currEndTs;
        }
        // if already overflowed, then track the endTs of new overflowing ones
        return std::max(end, currEndTs);
    }
    return isOverflowed ? end : std::max(end, currEndTs);
}

struct EventTimestampRange {
    uint64_t start = 0;
    uint64_t end = 0;
    bool isOverflowed = false;

    void fold(uint64_t currentStart, uint64_t currentEnd) {
        end = getEndTimestamp(isOverflowed, {currentStart, currentEnd}, end);
        start = std::min(start, currentStart);
    }
};

inline bool isUsableTaskCountForHostSync(TaskCountType taskCount) {
    return taskCount && (taskCount != NEO::GraphicsAllocation::objectNotUsed);
}

template <typename TagSizeT>
ze_result_t EventImp<TagSizeT>::calculateProfilingData() {
    EventTimestampRange global{kernelEventCompletionData.getGlobalStartValue(0), kernelEventCompletionData.getGlobalEndValue(0)};
    EventTimestampRange context{kernelEventCompletionData.getContextStartValue(0), kernelEventCompletionData.getContextEndValue(0)};

    // Aggregated storage folds every node and packet into a single packet (slot 0).
    // Otherwise the additional timestamp nodes are kept as separate packets.
    const uint32_t numPackets = isAggregatedEvent(this) ? 1u
                                                        : kernelEventCompletionData.getPacketsUsed() + static_cast<uint32_t>(inOrderExecHelper.getAdditionalTimestampNodesCount());

    for (auto packetId = 0u; packetId < numPackets; packetId++) {
        const auto currentGlobalStart = kernelEventCompletionData.getGlobalStartValue(packetId);
        const auto currentContextStart = kernelEventCompletionData.getContextStartValue(packetId);
        global.fold(currentGlobalStart, kernelEventCompletionData.getGlobalEndValue(packetId));
        context.fold(currentContextStart, kernelEventCompletionData.getContextEndValue(packetId));
        PRINT_STRING(NEO::debugManager.flags.PrintTimestampPacketContents.get(), stdout, "packet: %d, globalStartTS: %llu, globalEndTS: %llu, contextStartTS: %llu, contextEndTS: %llu\n",
                     packetId, currentGlobalStart, global.end, currentContextStart, context.end);
    }

    globalStartTS = global.start;
    globalEndTS = global.end;
    contextStartTS = context.start;
    contextEndTS = context.end;
    return ZE_RESULT_SUCCESS;
}

template <typename TagSizeT>
void EventImp<TagSizeT>::clearTimestampTagData(uint32_t partitionCount, NEO::TagNodeBase *newNode) {
    auto node = newNode;
    auto hostAddress = node->getCpuBase();

    const std::array<TagSizeT, 4> data = {Event::STATE_INITIAL, Event::STATE_INITIAL, Event::STATE_INITIAL, Event::STATE_INITIAL};
    constexpr size_t copySize = data.size() * sizeof(TagSizeT);

    for (uint32_t i = 0; i < partitionCount; i++) {
        memcpy_s(hostAddress, copySize, data.data(), copySize);

        hostAddress = ptrOffset(hostAddress, singlePacketSize);
    }

    const bool uploadToSimulation = (partitionCount > 0) && !csrs.empty() && (csrs[0]->isTbxMode() || csrs[0]->isAubMode());
    if (!uploadToSimulation) {
        return;
    }

    uint64_t tagOffset = 0;
    for (uint32_t i = 0; i < partitionCount; i++) {
        csrs[0]->writeTagAllocationChunkToSimulation(*node, tagOffset, copySize);
        tagOffset += singlePacketSize;
    }
}

template <typename TagSizeT>
void EventImp<TagSizeT>::assignKernelEventCompletionData(void *address) {
    if (isAggregatedEvent(this)) {
        assignAggregatedEventCompletionData();
        return;
    }

    const uint32_t packetsUsed = kernelEventCompletionData.getPacketsUsed();

    uint32_t packetId = 0;
    auto assignNodePackets = [&](void *nodeAddress) {
        for (uint32_t nodePacketId = 0; nodePacketId < packetsUsed; nodePacketId++, packetId++) {
            kernelEventCompletionData.assignDataToAllTimestamps(packetId, ptrOffset(nodeAddress, nodePacketId * singlePacketSize));
        }
    };

    assignNodePackets(address);

    // Account for additional timestamp nodes
    for (size_t nodeId = 0; nodeId < inOrderExecHelper.getAdditionalTimestampNodesCount(); nodeId++) {
        assignNodePackets(inOrderExecHelper.getAdditionalTimestampNode(nodeId)->getCpuBase());
    }
}

template <typename TagSizeT>
template <typename PredicateT>
bool EventImp<TagSizeT>::allTimestampNodes(PredicateT &&predicate) const {
    for (size_t nodeId = 0; nodeId < inOrderExecHelper.getTimestampNodesCount(); nodeId++) {
        if (!predicate(inOrderExecHelper.getTimestampNode(nodeId))) {
            return false;
        }
    }
    for (size_t nodeId = 0; nodeId < inOrderExecHelper.getAdditionalTimestampNodesCount(); nodeId++) {
        if (!predicate(inOrderExecHelper.getAdditionalTimestampNode(nodeId))) {
            return false;
        }
    }
    return true;
}

template <typename TagSizeT>
void EventImp<TagSizeT>::assignAggregatedEventCompletionData() {
    const uint32_t packetsPerNode = kernelEventCompletionData.getPacketsUsed();
    std::optional<EventTimestampRange> global;
    std::optional<EventTimestampRange> context;

    auto foldPacket = [](std::optional<EventTimestampRange> &range, uint64_t currentStart, uint64_t currentEnd) {
        if (!range) {
            range = EventTimestampRange{currentStart, currentEnd};
        }
        range->fold(currentStart, currentEnd);
    };

    allTimestampNodes([&](NEO::TagNodeBase *node) {
        for (uint32_t packetId = 0; packetId < packetsPerNode; packetId++) {
            const void *packetAddress = ptrOffset(node->getCpuBase(), packetId * this->singlePacketSize);
            auto readTimestamp = [packetAddress](size_t offset) -> uint64_t { return *static_cast<const TagSizeT *>(ptrOffset(packetAddress, offset)); };

            foldPacket(global, readTimestamp(this->getGlobalStartOffset()), readTimestamp(this->getGlobalEndOffset()));
            foldPacket(context, readTimestamp(this->getContextStartOffset()), readTimestamp(this->getContextEndOffset()));
        }
        return true;
    });

    const auto globalRange = global.value_or(EventTimestampRange{});
    const auto contextRange = context.value_or(EventTimestampRange{});
    const std::array<TagSizeT, 4> folded = {static_cast<TagSizeT>(contextRange.start), static_cast<TagSizeT>(globalRange.start),
                                            static_cast<TagSizeT>(contextRange.end), static_cast<TagSizeT>(globalRange.end)};
    kernelEventCompletionData.assignDataToAllTimestamps(0, folded.data());
}

template <typename TagSizeT>
bool EventImp<TagSizeT>::pollHostPartitionCounters(const uint64_t *hostAddress, uint64_t waitValue, int64_t timeSinceWait, bool blockOnMiss) const {
    const auto hostPartitions = inOrderExecHelper.getEventData()->hostPartitions;
    const auto partitionOffset = device->getL0GfxCoreHelper().getImmediateWritePostSyncOffset();

    for (uint32_t partition = 0; partition < hostPartitions; partition++) {
        if (!NEO::WaitUtils::pollFunctionWithPredicate<const uint64_t>(hostAddress, waitValue, std::greater_equal<uint64_t>(), timeSinceWait,
                                                                       NEO::WaitUtils::counterValueForHostSync,
                                                                       NEO::WaitUtils::waitPkgThresholdForHostSyncInMicroSeconds, blockOnMiss)) {
            return false;
        }
        hostAddress = ptrOffset(hostAddress, partitionOffset);
    }
    return true;
}

template <typename TagSizeT>
ze_result_t EventImp<TagSizeT>::queryCounterBasedEventStatus(int64_t timeSinceWait, bool blockOnMiss) {
    if (!inOrderExecHelper.isDataAssigned()) {
        return reportEmptyCbEventAsReady ? ZE_RESULT_SUCCESS : ZE_RESULT_NOT_READY;
    }

    if (!inOrderExecHelper.getBaseHostCpuAddress()) {
        return ZE_RESULT_ERROR_INVALID_SYNCHRONIZATION_OBJECT;
    }

    const auto waitValue = getInOrderExecBaseSignalValue();

    if (!inOrderExecHelper.isCounterAlreadyDone(waitValue, this->getInOrderAllocationOffset())) {
        bool signaled = false;
        if (this->cbEventWithProfiling) {
            this->refreshTimestampCompletionData();
            signaled = this->isTimestampPopulated();
        } else {
            signaled = pollHostPartitionCounters(getInOrderCounterHostAddress(), waitValue, timeSinceWait, blockOnMiss);
        }

        if (!signaled) {
            return ZE_RESULT_NOT_READY;
        }
        inOrderExecHelper.setLastWaitedCounterValue(waitValue, this->getInOrderAllocationOffset());
    }

    handleSuccessfulHostSynchronization();

    return ZE_RESULT_SUCCESS;
}

template <typename TagSizeT>
ze_result_t EventImp<TagSizeT>::queryCounterBasedEventWithProfilingStatus(int64_t timeSinceWait, bool blockOnMiss) {
    if (handlePreQueryStatusOperationsAndCheckCompletion()) {
        return ZE_RESULT_SUCCESS;
    }
    if (!isPatchPreambleReady(timeSinceWait, blockOnMiss)) {
        return ZE_RESULT_NOT_READY;
    }

    assignKernelEventCompletionData(getHostAddress());
    calculateProfilingData();
    if (!this->isTimestampPopulated()) {
        return ZE_RESULT_NOT_READY;
    }

    inOrderExecHelper.setLastWaitedCounterValue(getInOrderExecBaseSignalValue(), this->getInOrderAllocationOffset());
    handleSuccessfulHostSynchronization();
    return ZE_RESULT_SUCCESS;
}

template <typename TagSizeT>
TaskCountType EventImp<TagSizeT>::getTaskCount(const NEO::CommandStreamReceiver &csr) const {
    auto contextId = csr.getOsContext().getContextId();

    auto allocation = getAllocation(this->device);
    TaskCountType taskCount = allocation ? allocation->getTaskCount(contextId) : 0;

    if (inOrderExecHelper.isDataAssigned()) {
        if (inOrderExecHelper.getDeviceCounterAllocation()) {
            taskCount = std::max(taskCount, inOrderExecHelper.getDeviceCounterAllocation()->getTaskCount(contextId));
        } else {
            DEBUG_BREAK_IF(true); // external allocation - not able to download
        }
    }

    return taskCount;
}

template <typename TagSizeT>
NEO::WaitStatus EventImp<TagSizeT>::tryKmdWaitForHostSynchronize(NEO::CommandStreamReceiver &csrForCacheFlush,
                                                                 bool cacheFlushRequiredForHostSync,
                                                                 TaskCountType &taskCountToWaitForCacheFlush,
                                                                 bool &taskCountWaitedForCacheFlush,
                                                                 uint64_t timeoutNanoseconds) {
    if (!cacheFlushRequiredForHostSync) {
        return NEO::WaitStatus::notReady;
    }

    if (!isUsableTaskCountForHostSync(taskCountToWaitForCacheFlush)) {
        taskCountToWaitForCacheFlush = flushTagUpdateForHostSync(csrForCacheFlush);
    }
    const auto taskCountToWait = taskCountToWaitForCacheFlush;
    if (!isUsableTaskCountForHostSync(taskCountToWait)) {
        return NEO::WaitStatus::notReady;
    }

    auto flushStampToWait = csrForCacheFlush.obtainCurrentFlushStamp();
    if (flushStampToWait == 0) {
        flushStampToWait = taskCountToWait;
    }

    const auto waitStatus = timeoutNanoseconds == std::numeric_limits<uint64_t>::max()
                                ? csrForCacheFlush.waitForTaskCountWithKmdNotifyFallback(taskCountToWait,
                                                                                         flushStampToWait,
                                                                                         false,
                                                                                         NEO::QueueThrottle::LOW)
                                : csrForCacheFlush.waitForTaskCountWithKmdNotifyFallback(taskCountToWait,
                                                                                         flushStampToWait,
                                                                                         false,
                                                                                         NEO::QueueThrottle::LOW,
                                                                                         timeoutNanoseconds);
    if (waitStatus == NEO::WaitStatus::ready) {
        csrForCacheFlush.updateHostObservedCompletedTaskCount(taskCountToWait);
        taskCountWaitedForCacheFlush = true;
        taskCountToWaitForCacheFlush = 0;
    }
    return waitStatus;
}

template <typename TagSizeT>
NEO::WaitStatus EventImp<TagSizeT>::tryUserFenceWaitForHostSynchronize(int64_t timeSinceWait) {
    auto *csr = csrs[0];
    if (!csr->waitUserFenceSupported(nullptr)) {
        return NEO::WaitStatus::notReady;
    }

    if (handlePreQueryStatusOperationsAndCheckCompletion()) {
        return NEO::WaitStatus::ready;
    }

    if (!isPatchPreambleReady(timeSinceWait, true)) {
        return NEO::WaitStatus::notReady;
    }

    constexpr auto eventPacketWidth = sizeof(TagSizeT) == sizeof(uint64_t) ? NEO::UserFenceValueWidth::u64 : NEO::UserFenceValueWidth::u32;
    const bool packetUserFenceWaitSupported = (csr->getActivePartitions() == 1u);

    const int64_t packetWaitTimeout = NEO::debugManager.flags.EventHostSynchronizeLinuxUserFenceKmdWaitTimeoutNanoseconds.get();

    auto waitForPacket = [&](const void *queryAddress) -> bool {
        auto typedAddress = static_cast<const TagSizeT *>(queryAddress);
        const auto clearedValue = static_cast<TagSizeT>(Event::STATE_CLEARED);
        if (*typedAddress != clearedValue) {
            return true;
        }

        return csr->waitUserFence(NEO::UserFenceWaitOperation::notEqual, static_cast<uint64_t>(clearedValue), castToUint64(typedAddress), eventPacketWidth,
                                  packetWaitTimeout, false, this->externalInterruptId, getAllocation(this->device), nullptr);
    };

    auto waitForPackets = [&](const void *baseAddress, uint32_t packetsToCheck) -> bool {
        for (uint32_t packetId = 0; packetId < packetsToCheck; packetId++) {
            if (!waitForPacket(ptrOffset(baseAddress, packetId * this->singlePacketSize + this->getCompletionFieldOffset()))) {
                return false;
            }
        }
        return true;
    };

    auto toWaitStatus = [](bool ready) { return ready ? NEO::WaitStatus::ready : NEO::WaitStatus::notReady; };

    if (this->cbEventWithProfiling && inOrderExecHelper.hasTimestampNodes()) {
        if (!packetUserFenceWaitSupported) {
            return NEO::WaitStatus::notReady;
        }

        return toWaitStatus(allTimestampNodes([&](NEO::TagNodeBase *node) {
            return waitForPackets(node->getCpuBase(), kernelEventCompletionData.getPacketsUsed());
        }));
    }

    if (isCounterBased() || inOrderExecHelper.isDataAssigned()) {
        if (!inOrderExecHelper.isDataAssigned() || !inOrderExecHelper.getBaseHostCpuAddress()) {
            return NEO::WaitStatus::notReady;
        }

        return toWaitStatus(csr->waitUserFence(static_cast<TaskCountType>(getInOrderExecBaseSignalValue()), castToUint64(getInOrderCounterHostAddress()), packetWaitTimeout, false,
                                               this->externalInterruptId, getInOrderCounterHostAllocation(), nullptr));
    }

    if (!packetUserFenceWaitSupported || !getAllocation(this->device)) {
        return NEO::WaitStatus::notReady;
    }

    return toWaitStatus(waitForPackets(getHostAddress(), std::max(kernelEventCompletionData.getPacketsUsed(), getMaxPacketsCount())));
}

template <typename TagSizeT>
void EventImp<TagSizeT>::downloadAllTbxAllocations() {
    for (auto &csr : csrs) {
        auto taskCount = getTaskCount(*csr);
        if (taskCount == NEO::GraphicsAllocation::objectNotUsed) {
            taskCount = csr->peekLatestFlushedTaskCount();
        }
        csr->downloadAllocations(false, taskCount);
    }

    for (const auto &[previousContextCsr, previousContextTaskCount] : this->signalerPreviousContexts) {
        previousContextCsr->downloadAllocations(true, previousContextTaskCount);
    }

    for (auto &engine : this->device->getNEODevice()->getMemoryManager()->getRegisteredEngines()[this->device->getRootDeviceIndex()]) {
        if (!engine.commandStreamReceiver->isInitialized()) {
            continue;
        }
        auto taskCount = getTaskCount(*engine.commandStreamReceiver);

        if (taskCount != NEO::GraphicsAllocation::objectNotUsed) {
            engine.commandStreamReceiver->downloadAllocations(false, taskCount);
        }
    }
}

template <typename TagSizeT>
void EventImp<TagSizeT>::handleSuccessfulHostSynchronization() {
    csrs[0]->pollForAubCompletion();

    if (this->tbxMode) {
        downloadAllTbxAllocations();
    }
    this->setIsCompleted();

    for (auto &csr : csrs) {
        // Prefer this event's own completed task count, captured on the signaling CSR at signal
        // time. Reading *csr->getTagAddress() directly can sample the tag before the GPU's write
        // is visible, under-reporting completion and leaving still-referenced temporary
        // allocations on the reuse list. Fall back to the tag for events with no recorded signal
        // on this CSR (e.g. host-signaled events).
        TaskCountType cleanupTaskCount = 0;
        if (!this->getCleanupTaskCount(csr, cleanupTaskCount)) {
            cleanupTaskCount = csr->getTagAddress() ? *csr->getTagAddress() : 0;
        } else if (this->signalCompletesPriorWork) {
            csr->updateHostObservedCompletedTaskCount(cleanupTaskCount);
        }
        csr->getInternalAllocationStorage()->cleanAllocationList(cleanupTaskCount, NEO::AllocationUsage::TEMPORARY_ALLOCATION);
    }

    inOrderExecHelper.releaseNotUsedTempTimestampNodes();
    device->getDriverHandle()->getStagingBufferManager()->resetDetectedPtrs();
}

template <typename TagSizeT>
ze_result_t EventImp<TagSizeT>::queryStatusEventPackets(int64_t timeSinceWait, bool blockOnMiss) {
    assignKernelEventCompletionData(getHostAddress());
    const uint32_t packets = kernelEventCompletionData.getPacketsUsed();

    auto isPacketSignaled = [&](const void *queryAddress) {
        return NEO::WaitUtils::pollFunctionWithPredicate<const TagSizeT>(static_cast<const TagSizeT *>(queryAddress), static_cast<TagSizeT>(Event::STATE_CLEARED),
                                                                         std::not_equal_to<TagSizeT>(), timeSinceWait, NEO::WaitUtils::counterValueForHostSync,
                                                                         NEO::WaitUtils::waitPkgThresholdForHostSyncInMicroSeconds, blockOnMiss);
    };

    for (uint32_t packetId = 0; packetId < packets; packetId++) {
        const void *queryAddress = isEventTimestampFlagSet()
                                       ? kernelEventCompletionData.getContextEndAddress(packetId)
                                       : kernelEventCompletionData.getContextStartAddress(packetId);
        if (!isPacketSignaled(queryAddress)) {
            return ZE_RESULT_NOT_READY;
        }
    }

    const auto completionFieldHostAddress = getCompletionFieldHostAddress();
    for (uint32_t packetId = packets; packetId < getMaxPacketsCount(); packetId++) {
        if (!isPacketSignaled(ptrOffset(completionFieldHostAddress, packetId * this->singlePacketSize))) {
            return ZE_RESULT_NOT_READY;
        }
    }

    handleSuccessfulHostSynchronization();
    this->statusQueryAssignedCompletionData = true;

    return ZE_RESULT_SUCCESS;
}

template <typename TagSizeT>
bool EventImp<TagSizeT>::tbxDownload(NEO::CommandStreamReceiver &csr, TbxDownloadState &state) {
    const auto contextId = csr.getOsContext().getContextId();
    auto downloadIfUsed = [&](NEO::GraphicsAllocation *allocation, bool &downloaded) {
        if (!downloaded && allocation && allocation->isUsedByOsContext(contextId)) {
            csr.downloadAllocation(*allocation);
            downloaded = true;
        }
    };

    downloadIfUsed(this->getAllocation(this->device), state.eventAllocation);
    downloadIfUsed(getInOrderCounterHostAllocation(), state.inOrderAllocation);
    downloadIfUsed(inOrderExecHelper.getPatchPreambleHostAllocation(), state.patchPreambleAllocation);

    return !state.isComplete();
}

template <typename TagSizeT>
void EventImp<TagSizeT>::tbxDownload(NEO::Device &device, TbxDownloadState &state) {
    for (auto const &engine : device.getAllEngines()) {
        if (engine.commandStreamReceiver->isInitialized() && !tbxDownload(*engine.commandStreamReceiver, state)) {
            break;
        }
    }

    for (auto &csr : device.getSecondaryCsrs()) {
        if (csr->isInitialized() && !tbxDownload(*csr, state)) {
            break;
        }
    }
}

template <typename TagSizeT>
void EventImp<TagSizeT>::downloadTbxAllocationsForQuery() {
    TbxDownloadState state{
        .eventAllocation = (this->getAllocation(this->device) == nullptr),
        .inOrderAllocation = (inOrderExecHelper.getDeviceCounterAllocation() == nullptr),
        .patchPreambleAllocation = (inOrderExecHelper.getPatchPreambleHostAllocation() == nullptr),
    };

    DEBUG_BREAK_IF(inOrderExecHelper.isDataAssigned() && (inOrderExecHelper.getDeviceCounterAllocation() == nullptr)); //  external allocation - not able to download

    auto neoDevice = this->device->getNEODevice();
    tbxDownload(*neoDevice, state);
    if (!state.isComplete()) {
        for (auto &subDevice : neoDevice->getRootDevice()->getSubDevices()) {
            tbxDownload(*subDevice, state);
        }
    }
}

template <typename TagSizeT>
bool EventImp<TagSizeT>::handlePreQueryStatusOperationsAndCheckCompletion() {
    if (inOrderExecHelper.is2WayIpcSharingEnabled()) {
        refreshImported2WayIpcCbData();
    }

    if (metricNotification != nullptr && eventPoolAllocation) {
        hostEventSetValue(metricNotification->isNotificationReady() ? Event::STATE_SIGNALED : Event::STATE_INITIAL);
    }

    if (this->tbxMode) {
        downloadTbxAllocationsForQuery();
    }

    return !this->isFromIpcPool && isAlreadyCompleted();
}

template <typename TagSizeT>
ze_result_t EventImp<TagSizeT>::queryStatus(int64_t timeSinceWait, bool blockOnMiss) {
    if (handlePreQueryStatusOperationsAndCheckCompletion()) {
        return ZE_RESULT_SUCCESS;
    }

    if (!isPatchPreambleReady(timeSinceWait, blockOnMiss)) {
        return ZE_RESULT_NOT_READY;
    }

    return (isCounterBased() || this->inOrderExecHelper.isDataAssigned()) ? queryCounterBasedEventStatus(timeSinceWait, blockOnMiss)
                                                                          : queryStatusEventPackets(timeSinceWait, blockOnMiss);
}

template <typename TagSizeT>
ze_result_t EventImp<TagSizeT>::hostEventSetValueTimestamps(Event::State eventState) {
    if (isCounterBased() && !inOrderExecHelper.hasTimestampNodes() && !getAllocation(this->device)) {
        return ZE_RESULT_SUCCESS;
    }

    if (isAggregatedEvent(this)) {
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }

    auto baseHostAddr = getHostAddress();
    auto baseGpuAddr = getGpuAddress(device);

    auto eventVal = static_cast<TagSizeT>(eventState);
    auto timestampStart = static_cast<TagSizeT>(eventState);
    auto timestampEnd = static_cast<TagSizeT>(eventState);
    if (eventState == Event::STATE_SIGNALED) {
        if (this->gpuStartTimestamp != 0u) {
            timestampStart = static_cast<TagSizeT>(this->gpuStartTimestamp);
        }
        if (this->gpuEndTimestamp != 0u) {
            timestampEnd = static_cast<TagSizeT>(this->gpuEndTimestamp);
        }
    }

    const auto writeRegionEnd = castToUint64(ptrOffset(baseHostAddr, static_cast<size_t>(maxPacketCount) * singlePacketSize));

    constexpr uint32_t timestampsPerPacket = 4u;
    const std::array<TagSizeT, timestampsPerPacket> copyData = {{timestampStart, timestampStart, timestampEnd, timestampEnd}};
    constexpr size_t copySize = copyData.size() * sizeof(TagSizeT);

    const uint32_t packetsToSet = kernelEventCompletionData.getPacketsUsed();
    uint32_t packets = 0;
    for (; (packets < packetsToSet) && (castToUint64(baseHostAddr) < writeRegionEnd); packets++) {
        copyDataToEventAlloc(baseHostAddr, baseGpuAddr, copySize, copyData.data());

        baseHostAddr = ptrOffset(baseHostAddr, singlePacketSize);
        baseGpuAddr += singlePacketSize;
    }
    baseHostAddr = ptrOffset(baseHostAddr, this->contextEndOffset);
    baseGpuAddr += this->contextEndOffset;
    setRemainingPackets(eventVal, baseGpuAddr, baseHostAddr, packets);

    UNRECOVERABLE_IF(packetsToSet > NEO::TimestampPacketConstants::preferredPacketCount);
    if (!kernelEventCompletionData.areTimestampPacketsAllocated()) {
        return ZE_RESULT_SUCCESS;
    }

    std::array<TagSizeT, timestampsPerPacket * NEO::TimestampPacketConstants::preferredPacketCount> tagValues;
    tagValues.fill(eventVal);
    assignKernelEventCompletionData(tagValues.data());

    return ZE_RESULT_SUCCESS;
}

template <typename TagSizeT>
void EventImp<TagSizeT>::copyTbxData(uint64_t dstGpuVa, size_t copySize) {
    auto alloc = getAllocation(device);
    if (!alloc) {
        DEBUG_BREAK_IF(true);
        return;
    }

    constexpr uint32_t allBanks = std::numeric_limits<uint32_t>::max();

    if (alloc->isTbxWritable(allBanks)) {
        // initialize full page tables for the first time
        csrs[0]->writeMemory(*alloc, false, 0, 0);
    }

    auto offset = ptrDiff(dstGpuVa, alloc->getGpuAddress());

    csrs[0]->writeMemory(*alloc, true, offset, copySize);

    alloc->setTbxWritable(false, allBanks);
}

template <typename TagSizeT>
void EventImp<TagSizeT>::copyDataToEventAlloc(void *dstHostAddr, uint64_t dstGpuVa, size_t copySize, const void *copyData) {
    memcpy_s(dstHostAddr, copySize, copyData, copySize);

    if (this->tbxMode) {
        copyTbxData(dstGpuVa, copySize);
    }
}

template <typename TagSizeT>
ze_result_t EventImp<TagSizeT>::hostEventSetValue(Event::State eventState) {
    if (!hostAddressFromPool && !inOrderExecHelper.hasTimestampNodes()) {
        return ZE_RESULT_ERROR_INVALID_NULL_POINTER;
    }

    if (isEventTimestampFlagSet()) {
        return hostEventSetValueTimestamps(eventState);
    }

    if (isCounterBased()) {
        return ZE_RESULT_SUCCESS;
    }

    static_assert(sizeof(TagSizeT) <= sizeof(uint64_t));
    auto eventVal = static_cast<TagSizeT>(eventState);

    auto basePacketHostAddr = getCompletionFieldHostAddress();
    auto basePacketGpuAddr = getCompletionFieldGpuAddress(device);
    const auto eventEnd = castToUint64(ptrOffset(getHostAddress(), totalEventSize));

    auto packetHostAddr = basePacketHostAddr;
    auto packetGpuAddr = basePacketGpuAddr;

    const uint32_t packetsToSet = kernelEventCompletionData.getPacketsUsed();
    uint32_t packets = 0;
    for (; (packets < packetsToSet) && (castToUint64(packetHostAddr) < eventEnd); packets++) {
        packetHostAddr = ptrOffset(packetHostAddr, this->singlePacketSize);
        packetGpuAddr = ptrOffset(packetGpuAddr, this->singlePacketSize);
    }

    if (packets > 0) {
        const size_t totalSizeToCopy = packets * this->singlePacketSize;
        const size_t numElements = totalSizeToCopy / sizeof(uint64_t);
        StackVec<uint64_t, 16 * 4> tempCopyData; // 16 packets, 4 timestamps
        tempCopyData.resize(numElements, static_cast<uint64_t>(eventVal));
        copyDataToEventAlloc(basePacketHostAddr, basePacketGpuAddr, totalSizeToCopy, tempCopyData.data());
    }
    setRemainingPackets(eventVal, packetGpuAddr, packetHostAddr, packets);

    return ZE_RESULT_SUCCESS;
}

template <typename TagSizeT>
ze_result_t EventImp<TagSizeT>::hostSignal(bool allowCounterBased) {
    if (!allowCounterBased && this->isCounterBased()) {
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }

    ze_result_t status = ZE_RESULT_SUCCESS;

    if (!isCounterBased() || isEventTimestampFlagSet()) {
        status = hostEventSetValue(Event::STATE_SIGNALED);
    }

    if (status == ZE_RESULT_SUCCESS) {
        this->setIsCompleted();
    }
    return status;
}

template <typename TagSizeT>
ze_result_t EventImp<TagSizeT>::waitForUserFence(uint64_t timeout, int64_t timeSinceWait) {
    if (handlePreQueryStatusOperationsAndCheckCompletion()) {
        return ZE_RESULT_SUCCESS;
    }

    if (!isPatchPreambleReady(timeSinceWait, timeout != 0)) {
        return ZE_RESULT_NOT_READY;
    }

    if (!inOrderExecHelper.isDataAssigned()) {
        return ZE_RESULT_SUCCESS;
    }

    if (!csrs[0]->waitUserFence(getInOrderExecBaseSignalValue(), castToUint64(getInOrderCounterHostAddress()), timeout, true, this->externalInterruptId,
                                getInOrderCounterHostAllocation(), inOrderExecHelper.getInterruptFence())) {
        return ZE_RESULT_NOT_READY;
    }

    handleSuccessfulHostSynchronization();

    return ZE_RESULT_SUCCESS;
}

template <typename TagSizeT>
ze_result_t EventImp<TagSizeT>::hostSynchronize(uint64_t timeout) {
    if (Event::isBeingUsedInActiveGraphRecording(this)) {
        return ZE_RESULT_ERROR_GRAPH_CAPTURE_UNSUPPORTED;
    }

    if (getIsSignalledAsGraphInternalEvent()) {
        return ZE_RESULT_ERROR_GRAPH_INTERNAL_EVENT;
    }

    if (NEO::debugManager.flags.AbortHostSyncOnNonHostVisibleEvent.get()) {
        UNRECOVERABLE_IF(!this->isSignalScope(ZE_EVENT_SCOPE_FLAG_HOST));
    }

    if (this->csrs[0]->getType() == NEO::CommandStreamReceiverType::aub) {
        this->csrs[0]->pollForAubCompletion();
        return ZE_RESULT_SUCCESS;
    }

    if (NEO::debugManager.flags.OverrideEventSynchronizeTimeout.get() != -1) {
        timeout = NEO::debugManager.flags.OverrideEventSynchronizeTimeout.get();
    }
    constexpr uint64_t infiniteTimeout = std::numeric_limits<uint64_t>::max();

    auto neoDevice = this->device->getNEODevice();
    auto selectedCsrForCacheFlush = this->getCsrForCacheFlush();
    auto csrForCacheFlush = selectedCsrForCacheFlush ? selectedCsrForCacheFlush : neoDevice->getDefaultEngine().commandStreamReceiver;
    const bool cacheFlushRequiredForHostSync = this->isCacheFlushRequiredForHostSync();
    const bool secondaryContextsSupported = this->device->getGfxCoreHelper().areSecondaryContextsSupported();
    const bool kmdWaitStrategy = (NEO::debugManager.flags.EventHostSynchronizeWaitStrategy.get() == 3);
    const bool waitForTaskCountUsingKmd = kmdWaitStrategy &&
                                          cacheFlushRequiredForHostSync &&
                                          EventHostSynchronize::isNativeWddm(*csrForCacheFlush) &&
                                          neoDevice->getHardwareInfo().capabilityTable.isIntegratedDevice;
    const bool waitForUserFenceUsingKmd = kmdWaitStrategy &&
                                          NEO::debugManager.flags.EventHostSynchronizeLinuxUserFenceKmdWait.get() &&
                                          (timeout == infiniteTimeout) &&
                                          EventHostSynchronize::isDrm(*csrs[0]) &&
                                          !NEO::EngineHelpers::isBcs(csrs[0]->getOsContext().getEngineType()) &&
                                          csrs[0]->waitUserFenceSupported(nullptr) &&
                                          this->isLinuxUserFenceKmdWaitEnabled() &&
                                          (this->metricNotification == nullptr);
    const auto monitoredFenceKmdWaitTimeoutNs = static_cast<uint64_t>(std::max<int64_t>(NEO::debugManager.flags.EventHostSynchronizeWindowsDiscreteKmdWaitTimeoutNanoseconds.get(), 0));
    NEO::FlushStamp signalFlushStamp = 0;
    bool waitForMonitoredFenceUsingKmd = kmdWaitStrategy &&
                                         this->isWindowsDiscreteKmdWaitEnabled() &&
                                         !cacheFlushRequiredForHostSync &&
                                         (this->csrs.size() == 1u) &&
                                         (this->metricNotification == nullptr) &&
                                         !Event::isAggregatedEvent(this) &&
                                         this->getSignalFlushStamp(this->csrs[0], signalFlushStamp);
    const auto kmdWaitInitialPollUs = std::max<int64_t>(NEO::debugManager.flags.EventHostSynchronizeKmdWaitInitialPollMicroseconds.get(), 0);
    TaskCountType taskCountToWaitForCacheFlush = 0;
    bool taskCountWaitedForCacheFlush = false;

    if (cacheFlushRequiredForHostSync && !secondaryContextsSupported) {
        taskCountToWaitForCacheFlush = flushTagUpdateForHostSync(*csrForCacheFlush);
    }

    const auto waitStartTime = NEO::HostClock::getCurrentTimeInNs();
    auto lastHangCheckTime = waitStartTime;
    NEO::HostClock::TimestampNs currentTime = 0;
    int64_t elapsedTimeSinceWaitStartUs = 0;
    uint64_t elapsedTimeSinceWaitStartNs = 0;
    auto updateElapsedTime = [&]() {
        currentTime = NEO::HostClock::getCurrentTimeInNs();
        elapsedTimeSinceWaitStartUs = NEO::HostClock::getElapsedTimeInUs(waitStartTime, currentTime);
        elapsedTimeSinceWaitStartNs = static_cast<uint64_t>(NEO::HostClock::getElapsedTimeInNs(waitStartTime, currentTime));
    };

    const bool fenceWait = isKmdWaitModeEnabled() && isCounterBased() && !this->cbEventWithProfiling && csrs[0]->waitUserFenceSupported(inOrderExecHelper.getInterruptFence());
    EventHostSynchronize::WaitController waitController(*csrs[0]);
    std::unique_ptr<NEO::KmdWaiter> kmdWaiter;

    auto *assertHndlr = neoDevice->getRootDeviceEnvironment().assertHandler.get();
    auto printAssertAndReturn = [assertHndlr](ze_result_t result) {
        if (assertHndlr) {
            assertHndlr->printAssertAndAbort();
        }
        return result;
    };

    ze_result_t ret = ZE_RESULT_NOT_READY;

    do {
        if (this->cbEventWithProfiling && !isAlreadyCompleted()) {
            ret = queryCounterBasedEventWithProfilingStatus(elapsedTimeSinceWaitStartUs, timeout != 0);
        } else if (fenceWait) {
            ret = waitForUserFence(timeout, elapsedTimeSinceWaitStartUs);
        } else {
            ret = queryStatus(elapsedTimeSinceWaitStartUs, timeout != 0);
        }

        if ((ret == ZE_RESULT_SUCCESS) && cacheFlushRequiredForHostSync && !taskCountWaitedForCacheFlush &&
            (secondaryContextsSupported || !isUsableTaskCountForHostSync(taskCountToWaitForCacheFlush))) {
            taskCountToWaitForCacheFlush = flushTagUpdateForHostSync(*csrForCacheFlush);
        }
        if ((ret == ZE_RESULT_SUCCESS) && this->cacheFlushDeferredToHostSync && (timeout != infiniteTimeout) &&
            isUsableTaskCountForHostSync(taskCountToWaitForCacheFlush) && !csrForCacheFlush->testTaskCountReady(csrForCacheFlush->getTagAddress(), taskCountToWaitForCacheFlush)) {
            ret = ZE_RESULT_NOT_READY;
        }
        if (ret == ZE_RESULT_SUCCESS) {
            if (auto printfMutex = this->getKernelWithPrintfDeviceMutex()) {
                std::lock_guard<std::mutex> lock(*printfMutex);
                if (auto kernelWithPrintf = this->getKernelForPrintf().lock()) {
                    kernelWithPrintf->printPrintfOutput(true);
                }
                this->resetKernelForPrintf();
                this->resetKernelWithPrintfDeviceMutex();
            }
            if (assertHndlr) {
                assertHndlr->printAssertAndAbort();
            }
            if ((NEO::debugManager.flags.ForceGpuStatusCheckOnSuccessfulEventHostSynchronize.get() == 1) && this->isGpuHangDetectedOnSignalingContexts(*csrForCacheFlush)) {
                return ZE_RESULT_ERROR_DEVICE_LOST;
            }
            if (isUsableTaskCountForHostSync(taskCountToWaitForCacheFlush)) {
                const auto cacheFlushWaitStatus = csrForCacheFlush->waitForTaskCount(taskCountToWaitForCacheFlush);
                if (cacheFlushWaitStatus == NEO::WaitStatus::gpuHang) {
                    return ZE_RESULT_ERROR_DEVICE_LOST;
                }
                if (cacheFlushWaitStatus == NEO::WaitStatus::ready) {
                    csrForCacheFlush->updateHostObservedCompletedTaskCount(taskCountToWaitForCacheFlush);
                }
            }
            return ret;
        }

        updateElapsedTime();

        if (csrForCacheFlush->isGpuHangCheckPeriodElapsed(NEO::HostClock::getElapsedTimeInUs(lastHangCheckTime, currentTime))) {
            lastHangCheckTime = currentTime;
            if (this->isGpuHangDetectedOnSignalingContexts(*csrForCacheFlush)) {
                return printAssertAndReturn(ZE_RESULT_ERROR_DEVICE_LOST);
            }
        }

        const bool kmdWaitInitialPollElapsed = (elapsedTimeSinceWaitStartUs >= kmdWaitInitialPollUs);

        if (waitForTaskCountUsingKmd && kmdWaitInitialPollElapsed) {
            const auto kmdWaitTimeoutNanoseconds = EventHostSynchronize::getKmdWaitTimeout(timeout, elapsedTimeSinceWaitStartNs);
            const auto waitStatus = kmdWaitTimeoutNanoseconds == 0
                                        ? NEO::WaitStatus::notReady
                                        : tryKmdWaitForHostSynchronize(*csrForCacheFlush,
                                                                       cacheFlushRequiredForHostSync,
                                                                       taskCountToWaitForCacheFlush,
                                                                       taskCountWaitedForCacheFlush,
                                                                       kmdWaitTimeoutNanoseconds);
            if (waitStatus == NEO::WaitStatus::gpuHang) {
                return printAssertAndReturn(ZE_RESULT_ERROR_DEVICE_LOST);
            }
            if (waitStatus == NEO::WaitStatus::ready) {
                continue;
            }
        }

        if (fenceWait) {
            continue;
        }

        if (waitForUserFenceUsingKmd && kmdWaitInitialPollElapsed && (tryUserFenceWaitForHostSynchronize(elapsedTimeSinceWaitStartUs) == NEO::WaitStatus::ready)) {
            continue;
        }

        if (waitForMonitoredFenceUsingKmd && kmdWaitInitialPollElapsed) {
            const auto kmdWaitTimeoutNs = std::min(EventHostSynchronize::getKmdWaitTimeout(timeout, elapsedTimeSinceWaitStartNs), monitoredFenceKmdWaitTimeoutNs);
            if (kmdWaitTimeoutNs > 0) {
                if (!kmdWaiter) {
                    kmdWaiter = csrs[0]->createKmdWaiter(signalFlushStamp, this->cleanupTaskCount);
                    waitForMonitoredFenceUsingKmd = (kmdWaiter != nullptr);
                }
                if (kmdWaiter) {
                    const auto waitStatus = kmdWaiter->wait(kmdWaitTimeoutNs);
                    if (waitStatus == NEO::WaitStatus::gpuHang) {
                        return printAssertAndReturn(ZE_RESULT_ERROR_DEVICE_LOST);
                    }
                    waitForMonitoredFenceUsingKmd = (waitStatus == NEO::WaitStatus::notReady);
                    continue;
                }
            }
        }

        if (const auto waitAction = waitController.getAction(elapsedTimeSinceWaitStartUs, timeout, elapsedTimeSinceWaitStartNs); waitAction.sleepUs > 0) {
            NEO::sleepUs(waitAction.sleepUs);
            updateElapsedTime();
        }
    } while (elapsedTimeSinceWaitStartNs < timeout);

    return printAssertAndReturn(ret);
}

template <typename TagSizeT>
ze_result_t EventImp<TagSizeT>::reset() {
    if (this->counterBasedMode == CounterBasedMode::explicitlyEnabled) {
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }

    if (const auto flag = NEO::debugManager.flags.SynchronizeEventBeforeReset.get(); flag != -1) {
        PRINT_STRING((flag == 2 && queryStatus(0) != ZE_RESULT_SUCCESS), stdout,
                     "\nzeEventHostReset: Event %p not ready. Calling zeEventHostSynchronize.", this);

        hostSynchronize(std::numeric_limits<uint64_t>::max());
    }

    unsetInOrderExecInfo();
    unsetCmdQueue();
    this->cbEventWithProfiling = false;
    if (this->counterBasedMode != CounterBasedMode::implicitlyDisabled) {
        this->counterBasedMode = CounterBasedMode::initiallyDisabled;
        this->counterBasedFlags = 0;
    }
    this->clearCleanupTaskCounts();
    this->resetCompletionStatus();
    this->resetDeviceCompletionData(false);
    this->resetAdditionalTimestampNode(nullptr, 0, true);
    return ZE_RESULT_SUCCESS;
}

template <typename TagSizeT>
void EventImp<TagSizeT>::resetDeviceCompletionData(bool resetAllPackets) {

    if (resetAllPackets) {
        this->kernelEventCompletionData.setPacketsUsed(NEO::TimestampPacketConstants::preferredPacketCount);
    }

    this->hostEventSetValue(Event::STATE_INITIAL);
    this->resetPackets(resetAllPackets);
}

template <typename TagSizeT>
void EventImp<TagSizeT>::refreshTimestampCompletionData() {
    if (this->tbxMode) {
        this->downloadTbxAllocationsForQuery();
    }
    this->assignKernelEventCompletionData(this->getHostAddress());
    this->calculateProfilingData();

    this->statusQueryAssignedCompletionData = true;
}

template <typename TagSizeT>
void EventImp<TagSizeT>::synchronizeTimestampCompletionWithTimeout() {
    const auto startTime = NEO::HostClock::getCurrentTimeInNs();
    uint64_t timeDiffMs = 0;

    do {
        this->refreshTimestampCompletionData();

        timeDiffMs = NEO::HostClock::getElapsedTimeInMs(startTime, NEO::HostClock::getCurrentTimeInNs());
    } while (!isTimestampPopulated() && (timeDiffMs < getCompletionTimeout()));
    DEBUG_BREAK_IF(!isTimestampPopulated());
}

template <typename TagSizeT>
ze_result_t EventImp<TagSizeT>::queryKernelTimestamp(ze_kernel_timestamp_result_t *dstptr) {
    ze_kernel_timestamp_result_t &result = *dstptr;

    this->statusQueryAssignedCompletionData = false;
    const bool completionCheckedByQueryStatus = !this->isCounterBased() || !this->inOrderExecHelper.hasTimestampNodes();
    if (completionCheckedByQueryStatus) {
        if (queryStatus(0) != ZE_RESULT_SUCCESS) {
            return ZE_RESULT_NOT_READY;
        }
    }

    if (!this->statusQueryAssignedCompletionData) {
        assignKernelEventCompletionData(getHostAddress());
    }
    calculateProfilingData();

    if (!isTimestampPopulated()) {
        const bool completionConfirmed = completionCheckedByQueryStatus || this->inOrderExecHelper.isCounterAlreadyDone(this->getInOrderExecBaseSignalValue(), this->getInOrderAllocationOffset());
        if (completionConfirmed) {
            this->synchronizeTimestampCompletionWithTimeout();
        } else {
            this->refreshTimestampCompletionData();
        }
        if (inOrderExecHelper.hasTimestampNodes() && !isTimestampPopulated()) {
            return ZE_RESULT_NOT_READY;
        }
    }

    const bool useOnlyGlobalTimestamps = this->device->getGfxCoreHelper().useOnlyGlobalTimestamps();
    result.global.kernelStart = globalStartTS;
    result.global.kernelEnd = globalEndTS;
    result.context.kernelStart = useOnlyGlobalTimestamps ? globalStartTS : contextStartTS;
    result.context.kernelEnd = useOnlyGlobalTimestamps ? globalEndTS : contextEndTS;
    PRINT_STRING(NEO::debugManager.flags.PrintCalculatedTimestamps.get(), stdout, "globalStartTS: %llu, globalEndTS: %llu, contextStartTS: %llu, contextEndTS: %llu\n",
                 result.global.kernelStart, result.global.kernelEnd, result.context.kernelStart, result.context.kernelEnd);

    return ZE_RESULT_SUCCESS;
}

template <typename TagSizeT>
ze_result_t EventImp<TagSizeT>::queryTimestampsExp(Device *device, uint32_t *count, ze_kernel_timestamp_result_t *timestamps) {
    if (NEO::debugManager.flags.EnableStaticPartitioning.get() == 0) {
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }

    const uint32_t numPacketsUsed = isAggregatedEvent(this) ? 1u : this->getPacketsInUse();
    if ((*count == 0) || (*count > numPacketsUsed)) {
        *count = numPacketsUsed;
        return ZE_RESULT_SUCCESS;
    }

    assignKernelEventCompletionData(getHostAddress());

    for (uint32_t packetId = 0u; packetId < *count; packetId++) {
        auto &result = timestamps[packetId];
        result.global.kernelStart = kernelEventCompletionData.getGlobalStartValue(packetId);
        result.context.kernelStart = kernelEventCompletionData.getContextStartValue(packetId);
        result.context.kernelEnd = kernelEventCompletionData.getContextEndValue(packetId);
        result.global.kernelEnd = kernelEventCompletionData.getGlobalEndValue(packetId);
    }

    return ZE_RESULT_SUCCESS;
}

template <typename TagSizeT>
void EventImp<TagSizeT>::getSynchronizedKernelTimestamps(ze_synchronized_timestamp_result_ext_t *pSynchronizedTimestampsBuffer,
                                                         const uint32_t count, const ze_kernel_timestamp_result_t *pKernelTimestampsBuffer) {

    auto &hwInfo = device->getNEODevice()->getHardwareInfo();
    const auto resolution = device->getNEODevice()->getDeviceInfo().profilingTimerResolution;
    const auto maxKernelTsValue = maxNBitValue(hwInfo.capabilityTable.kernelTimestampValidBits);

    const auto numBitsForResolution = Math::log2(static_cast<uint64_t>(resolution)) + 1u;
    UNRECOVERABLE_IF(numBitsForResolution > 64U);
    const auto clampedBitsCount = std::min(hwInfo.capabilityTable.kernelTimestampValidBits, 64u - numBitsForResolution);
    const auto maxClampedTsValue = maxNBitValue(clampedBitsCount);

    auto convertDeviceTsToNanoseconds = [&resolution, &maxClampedTsValue](uint64_t deviceTs) {
        // Use clamped maximum to avoid overflows
        return static_cast<uint64_t>((deviceTs & maxClampedTsValue) * resolution);
    };

    auto referenceTs = peekReferenceTs();
    auto deviceTsInNs = convertDeviceTsToNanoseconds(referenceTs->gpuTimeStamp);

    auto getDuration = [&](uint64_t startTs, uint64_t endTs) {
        const uint64_t maxValue = maxKernelTsValue;
        startTs &= maxValue;
        endTs &= maxValue;

        if (startTs > endTs) {
            // Resolve overflows
            return endTs + (maxValue - startTs);
        } else {
            return endTs - startTs;
        }
    };

    const auto &referenceHostTsInNs = referenceTs->cpuTimeinNS;

    // High Level Approach:
    // startTimeStamp = (referenceHostTsInNs - submitDeviceTs) + kernelDeviceTsStart
    // deviceDuration = kernelDeviceTsEnd - kernelDeviceTsStart
    // endTimeStamp = startTimeStamp + deviceDuration

    // Get offset between Device and Host timestamps
    const int64_t tsOffsetInNs = referenceHostTsInNs - deviceTsInNs;

    auto calculateSynchronizedTs = [&](ze_synchronized_timestamp_data_ext_t *synchronizedTs, const ze_kernel_timestamp_data_t *deviceTs) {
        // Add the offset to the kernel timestamp to find the start timestamp on the CPU timescale
        int64_t offset = tsOffsetInNs;
        uint64_t startTimeStampInNs = static_cast<uint64_t>(deviceTs->kernelStart * resolution) + offset;
        if (startTimeStampInNs < referenceHostTsInNs) {
            offset += static_cast<uint64_t>(convertDeviceTsToNanoseconds(maxKernelTsValue));
            startTimeStampInNs = static_cast<uint64_t>(convertDeviceTsToNanoseconds(deviceTs->kernelStart) + offset);
        }

        // Get the kernel timestamp duration
        uint64_t deviceDuration = getDuration(deviceTs->kernelStart, deviceTs->kernelEnd);
        uint64_t deviceDurationNs = static_cast<uint64_t>(deviceDuration * resolution);
        // Add the duration to the startTimeStamp to get the endTimeStamp
        uint64_t endTimeStampInNs = startTimeStampInNs + deviceDurationNs;

        synchronizedTs->kernelStart = startTimeStampInNs;
        synchronizedTs->kernelEnd = endTimeStampInNs;
    };

    for (uint32_t index = 0; index < count; index++) {
        calculateSynchronizedTs(&pSynchronizedTimestampsBuffer[index].global, &pKernelTimestampsBuffer[index].global);

        pSynchronizedTimestampsBuffer[index].context.kernelStart = pSynchronizedTimestampsBuffer[index].global.kernelStart;
        uint64_t deviceDuration = getDuration(pKernelTimestampsBuffer[index].context.kernelStart,
                                              pKernelTimestampsBuffer[index].context.kernelEnd);
        uint64_t deviceDurationNs = static_cast<uint64_t>(deviceDuration * resolution);
        pSynchronizedTimestampsBuffer[index].context.kernelEnd = pSynchronizedTimestampsBuffer[index].context.kernelStart +
                                                                 deviceDurationNs;
    }
}

template <typename TagSizeT>
ze_result_t EventImp<TagSizeT>::queryKernelTimestampsExt(Device *device, uint32_t *pCount, ze_event_query_kernel_timestamps_results_ext_properties_t *pResults) {

    if (*pCount == 0) {
        return queryTimestampsExp(device, pCount, nullptr);
    }

    if (queryStatus(0) != ZE_RESULT_SUCCESS) {
        return ZE_RESULT_NOT_READY;
    }

    ze_result_t status = queryTimestampsExp(device, pCount, pResults->pKernelTimestampsBuffer);

    if (status == ZE_RESULT_SUCCESS && hasKernelMappedTsCapability) {
        getSynchronizedKernelTimestamps(pResults->pSynchronizedTimestampsBuffer, *pCount, pResults->pKernelTimestampsBuffer);
    }
    return status;
}

template <typename TagSizeT>
ze_result_t EventImp<TagSizeT>::getEventPool(ze_event_pool_handle_t *phEventPool) {
    *phEventPool = eventPool;
    return ZE_RESULT_SUCCESS;
}

template <typename TagSizeT>
ze_result_t EventImp<TagSizeT>::getSignalScope(ze_event_scope_flags_t *pSignalScope) {
    *pSignalScope = signalScope;
    return ZE_RESULT_SUCCESS;
}

template <typename TagSizeT>
ze_result_t EventImp<TagSizeT>::getWaitScope(ze_event_scope_flags_t *pWaitScope) {
    *pWaitScope = waitScope;
    return ZE_RESULT_SUCCESS;
}

template <typename TagSizeT>
uint32_t EventImp<TagSizeT>::getPacketsInUse() const {
    return kernelEventCompletionData.getPacketsUsed();
}

template <typename TagSizeT>
void EventImp<TagSizeT>::setPacketsInUse(uint32_t value) {
    kernelEventCompletionData.setPacketsUsed(value);
}

template <typename TagSizeT>
void EventImp<TagSizeT>::resetPacketsUsedCount() {
    this->kernelEventCompletionData.setPacketsUsed(1);
}

template <typename TagSizeT>
uint64_t EventImp<TagSizeT>::getPacketAddress(Device *device) {
    return getGpuAddress(device);
}

template <typename TagSizeT>
void EventImp<TagSizeT>::setRemainingPackets(TagSizeT eventVal, uint64_t nextPacketGpuVa, void *nextPacketAddress, uint32_t packetsAlreadySet) {
    const uint64_t copyData = eventVal;

    for (uint32_t packetId = packetsAlreadySet; packetId < getMaxPacketsCount(); packetId++) {
        copyDataToEventAlloc(nextPacketAddress, nextPacketGpuVa, sizeof(TagSizeT), &copyData);
        nextPacketAddress = ptrOffset(nextPacketAddress, this->singlePacketSize);
        nextPacketGpuVa = ptrOffset(nextPacketGpuVa, this->singlePacketSize);
    }
}

template <typename TagSizeT>
TaskCountType EventImp<TagSizeT>::flushTagUpdateForHostSync(NEO::CommandStreamReceiver &csrForCacheFlush) const {
    TaskCountType signalTaskCount = 0;
    if (!this->getCleanupTaskCount(&csrForCacheFlush, signalTaskCount)) {
        if (this->cacheFlushDeferredToHostSync && (this->cleanupCsr == nullptr)) {
            return 0;
        }
        return csrForCacheFlush.flushTagUpdateIfRequired();
    }

    // Tag is written only by submissions with a cache flushing tag update, so once it reaches
    // the signal task count the signal submission is flushed, without waiting for later work.
    csrForCacheFlush.flushTagUpdateIfRequired(signalTaskCount);
    return signalTaskCount;
}

template <typename TagSizeT>
bool EventImp<TagSizeT>::isGpuHangDetectedOnSignalingContexts(const NEO::CommandStreamReceiver &csrForCacheFlush) const {
    if (csrForCacheFlush.isGpuHangDetected()) {
        return true;
    }
    return std::any_of(this->signalerPreviousContexts.begin(), this->signalerPreviousContexts.end(),
                       [](const auto &previousContext) { return previousContext.first->isGpuHangDetected(); });
}

template <typename TagSizeT>
bool EventImp<TagSizeT>::isCacheFlushRequiredForHostSync() const {
    if (!isDcFlushAllowed) {
        return false;
    }
    if (isDualCopyOffloadEvent || cacheFlushDeferredToHostSync) {
        return true;
    }

    return !isHeaplessModeEnabled && (isCounterBased() || (inOrderExecHelper.isDataAssigned() && isNonCoherentTimestampsModeEnabled));
}

template <typename TagSizeT>
bool EventImp<TagSizeT>::isPatchPreambleCounterCompleted(int64_t timeSinceWait, bool blockOnMiss) {
    return pollHostPartitionCounters(inOrderExecHelper.getPatchPreambleHostAddress(), inOrderExecHelper.getPatchPreambleCounter(), timeSinceWait, blockOnMiss);
}
} // namespace L0
