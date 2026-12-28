/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/core/source/event/event.h"

#include "shared/source/assert_handler/assert_handler.h"
#include "shared/source/command_container/implicit_scaling.h"
#include "shared/source/command_stream/command_stream_receiver.h"
#include "shared/source/command_stream/command_stream_receiver_hw.h"
#include "shared/source/command_stream/csr_definitions.h"
#include "shared/source/command_stream/queue_throttle.h"
#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/device/device.h"
#include "shared/source/device/sub_device.h"
#include "shared/source/execution_environment/execution_environment.h"
#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/source/helpers/aligned_memory.h"
#include "shared/source/helpers/basic_math.h"
#include "shared/source/helpers/compiler_product_helper.h"
#include "shared/source/helpers/constants.h"
#include "shared/source/helpers/device_bitfield.h"
#include "shared/source/helpers/gfx_core_helper.h"
#include "shared/source/helpers/hw_info.h"
#include "shared/source/helpers/in_order_cmd_helpers.h"
#include "shared/source/helpers/sleep.h"
#include "shared/source/helpers/string.h"
#include "shared/source/helpers/timestamp_packet.h"
#include "shared/source/memory_manager/allocation_properties.h"
#include "shared/source/memory_manager/internal_allocation_storage.h"
#include "shared/source/memory_manager/memory_manager.h"
#include "shared/source/memory_manager/memory_operations_handler.h"
#include "shared/source/os_interface/os_context.h"
#include "shared/source/os_interface/os_time.h"
#include "shared/source/os_interface/product_helper.h"
#include "shared/source/os_interface/user_fence.h"
#include "shared/source/utilities/host_clock.h"
#include "shared/source/utilities/pool_allocators.h"
#include "shared/source/utilities/shared_pool_allocation.h"
#include "shared/source/utilities/staging_buffer_manager.h"
#include "shared/source/utilities/wait_util.h"

#include "level_zero/core/source/cmdlist/cmdlist.h"
#include "level_zero/core/source/cmdqueue/cmdqueue.h"
#include "level_zero/core/source/context/context.h"
#include "level_zero/core/source/device/device.h"
#include "level_zero/core/source/driver/driver_handle.h"
#include "level_zero/core/source/event/event_host_synchronize_wait.h"
#include "level_zero/core/source/gfx_core_helpers/l0_gfx_core_helper.h"
#include "level_zero/core/source/helpers/error_code_helper_l0.h"
#include "level_zero/core/source/kernel/kernel.h"
#include "level_zero/driver_experimental/zex_common.h"
#include "level_zero/experimental/source/graph/graph_captured_apis.h"
#include "level_zero/tools/source/metrics/metric.h"

#include <algorithm>

static_assert(sizeof(NEO::InOrderExecEventData) <= ZE_MAX_IPC_HANDLE_SIZE, "InOrderExecEventData is bigger than ZE_MAX_IPC_HANDLE_SIZE");
static_assert(sizeof(L0::Event) <= MemoryConstants::kiloByte, "Event is bigger than 1 KB");

namespace L0 {
namespace {
NEO::GraphicsAllocation *importCbAllocationForIpc(Context &context, Device &device, uint64_t handle, NEO::AllocationType allocationType, bool isHostIpcAllocation,
                                                  unsigned int processId, void *reservedHandleData, bool isOpaqueHandle) {
    NEO::SvmAllocationData importedAllocData(device.getRootDeviceIndex());
    return context.importMemHandle(device.toHandle(), handle, allocationType, isHostIpcAllocation, processId, 0, reservedHandleData, false, isOpaqueHandle, 0u, importedAllocData).first;
}

template <size_t size>
void *getReservedHandleDataIfSet(const uint8_t (&reservedHandleData)[size]) {
    const bool isSet = std::any_of(std::begin(reservedHandleData), std::end(reservedHandleData), [](uint8_t byte) { return byte != 0; });
    return isSet ? const_cast<uint8_t *>(reservedHandleData) : nullptr;
}

void setWriteMemoryOnlyIfTbxMode(NEO::Device &neoDevice, NEO::GraphicsAllocation &allocation) {
    if (neoDevice.getDefaultEngine().commandStreamReceiver->isTbxMode()) {
        allocation.setWriteMemoryOnly(true);
    }
}

template <typename TagSizeT>
using TimestampPacketsForTag = NEO::TimestampPackets<TagSizeT, NEO::TimestampPacketConstants::preferredPacketCount>;

template <typename FunctionT>
decltype(auto) withTimestampTagType(size_t timestampTagSize, FunctionT &&function) {
    if (timestampTagSize == sizeof(uint64_t)) {
        return function(uint64_t{});
    }
    return function(uint32_t{});
}
} // namespace

KernelEventCompletionData::KernelEventCompletionData() = default;
KernelEventCompletionData::~KernelEventCompletionData() = default;

KernelEventCompletionData::TimestampPacketsT &KernelEventCompletionData::getTimestampPackets() {
    if (!areTimestampPacketsAllocated()) {
        std::call_once(timestampPacketsAllocation, [this] {
            timestampPackets = std::make_unique<TimestampPacketsT>();
            timestampPacketsAllocated.store(true, std::memory_order_release);
        });
    }
    return *timestampPackets;
}

void KernelEventCompletionData::assignDataToAllTimestamps(uint32_t packetIndex, const void *source, size_t timestampTagSize) {
    withTimestampTagType(timestampTagSize, [&](auto tag) {
        using SourceTimestampPacketsT = TimestampPacketsForTag<decltype(tag)>;
        auto readTag = [source](size_t offset) -> uint64_t { return *static_cast<const decltype(tag) *>(ptrOffset(source, offset)); };

        std::array<uint64_t, TimestampPacketsT::getSinglePacketSize() / sizeof(uint64_t)> packet{};
        packet[TimestampPacketsT::getContextStartOffset() / sizeof(uint64_t)] = readTag(SourceTimestampPacketsT::getContextStartOffset());
        packet[TimestampPacketsT::getGlobalStartOffset() / sizeof(uint64_t)] = readTag(SourceTimestampPacketsT::getGlobalStartOffset());
        packet[TimestampPacketsT::getContextEndOffset() / sizeof(uint64_t)] = readTag(SourceTimestampPacketsT::getContextEndOffset());
        packet[TimestampPacketsT::getGlobalEndOffset() / sizeof(uint64_t)] = readTag(SourceTimestampPacketsT::getGlobalEndOffset());
        getTimestampPackets().assignDataToAllTimestamps(packetIndex, packet.data());
    });
}

uint64_t KernelEventCompletionData::getContextStartValue(uint32_t packetIndex) { return getTimestampPackets().getContextStartValue(packetIndex); }
uint64_t KernelEventCompletionData::getGlobalStartValue(uint32_t packetIndex) { return getTimestampPackets().getGlobalStartValue(packetIndex); }
uint64_t KernelEventCompletionData::getContextEndValue(uint32_t packetIndex) { return getTimestampPackets().getContextEndValue(packetIndex); }
uint64_t KernelEventCompletionData::getGlobalEndValue(uint32_t packetIndex) { return getTimestampPackets().getGlobalEndValue(packetIndex); }

const uint64_t *KernelEventCompletionData::getContextStartAddress(uint32_t packetIndex) {
    return static_cast<const uint64_t *>(getTimestampPackets().getContextStartAddress(packetIndex));
}

const uint64_t *KernelEventCompletionData::getContextEndAddress(uint32_t packetIndex) {
    return static_cast<const uint64_t *>(getTimestampPackets().getContextEndAddress(packetIndex));
}

Event *Event::create(const EventDescriptor &eventDescriptor, Device *device, size_t timestampTagSize, ze_result_t &result) {
    auto neoDevice = device->getNEODevice();
    auto csr = neoDevice->getDefaultEngine().commandStreamReceiver;
    auto &hwInfo = neoDevice->getHardwareInfo();

    auto event = std::make_unique<Event>(eventDescriptor.index, device, csr->isTbxMode(), timestampTagSize);

    event->eventPoolAllocation = eventDescriptor.eventPoolAllocation;

    if (eventDescriptor.timestampPool) {
        event->setEventTimestampFlag(true);
        event->setSinglePacketSize(withTimestampTagType(timestampTagSize, [](auto tag) { return TimestampPacketsForTag<decltype(tag)>::getSinglePacketSize(); }));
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

Event *Event::create(EventPool *eventPool, const ze_event_desc_t *desc, Device *device, size_t timestampTagSize, ze_result_t &result) {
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

    Event *event = Event::create(eventDescriptor, device, timestampTagSize, result);

    if (event) {
        event->setEventPool(eventPool);
    }

    return event;
}

Event::Event(int index, Device *device, bool tbxMode, size_t timestampTagSize)
    : tbxMode(tbxMode),
      isHeaplessModeEnabled(device->getCompilerProductHelper().isHeaplessModeEnabled(device->getHwInfo())),
      isDcFlushAllowed(device->getProductHelper().isDcFlushAllowed()),
      isNonCoherentTimestampsModeEnabled(device->getProductHelper().isNonCoherentTimestampsModeEnabled()),
      device(device), index(index) {
    withTimestampTagType(timestampTagSize, [this](auto tag) {
        using TimestampPacketsT = TimestampPacketsForTag<decltype(tag)>;
        this->contextStartOffset = TimestampPacketsT::getContextStartOffset();
        this->contextEndOffset = TimestampPacketsT::getContextEndOffset();
        this->globalStartOffset = TimestampPacketsT::getGlobalStartOffset();
        this->globalEndOffset = TimestampPacketsT::getGlobalEndOffset();
        this->timestampSizeInDw = sizeof(tag) / sizeof(uint32_t);
    });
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

ze_result_t Event::calculateProfilingData() {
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

void Event::clearTimestampTagData(uint32_t partitionCount, NEO::TagNodeBase *newNode) {
    auto node = newNode;
    auto hostAddress = node->getCpuBase();

    const size_t copySize = withTimestampTagType(getTimestampTagSize(), [&](auto tag) {
        using TagSizeT = decltype(tag);
        const std::array<TagSizeT, 4> data = {Event::STATE_INITIAL, Event::STATE_INITIAL, Event::STATE_INITIAL, Event::STATE_INITIAL};
        constexpr size_t dataSize = data.size() * sizeof(TagSizeT);

        for (uint32_t i = 0; i < partitionCount; i++) {
            memcpy_s(hostAddress, dataSize, data.data(), dataSize);

            hostAddress = ptrOffset(hostAddress, singlePacketSize);
        }
        return dataSize;
    });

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

void Event::assignKernelEventCompletionData(void *address) {
    if (isAggregatedEvent(this)) {
        assignAggregatedEventCompletionData();
        return;
    }

    const uint32_t packetsUsed = kernelEventCompletionData.getPacketsUsed();

    uint32_t packetId = 0;
    auto assignNodePackets = [&](void *nodeAddress) {
        for (uint32_t nodePacketId = 0; nodePacketId < packetsUsed; nodePacketId++, packetId++) {
            kernelEventCompletionData.assignDataToAllTimestamps(packetId, ptrOffset(nodeAddress, nodePacketId * singlePacketSize), getTimestampTagSize());
        }
    };

    assignNodePackets(address);

    // Account for additional timestamp nodes
    for (size_t nodeId = 0; nodeId < inOrderExecHelper.getAdditionalTimestampNodesCount(); nodeId++) {
        assignNodePackets(inOrderExecHelper.getAdditionalTimestampNode(nodeId)->getCpuBase());
    }
}

template <typename PredicateT>
bool Event::allTimestampNodes(PredicateT &&predicate) const {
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

void Event::assignAggregatedEventCompletionData() {
    const uint32_t packetsPerNode = kernelEventCompletionData.getPacketsUsed();
    std::optional<EventTimestampRange> global;
    std::optional<EventTimestampRange> context;

    auto foldPacket = [](std::optional<EventTimestampRange> &range, uint64_t currentStart, uint64_t currentEnd) {
        if (!range) {
            range = EventTimestampRange{currentStart, currentEnd};
        }
        range->fold(currentStart, currentEnd);
    };

    withTimestampTagType(getTimestampTagSize(), [&](auto tag) {
        using TagSizeT = decltype(tag);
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
        kernelEventCompletionData.assignDataToAllTimestamps(0, folded.data(), sizeof(TagSizeT));
    });
}

bool Event::pollHostPartitionCounters(const uint64_t *hostAddress, uint64_t waitValue, int64_t timeSinceWait, bool blockOnMiss) const {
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

ze_result_t Event::queryCounterBasedEventStatus(int64_t timeSinceWait, bool blockOnMiss) {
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

ze_result_t Event::queryCounterBasedEventWithProfilingStatus(int64_t timeSinceWait, bool blockOnMiss) {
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

TaskCountType Event::getTaskCount(const NEO::CommandStreamReceiver &csr) const {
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

NEO::WaitStatus Event::tryKmdWaitForHostSynchronize(NEO::CommandStreamReceiver &csrForCacheFlush,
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

NEO::WaitStatus Event::tryUserFenceWaitForHostSynchronize(int64_t timeSinceWait) {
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

    const bool packetUserFenceWaitSupported = (csr->getActivePartitions() == 1u);

    const int64_t packetWaitTimeout = NEO::debugManager.flags.EventHostSynchronizeLinuxUserFenceKmdWaitTimeoutNanoseconds.get();

    auto waitForPacket = [&](const void *queryAddress) -> bool {
        return withTimestampTagType(getTimestampTagSize(), [&](auto tag) {
            using TagSizeT = decltype(tag);
            constexpr auto eventPacketWidth = sizeof(TagSizeT) == sizeof(uint64_t) ? NEO::UserFenceValueWidth::u64 : NEO::UserFenceValueWidth::u32;
            auto typedAddress = static_cast<const TagSizeT *>(queryAddress);
            const auto clearedValue = static_cast<TagSizeT>(Event::STATE_CLEARED);
            if (*typedAddress != clearedValue) {
                return true;
            }

            return csr->waitUserFence(NEO::UserFenceWaitOperation::notEqual, static_cast<uint64_t>(clearedValue), castToUint64(typedAddress), eventPacketWidth,
                                      packetWaitTimeout, false, this->externalInterruptId, getAllocation(this->device), nullptr);
        });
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

void Event::downloadAllTbxAllocations() {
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

void Event::handleSuccessfulHostSynchronization() {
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

ze_result_t Event::queryStatusEventPackets(int64_t timeSinceWait, bool blockOnMiss) {
    assignKernelEventCompletionData(getHostAddress());
    const uint32_t packets = kernelEventCompletionData.getPacketsUsed();

    auto isPacketSignaled = [&]<typename TagSizeT>(const TagSizeT *queryAddress) {
        return NEO::WaitUtils::pollFunctionWithPredicate<const TagSizeT>(queryAddress, static_cast<TagSizeT>(Event::STATE_CLEARED),
                                                                         std::not_equal_to<TagSizeT>(), timeSinceWait, NEO::WaitUtils::counterValueForHostSync,
                                                                         NEO::WaitUtils::waitPkgThresholdForHostSyncInMicroSeconds, blockOnMiss);
    };

    for (uint32_t packetId = 0; packetId < packets; packetId++) {
        const uint64_t *queryAddress = isEventTimestampFlagSet()
                                           ? kernelEventCompletionData.getContextEndAddress(packetId)
                                           : kernelEventCompletionData.getContextStartAddress(packetId);
        if (!isPacketSignaled(queryAddress)) {
            return ZE_RESULT_NOT_READY;
        }
    }

    const bool remainingPacketsSignaled = withTimestampTagType(getTimestampTagSize(), [&](auto tag) {
        const auto completionFieldHostAddress = static_cast<const decltype(tag) *>(getCompletionFieldHostAddress());
        for (uint32_t packetId = packets; packetId < getMaxPacketsCount(); packetId++) {
            if (!isPacketSignaled(ptrOffset(completionFieldHostAddress, packetId * this->singlePacketSize))) {
                return false;
            }
        }
        return true;
    });
    if (!remainingPacketsSignaled) {
        return ZE_RESULT_NOT_READY;
    }

    handleSuccessfulHostSynchronization();
    this->statusQueryAssignedCompletionData = true;

    return ZE_RESULT_SUCCESS;
}

bool Event::tbxDownload(NEO::CommandStreamReceiver &csr, TbxDownloadState &state) {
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

void Event::tbxDownload(NEO::Device &device, TbxDownloadState &state) {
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

void Event::downloadTbxAllocationsForQuery() {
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

bool Event::handlePreQueryStatusOperationsAndCheckCompletion() {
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

ze_result_t Event::queryStatus(int64_t timeSinceWait, bool blockOnMiss) {
    if (handlePreQueryStatusOperationsAndCheckCompletion()) {
        return ZE_RESULT_SUCCESS;
    }

    if (!isPatchPreambleReady(timeSinceWait, blockOnMiss)) {
        return ZE_RESULT_NOT_READY;
    }

    return (isCounterBased() || this->inOrderExecHelper.isDataAssigned()) ? queryCounterBasedEventStatus(timeSinceWait, blockOnMiss)
                                                                          : queryStatusEventPackets(timeSinceWait, blockOnMiss);
}

ze_result_t Event::hostEventSetValueTimestamps(Event::State eventState) {
    if (isCounterBased() && !inOrderExecHelper.hasTimestampNodes() && !getAllocation(this->device)) {
        return ZE_RESULT_SUCCESS;
    }

    if (isAggregatedEvent(this)) {
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }

    auto baseHostAddr = getHostAddress();
    auto baseGpuAddr = getGpuAddress(device);

    withTimestampTagType(getTimestampTagSize(), [&](auto tag) {
        using TagSizeT = decltype(tag);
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
            return;
        }

        std::array<TagSizeT, timestampsPerPacket * NEO::TimestampPacketConstants::preferredPacketCount> tagValues;
        tagValues.fill(eventVal);
        assignKernelEventCompletionData(tagValues.data());
    });

    return ZE_RESULT_SUCCESS;
}

void Event::copyTbxData(uint64_t dstGpuVa, size_t copySize) {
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

void Event::copyDataToEventAlloc(void *dstHostAddr, uint64_t dstGpuVa, size_t copySize, const void *copyData) {
    memcpy_s(dstHostAddr, copySize, copyData, copySize);

    if (this->tbxMode) {
        copyTbxData(dstGpuVa, copySize);
    }
}

ze_result_t Event::hostEventSetValue(Event::State eventState) {
    if (!hostAddressFromPool && !inOrderExecHelper.hasTimestampNodes()) {
        return ZE_RESULT_ERROR_INVALID_NULL_POINTER;
    }

    if (isEventTimestampFlagSet()) {
        return hostEventSetValueTimestamps(eventState);
    }

    if (isCounterBased()) {
        return ZE_RESULT_SUCCESS;
    }

    const auto eventVal = static_cast<uint64_t>(eventState);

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
        tempCopyData.resize(numElements, eventVal);
        copyDataToEventAlloc(basePacketHostAddr, basePacketGpuAddr, totalSizeToCopy, tempCopyData.data());
    }
    setRemainingPackets(eventVal, packetGpuAddr, packetHostAddr, packets);

    return ZE_RESULT_SUCCESS;
}

ze_result_t Event::hostSignal(bool allowCounterBased) {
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

ze_result_t Event::waitForUserFence(uint64_t timeout, int64_t timeSinceWait) {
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

ze_result_t Event::hostSynchronize(uint64_t timeout) {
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

ze_result_t Event::reset() {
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

void Event::resetDeviceCompletionData(bool resetAllPackets) {

    if (resetAllPackets) {
        this->kernelEventCompletionData.setPacketsUsed(NEO::TimestampPacketConstants::preferredPacketCount);
    }

    this->hostEventSetValue(Event::STATE_INITIAL);
    this->resetPackets(resetAllPackets);
}

void Event::refreshTimestampCompletionData() {
    if (this->tbxMode) {
        this->downloadTbxAllocationsForQuery();
    }
    this->assignKernelEventCompletionData(this->getHostAddress());
    this->calculateProfilingData();

    this->statusQueryAssignedCompletionData = true;
}

void Event::synchronizeTimestampCompletionWithTimeout() {
    const auto startTime = NEO::HostClock::getCurrentTimeInNs();
    uint64_t timeDiffMs = 0;

    do {
        this->refreshTimestampCompletionData();

        timeDiffMs = NEO::HostClock::getElapsedTimeInMs(startTime, NEO::HostClock::getCurrentTimeInNs());
    } while (!isTimestampPopulated() && (timeDiffMs < getCompletionTimeout()));
    DEBUG_BREAK_IF(!isTimestampPopulated());
}

ze_result_t Event::queryKernelTimestamp(ze_kernel_timestamp_result_t *dstptr) {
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

ze_result_t Event::queryTimestampsExp(Device *device, uint32_t *count, ze_kernel_timestamp_result_t *timestamps) {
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

void Event::getSynchronizedKernelTimestamps(ze_synchronized_timestamp_result_ext_t *pSynchronizedTimestampsBuffer,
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

ze_result_t Event::queryKernelTimestampsExt(Device *device, uint32_t *pCount, ze_event_query_kernel_timestamps_results_ext_properties_t *pResults) {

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

ze_result_t Event::getEventPool(ze_event_pool_handle_t *phEventPool) {
    *phEventPool = eventPool;
    return ZE_RESULT_SUCCESS;
}

ze_result_t Event::getSignalScope(ze_event_scope_flags_t *pSignalScope) {
    *pSignalScope = signalScope;
    return ZE_RESULT_SUCCESS;
}

ze_result_t Event::getWaitScope(ze_event_scope_flags_t *pWaitScope) {
    *pWaitScope = waitScope;
    return ZE_RESULT_SUCCESS;
}

uint32_t Event::getPacketsInUse() const {
    return kernelEventCompletionData.getPacketsUsed();
}

void Event::setPacketsInUse(uint32_t value) {
    kernelEventCompletionData.setPacketsUsed(value);
}

void Event::resetPacketsUsedCount() {
    this->kernelEventCompletionData.setPacketsUsed(1);
}

uint64_t Event::getPacketAddress(Device *device) {
    return getGpuAddress(device);
}

void Event::setRemainingPackets(uint64_t eventVal, uint64_t nextPacketGpuVa, void *nextPacketAddress, uint32_t packetsAlreadySet) {
    for (uint32_t packetId = packetsAlreadySet; packetId < getMaxPacketsCount(); packetId++) {
        copyDataToEventAlloc(nextPacketAddress, nextPacketGpuVa, getTimestampTagSize(), &eventVal);
        nextPacketAddress = ptrOffset(nextPacketAddress, this->singlePacketSize);
        nextPacketGpuVa = ptrOffset(nextPacketGpuVa, this->singlePacketSize);
    }
}

TaskCountType Event::flushTagUpdateForHostSync(NEO::CommandStreamReceiver &csrForCacheFlush) const {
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

bool Event::isGpuHangDetectedOnSignalingContexts(const NEO::CommandStreamReceiver &csrForCacheFlush) const {
    if (csrForCacheFlush.isGpuHangDetected()) {
        return true;
    }
    return std::any_of(this->signalerPreviousContexts.begin(), this->signalerPreviousContexts.end(),
                       [](const auto &previousContext) { return previousContext.first->isGpuHangDetected(); });
}

bool Event::isCacheFlushRequiredForHostSync() const {
    if (!isDcFlushAllowed) {
        return false;
    }
    if (isDualCopyOffloadEvent || cacheFlushDeferredToHostSync) {
        return true;
    }

    return !isHeaplessModeEnabled && (isCounterBased() || (inOrderExecHelper.isDataAssigned() && isNonCoherentTimestampsModeEnabled));
}

bool Event::isPatchPreambleCounterCompleted(int64_t timeSinceWait, bool blockOnMiss) {
    return pollHostPartitionCounters(inOrderExecHelper.getPatchPreambleHostAddress(), inOrderExecHelper.getPatchPreambleCounter(), timeSinceWait, blockOnMiss);
}

ze_result_t EventPool::initialize(DriverHandle *driver, Context *context, uint32_t numDevices, ze_device_handle_t *deviceHandles) {
    if (this->numEvents == 0) {
        return ZE_RESULT_ERROR_INVALID_SIZE;
    }

    this->context = context;

    const bool counterBased = (counterBasedFlags != 0);

    if (isIpcPoolFlagSet() && counterBased) {
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }

    constexpr uint32_t supportedCounterBasedFlags = ZE_EVENT_POOL_COUNTER_BASED_EXP_FLAG_IMMEDIATE | ZE_EVENT_POOL_COUNTER_BASED_EXP_FLAG_NON_IMMEDIATE;
    if (counterBased && ((counterBasedFlags & supportedCounterBasedFlags) == 0)) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    RootDeviceIndicesContainer rootDeviceIndices;
    uint32_t maxRootDeviceIndex = 0u;

    const bool useDevicesFromApi = (numDevices != 0);
    const auto currentNumDevices = useDevicesFromApi ? numDevices : static_cast<uint32_t>(driver->devices.size());
    this->isDeviceEventPoolAllocation = isEventPoolDeviceAllocationFlagSet();

    for (uint32_t i = 0u; i < currentNumDevices; i++) {
        auto eventDevice = useDevicesFromApi ? Device::fromHandle(deviceHandles[i]) : driver->devices[i];
        if (!eventDevice) {
            return ZE_RESULT_ERROR_INVALID_ARGUMENT;
        }

        const auto rootDeviceIndex = eventDevice->getNEODevice()->getRootDeviceIndex();
        devices.push_back(eventDevice);
        rootDeviceIndices.pushUnique(rootDeviceIndex);
        maxRootDeviceIndex = std::max(maxRootDeviceIndex, rootDeviceIndex);

        isImplicitScalingCapable |= eventDevice->isImplicitScalingCapable();
    }

    auto &rootDeviceEnvironment = getDevice()->getNEODevice()->getRootDeviceEnvironment();
    auto &l0GfxCoreHelper = rootDeviceEnvironment.getHelper<L0GfxCoreHelper>();
    this->isDeviceEventPoolAllocation |= l0GfxCoreHelper.alwaysAllocateEventInLocalMem();

    initializeSizeParameters(numDevices, deviceHandles, *driver, rootDeviceEnvironment);

    if (this->devices.size() > 1) {
        this->isDeviceEventPoolAllocation = false;
    }

    eventPoolAllocations = std::make_unique<NEO::MultiGraphicsAllocation>(maxRootDeviceIndex);

    bool allocatedMemory = false;

    auto neoDevice = devices[0]->getNEODevice();
    auto createAllocationProperties = [&](NEO::DeviceBitfield deviceBitfield) {
        NEO::AllocationProperties allocationProperties{*rootDeviceIndices.begin(), this->eventPoolSize, getAllocationType(), deviceBitfield};
        allocationProperties.alignment = eventAlignment;
        allocationProperties.flags.uncacheable = neoDevice->getProductHelper().isDcFlushAllowed();
        return allocationProperties;
    };

    if (this->isDeviceEventPoolAllocation) {
        this->isHostVisibleEventPoolAllocation = !(isEventPoolDeviceAllocationFlagSet());

        if (NEO::TimestampPoolTraits::isEnabled(neoDevice->getProductHelper()) &&
            !isIpcPoolFlagSet()) {
            auto sharedTsAlloc = neoDevice->getDeviceTimestampPoolAllocator().allocate(this->eventPoolSize);
            if (sharedTsAlloc) {
                this->sharedTimestampAllocation.reset(sharedTsAlloc);
                eventPoolAllocations->addAllocation(this->sharedTimestampAllocation->getGraphicsAllocation());
                allocatedMemory = true;
            }
        }

        if (!allocatedMemory) {
            auto allocationProperties = createAllocationProperties(neoDevice->getDeviceBitfield());

            auto memoryManager = driver->getMemoryManager();
            auto graphicsAllocation = memoryManager->allocateGraphicsMemoryWithProperties(allocationProperties);
            if (graphicsAllocation) {
                eventPoolAllocations->addAllocation(graphicsAllocation);
                allocatedMemory = true;
                if (isIpcPoolFlagSet()) {
                    uint64_t handle = 0;
                    this->isShareableEventMemory = (graphicsAllocation->peekInternalHandle(memoryManager, handle, nullptr) == 0);
                    if (this->isShareableEventMemory && graphicsAllocation->hasInternalHandle(0u)) {
                        unexportedIpcHandle = handle;
                    }
                }
            }
        }
    } else {
        this->isHostVisibleEventPoolAllocation = true;
        auto allocationProperties = createAllocationProperties(NEO::systemMemoryBitfield);

        eventPoolPtr = driver->getMemoryManager()->createMultiGraphicsAllocationInSystemMemoryPool(rootDeviceIndices,
                                                                                                   allocationProperties,
                                                                                                   *eventPoolAllocations);
        if (isIpcPoolFlagSet()) {
            this->isShareableEventMemory = eventPoolAllocations->getDefaultGraphicsAllocation()->isShareableHostMemory();
        }
        allocatedMemory = (nullptr != eventPoolPtr);
    }

    if (!allocatedMemory) {
        return ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY;
    }
    setWriteMemoryOnlyIfTbxMode(*neoDevice, *eventPoolAllocations->getDefaultGraphicsAllocation());
    return ZE_RESULT_SUCCESS;
}

EventPool::~EventPool() {
    if (this->hasExportedIpcHandle && context) {
        context->releaseIpcEventPoolHandleOnDestroy(this->exportedIpcHandle, eventPoolAllocations->getDefaultGraphicsAllocation());
    }
    // Release the opaque-handle import cache ref taken while opening this imported pool.
    if (this->importedIpcCacheId != 0 && this->importedIpcDriverHandle) {
        this->importedIpcDriverHandle->clearCachedImportHandle(this->importedIpcCacheId);
        this->importedIpcCacheId = 0;
    }
    if (eventPoolAllocations) {
        auto graphicsAllocations = eventPoolAllocations->getGraphicsAllocations();
        auto memoryManager = devices[0]->getDriverHandle()->getMemoryManager();
        if (unexportedIpcHandle) {
            memoryManager->closeInternalHandle(*unexportedIpcHandle, 0u, eventPoolAllocations->getDefaultGraphicsAllocation());
        }
        auto sharedTsAlloc = this->sharedTimestampAllocation ? this->sharedTimestampAllocation->getGraphicsAllocation() : nullptr;
        for (auto gpuAllocation : graphicsAllocations) {
            if (gpuAllocation != sharedTsAlloc) {
                memoryManager->freeGraphicsMemory(gpuAllocation);
            }
        }
    }
    if (this->sharedTimestampAllocation) {
        auto neoDevice = devices[0]->getNEODevice();
        neoDevice->getDeviceTimestampPoolAllocator().free(this->sharedTimestampAllocation.release());
    }
}

ze_result_t EventPool::destroy() {
    delete this;

    return ZE_RESULT_SUCCESS;
}

ze_result_t EventPool::createEvent(const ze_event_desc_t *desc, ze_event_handle_t *eventHandle) {
    if (desc->index > (getNumEvents() - 1)) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    auto &l0GfxCoreHelper = getDevice()->getNEODevice()->getRootDeviceEnvironment().getHelper<L0GfxCoreHelper>();

    ze_result_t result = ZE_RESULT_SUCCESS;
    *eventHandle = l0GfxCoreHelper.createEvent(this, desc, getDevice(), result);

    return result;
}

ze_result_t EventPool::getContextHandle(ze_context_handle_t *phContext) {
    *phContext = context->toHandle();
    return ZE_RESULT_SUCCESS;
}

ze_result_t EventPool::getFlags(ze_event_pool_flags_t *pFlags) {
    *pFlags = eventPoolFlags;

    if (eventPoolFlags & ZE_EVENT_POOL_FLAG_KERNEL_MAPPED_TIMESTAMP) {
        *pFlags &= ~ZE_EVENT_POOL_FLAG_KERNEL_TIMESTAMP;
    }
    return ZE_RESULT_SUCCESS;
}

void EventPool::initializeSizeParameters(uint32_t numDevices, ze_device_handle_t *deviceHandles, DriverHandle &driver, const NEO::RootDeviceEnvironment &rootDeviceEnvironment) {

    auto &gfxCoreHelper = rootDeviceEnvironment.getHelper<NEO::GfxCoreHelper>();

    setEventAlignment(static_cast<uint32_t>(gfxCoreHelper.getTimestampPacketAllocatorAlignment()));

    eventPackets = driver.getEventMaxPacketCount(numDevices, deviceHandles);

    auto eventSize = eventPackets * gfxCoreHelper.getSingleTimestampPacketSize();
    if (eventPoolFlags & ZE_EVENT_POOL_FLAG_KERNEL_MAPPED_TIMESTAMP) {
        eventSize += sizeof(NEO::TimeStampData);
    }

    setEventSize(static_cast<uint32_t>(alignUp(eventSize, eventAlignment)));

    eventPoolSize = alignUp<size_t>(this->numEvents * this->eventSize, MemoryConstants::pageSize64k);
}

EventPool *EventPool::create(DriverHandle *driver, Context *context, uint32_t numDevices, ze_device_handle_t *deviceHandles, const ze_event_pool_desc_t *desc, ze_result_t &result) {
    auto eventPool = std::make_unique<EventPool>(desc);

    result = eventPool->initialize(driver, context, numDevices, deviceHandles);
    if (result) {
        return nullptr;
    }
    return eventPool.release();
}

void EventPool::setupDescriptorFlags(const ze_event_pool_desc_t *desc) {
    eventPoolFlags = desc->flags;

    if (eventPoolFlags & ZE_EVENT_POOL_FLAG_KERNEL_MAPPED_TIMESTAMP) {
        eventPoolFlags |= ZE_EVENT_POOL_FLAG_KERNEL_TIMESTAMP;
    }

    this->isIpcPoolFlag = !!(eventPoolFlags & ZE_EVENT_POOL_FLAG_IPC);

    auto pNext = reinterpret_cast<const ze_base_desc_t *>(desc->pNext);

    if (pNext && pNext->stype == ZE_STRUCTURE_TYPE_COUNTER_BASED_EVENT_POOL_EXP_DESC) {
        auto counterBasedDesc = reinterpret_cast<const ze_event_pool_counter_based_exp_desc_t *>(pNext);
        counterBasedFlags = counterBasedDesc->flags;
        if (counterBasedFlags == 0) {
            counterBasedFlags = ZE_EVENT_POOL_COUNTER_BASED_EXP_FLAG_IMMEDIATE;
        }
    }
}

bool EventPool::isEventPoolTimestampFlagSet() const {
    if (const auto timestampOverride = NEO::debugManager.flags.OverrideTimestampEvents.get(); timestampOverride != -1) {
        return !!timestampOverride;
    }
    return !!(eventPoolFlags & ZE_EVENT_POOL_FLAG_KERNEL_TIMESTAMP);
}

NEO::AllocationType EventPool::getAllocationType() const {
    return this->isDeviceEventPoolAllocation ? NEO::AllocationType::gpuTimestampDeviceBuffer : NEO::AllocationType::timestampPacketTagBuffer;
}

ze_result_t EventPool::closeIpcHandle() {
    return this->destroy();
}

ze_result_t Event::counterBasedCreate(ze_context_handle_t hContext, ze_device_handle_t hDevice, const ze_event_counter_based_desc_t *desc, ze_event_handle_t *phEvent) {
    constexpr uint32_t cmdListTypeFlags = (ZE_EVENT_COUNTER_BASED_FLAG_IMMEDIATE | ZE_EVENT_COUNTER_BASED_FLAG_NON_IMMEDIATE);
    constexpr uint32_t allCounterBasedFlags = (cmdListTypeFlags | ZE_EVENT_COUNTER_BASED_FLAG_HOST_VISIBLE | ZE_EVENT_COUNTER_BASED_FLAG_IPC |
                                               ZE_EVENT_COUNTER_BASED_FLAG_DEVICE_TIMESTAMP | ZE_EVENT_COUNTER_BASED_FLAG_HOST_TIMESTAMP |
                                               ZE_EVENT_COUNTER_BASED_FLAG_GRAPH_EXTERNAL);

    auto device = Device::fromHandle(hDevice);
    auto counterBasedEventDesc = desc ? desc : &defaultIntelCounterBasedEventDesc;

    if (!hDevice || !phEvent) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    if ((counterBasedEventDesc->flags & ~allCounterBasedFlags) != 0) {
        return ZE_RESULT_ERROR_INVALID_ENUMERATION;
    }

    const bool ipcFlag = !!(counterBasedEventDesc->flags & ZE_EVENT_COUNTER_BASED_FLAG_IPC);
    const bool timestampFlag = !!(counterBasedEventDesc->flags & ZE_EVENT_COUNTER_BASED_FLAG_DEVICE_TIMESTAMP);
    const bool mappedTimestampFlag = !!(counterBasedEventDesc->flags & ZE_EVENT_COUNTER_BASED_FLAG_HOST_TIMESTAMP);
    const bool externalEvent = !!(counterBasedEventDesc->flags & ZE_EVENT_COUNTER_BASED_FLAG_GRAPH_EXTERNAL);

    uint32_t inputCbFlags = counterBasedEventDesc->flags;
    if ((counterBasedEventDesc->flags & cmdListTypeFlags) == 0) {
        inputCbFlags |= ZE_EVENT_COUNTER_BASED_FLAG_IMMEDIATE;
    }

    if (ipcFlag && (timestampFlag || mappedTimestampFlag)) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    if (timestampFlag && mappedTimestampFlag) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    auto signalScope = counterBasedEventDesc->signal;

    if (NEO::debugManager.flags.MitigateHostVisibleSignal.get()) {
        signalScope &= ~ZE_EVENT_SCOPE_FLAG_HOST;
    }

    EventDescriptor eventDescriptor = {
        .eventPoolAllocation = nullptr,
        .extensions = counterBasedEventDesc->pNext,
        .totalEventSize = 0,
        .maxPacketsCount = 1,
        .counterBasedFlags = inputCbFlags,
        .index = 0,
        .signalScope = signalScope,
        .waitScope = counterBasedEventDesc->wait,
        .timestampPool = timestampFlag || mappedTimestampFlag,
        .kernelMappedTsPoolFlag = mappedTimestampFlag,
        .importedIpcPool = false,
        .ipcPool = ipcFlag,
        .externalEvent = externalEvent,
    };

    ze_result_t result = ZE_RESULT_SUCCESS;

    auto l0Event = device->getL0GfxCoreHelper().createStandaloneEvent(eventDescriptor, device, result);

    *phEvent = l0Event;

    return result;
}

ze_result_t Event::counterBasedGetDeviceAddress(ze_event_handle_t event, uint64_t *completionValue, uint64_t *address) {
    auto eventObj = Event::fromHandle(event);

    if (!eventObj || !completionValue || !address) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    if (eventObj->isCounterBased()) {
        if (!eventObj->getInOrderExecEventHelper().isDataAssigned()) {
            return ZE_RESULT_ERROR_INVALID_ARGUMENT;
        }
        *completionValue = eventObj->getInOrderExecBaseSignalValue();
        *address = eventObj->getInOrderExecEventHelper().getBaseDeviceAddress() + eventObj->getInOrderAllocationOffset();
    } else if (eventObj->isEventTimestampFlagSet()) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    } else {
        *completionValue = Event::State::STATE_SIGNALED;
        *address = eventObj->getCompletionFieldGpuAddress(eventObj->peekEventPool()->getDevice());
    }

    return ZE_RESULT_SUCCESS;
}

ze_result_t Event::counterBasedGetIncrementValue(ze_device_handle_t hDevice, uint32_t *incrementValue) {
    auto device = Device::fromHandle(hDevice);
    if (!device || !incrementValue) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    *incrementValue = device->getAggregatedCopyOffloadIncrementValue();
    return ZE_RESULT_SUCCESS;
}

ze_result_t Event::counterBasedGetMaxValue(ze_device_handle_t hDevice, uint64_t *maxValue) {
    auto device = Device::fromHandle(hDevice);
    if (!device) {
        return ZE_RESULT_ERROR_INVALID_NULL_HANDLE;
    }

    if (!maxValue) {
        return ZE_RESULT_ERROR_INVALID_NULL_POINTER;
    }

    *maxValue = device->getL0GfxCoreHelper().getCounterBasedEventMaxValue();
    return ZE_RESULT_SUCCESS;
}

ze_result_t Event::counterBasedGetIpcHandle(ze_event_handle_t hEvent, ze_ipc_event_counter_based_handle_t *phIpc) {
    auto event = Event::fromHandle(hEvent);
    if (!event || !phIpc || !event->isCounterBasedExplicitlyEnabled()) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    auto ipcData = reinterpret_cast<IpcCounterBasedEventData *>(phIpc->data);

    return event->getCounterBasedIpcHandle(*ipcData);
}

ze_result_t Event::counterBasedOpenIpcHandle(ze_context_handle_t hContext, ze_ipc_event_counter_based_handle_t hIpc, ze_event_handle_t *phEvent) {
    auto context = L0::Context::fromHandle(hContext);

    if (!context || !phEvent) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    auto ipcData = reinterpret_cast<IpcCounterBasedEventData *>(hIpc.data);

    return context->openCounterBasedIpcHandle(*ipcData, phEvent);
}

ImportedCbAllocationsForIpc Event::importCbAllocationsForIpcFor2WaySharing(Device &device, const NEO::InOrderExecEventData &importedInOrderExecEventData, bool allowEventWithoutAssignedData) {
    ImportedCbAllocationsForIpc out;

    if (importedInOrderExecEventData.deviceAllocIpcHandle == 0) {
        if (!allowEventWithoutAssignedData) {
            out.result = ZE_RESULT_ERROR_INVALID_ARGUMENT;
        }
        return out;
    }

    auto &neoDevice = *device.getNEODevice();
    auto context = Context::fromHandle(device.getDriverHandle()->getDefaultContext());
    const bool useOpaqueHandle = (context->settings.useOpaqueHandle != OpaqueHandlingType::none);

    const auto hasHostIpcHandle = (importedInOrderExecEventData.hostAllocIpcHandle != 0);

    auto deviceAlloc = NEO::makeUniqueGraphicsAllocation(neoDevice.getMemoryManager(),
                                                         importCbAllocationForIpc(*context, device, importedInOrderExecEventData.deviceAllocIpcHandle, NEO::DeviceAllocNodeType<true>::getAllocationType(),
                                                                                  !hasHostIpcHandle, importedInOrderExecEventData.exporterProcessId, nullptr, useOpaqueHandle));

    if (!deviceAlloc) {
        out.result = ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY;
        return out;
    }
    setWriteMemoryOnlyIfTbxMode(neoDevice, *deviceAlloc);

    if (hasHostIpcHandle) {
        out.hostAlloc = importCbAllocationForIpc(*context, device, importedInOrderExecEventData.hostAllocIpcHandle, NEO::DeviceAllocNodeType<false>::getAllocationType(), true, importedInOrderExecEventData.exporterProcessId, nullptr, useOpaqueHandle);

        if (!out.hostAlloc) {
            out.result = ZE_RESULT_ERROR_OUT_OF_HOST_MEMORY;
            return out;
        }
        setWriteMemoryOnlyIfTbxMode(neoDevice, *out.hostAlloc);
    } else {
        out.hostAlloc = deviceAlloc.get();
    }

    out.deviceAlloc = deviceAlloc.release();

    return out;
}

bool Event::isCbIpcCommunicationUpdateNeeded(uint64_t newCounterDeviceGpuVa, uint64_t newCounterHostGpuVa) const {
    return (inOrderExecHelper.is2WayIpcSharingEnabled() &&
            ((newCounterDeviceGpuVa != inOrderExecHelper.getBaseDeviceAddress()) || (newCounterHostGpuVa != inOrderExecHelper.getBaseHostGpuAddress())));
}

ze_result_t Event::exportCbAllocationsFor2WayIpcSharing(bool allowEventWithoutAssignedData) {
    if (inOrderExecHelper.isHostStorageDuplicated() && !inOrderExecHelper.is2WayIpcSharingEnabled()) {
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }

    auto memoryManager = device->getNEODevice()->getMemoryManager();
    auto context = Context::fromHandle(device->getDriverHandle()->getDefaultContext());

    auto deviceAlloc = inOrderExecHelper.getDeviceCounterAllocation();

    if (!deviceAlloc) {
        if (allowEventWithoutAssignedData) {
            // not yet assigned, nothing to export
            return ZE_RESULT_SUCCESS;
        } else {
            return ZE_RESULT_ERROR_INVALID_ARGUMENT;
        }
    }

    uint64_t handle = 0;
    if (deviceAlloc->createInternalHandle(memoryManager, 0, handle, nullptr) != 0) {
        return ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY;
    }

    auto deviceOffset = static_cast<size_t>(inOrderExecHelper.getBaseDeviceAddress() - deviceAlloc->getGpuAddress());
    inOrderExecHelper.setDeviceAllocIpcHandle(handle, deviceOffset, NEO::SysCalls::getProcessId());
    registerExportedIpcHandle(*context, *deviceAlloc, handle);

    uint64_t hostHandle = 0;
    size_t hostOffset = 0;

    if (inOrderExecHelper.isHostStorageDuplicated()) {
        auto hostAlloc = inOrderExecHelper.getHostCounterAllocation();
        if (hostAlloc->createInternalHandle(memoryManager, 0, hostHandle, nullptr) != 0) {
            return ZE_RESULT_ERROR_OUT_OF_HOST_MEMORY;
        }
        registerExportedIpcHandle(*context, *hostAlloc, hostHandle);

        hostOffset = ptrDiff(inOrderExecHelper.getBaseHostCpuAddress(), hostAlloc->getUnderlyingBuffer());
    }
    inOrderExecHelper.setHostAllocIpcHandle(hostHandle, hostOffset);

    // make sure that exporter will not attempt to refresh itself
    inOrderExecHelper.setLatestImported2WayIpcData(handle, deviceOffset, hostHandle, hostOffset, NEO::SysCalls::getProcessId());

    inOrderExecHelper.setHasImportedIpcAllocs(false);

    return ZE_RESULT_SUCCESS;
}

void Event::refreshImported2WayIpcCbData() {
    if (!inOrderExecHelper.is2WayIpcImportRefreshNeeded()) {
        return;
    }

    auto inOrderExecEventData = inOrderExecHelper.getEventData();

    auto imported = importCbAllocationsForIpcFor2WaySharing(*device, *inOrderExecEventData, false);
    UNRECOVERABLE_IF(imported.result != ZE_RESULT_SUCCESS);

    inOrderExecHelper.assignAllocationsFromImport(*device->getNEODevice()->getMemoryManager(), *imported.deviceAlloc, *imported.hostAlloc);

    inOrderExecHelper.setLatestImported2WayIpcData(inOrderExecEventData->deviceAllocIpcHandle, inOrderExecEventData->deviceIpcAllocOffset, inOrderExecEventData->hostAllocIpcHandle,
                                                   inOrderExecEventData->hostIpcAllocOffset, inOrderExecEventData->exporterProcessId);
}

ze_result_t Event::openCounterBasedIpcHandle(const IpcCounterBasedEventData &ipcData, ze_event_handle_t *eventHandle,
                                             DriverHandle *driver, Context *context, uint32_t numDevices, ze_device_handle_t *deviceHandles) {

    auto device = Device::fromHandle(*deviceHandles);
    auto memoryManager = driver->getMemoryManager();

    NEO::UniqueGraphicsAllocation communicationAlloc;
    NEO::InOrderExecEventData *inOrderExecEventData = nullptr;

    auto useOpaqueHandle = (context->settings.useOpaqueHandle != OpaqueHandlingType::none);

    ImportedCbAllocationsForIpc imported;

    if (useOpaqueHandle) {
        // Non-empty reservedHandleData: exporter captured a fallback handle for importMemHandle to
        // retry with if the primary import fails. Only the 2-way path populates it on export.
        communicationAlloc = NEO::makeUniqueGraphicsAllocation(memoryManager,
                                                               importCbAllocationForIpc(*context, *device, ipcData.communicationAllocHandle, NEO::InOrderExecEventDataNodeType::getAllocationType(), true, ipcData.processId,
                                                                                        getReservedHandleDataIfSet(ipcData.reservedHandleData), true));

        if (!communicationAlloc) {
            return ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY;
        }

        inOrderExecEventData = reinterpret_cast<NEO::InOrderExecEventData *>(ptrOffset(communicationAlloc->getUnderlyingBuffer(), ipcData.allocOffset));

        imported = importCbAllocationsForIpcFor2WaySharing(*device, *inOrderExecEventData, true);
        if (imported.result != ZE_RESULT_SUCCESS) {
            return imported.result;
        }
    } else {
        // 1-way path never carries reserved handle data - pass nullptr.
        imported.deviceAlloc = importCbAllocationForIpc(*context, *device, ipcData.oneWayAllocCounterHandle, NEO::DeviceAllocNodeType<true>::getAllocationType(), true, ipcData.processId, nullptr, false);

        if (!imported.deviceAlloc) {
            return ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY;
        }
        setWriteMemoryOnlyIfTbxMode(*device->getNEODevice(), *imported.deviceAlloc);
    }

    const EventDescriptor eventDescriptor = {
        .eventPoolAllocation = nullptr,
        .extensions = nullptr,
        .totalEventSize = 0,
        .maxPacketsCount = 1,
        .counterBasedFlags = ipcData.counterBasedFlags,
        .index = 0,
        .signalScope = ipcData.signalScopeFlags,
        .waitScope = ipcData.waitScopeFlags,
        .timestampPool = false,
        .kernelMappedTsPoolFlag = false,
        .importedIpcPool = true,
        .ipcPool = true,
    };

    ze_result_t result = ZE_RESULT_SUCCESS;

    auto event = Event::create<uint64_t>(eventDescriptor, device, result);

    auto &inOrderExecHelper = event->getInOrderExecEventHelper();

    if (imported.deviceAlloc) {
        inOrderExecHelper.setHasImportedIpcAllocs(true);
    }

    if (useOpaqueHandle) {
        inOrderExecHelper.set2WayIpcSharingEnabled(true);
        size_t hostAllocOffset = inOrderExecEventData->hostAllocIpcHandle ? inOrderExecEventData->hostIpcAllocOffset : inOrderExecEventData->deviceIpcAllocOffset;

        inOrderExecHelper.initializeFromExternalAllocation(*communicationAlloc.release(), ipcData.allocOffset);
        uint64_t deviceGpuVa = imported.deviceAlloc ? imported.deviceAlloc->getGpuAddress() + inOrderExecEventData->deviceIpcAllocOffset : 0;
        uint64_t hostGpuVa = imported.hostAlloc ? imported.hostAlloc->getGpuAddress() + hostAllocOffset : 0;
        uint64_t *hostCpuVa = imported.hostAlloc ? static_cast<uint64_t *>(ptrOffset(imported.hostAlloc->getUnderlyingBuffer(), hostAllocOffset)) : nullptr;

        inOrderExecHelper.assignData(inOrderExecEventData->counterValue, inOrderExecEventData->counterOffset, inOrderExecEventData->devicePartitions, inOrderExecEventData->hostPartitions,
                                     imported.deviceAlloc, imported.hostAlloc, deviceGpuVa, hostGpuVa, hostCpuVa, 0, 0, (imported.deviceAlloc != imported.hostAlloc), true);

        inOrderExecHelper.setLatestImported2WayIpcData(inOrderExecEventData->deviceAllocIpcHandle, inOrderExecEventData->deviceIpcAllocOffset, inOrderExecEventData->hostAllocIpcHandle,
                                                       inOrderExecEventData->hostIpcAllocOffset, inOrderExecEventData->exporterProcessId);
    } else {
        auto node = device->getInOrderSharableEventDataAllocator()->getTag();
        node->initialize();
        inOrderExecHelper.initializeFromTagNode(*node, device->getRootDeviceIndex());

        UNRECOVERABLE_IF(!imported.deviceAlloc->getUnderlyingBuffer());

        uint64_t deviceGpuVa = imported.deviceAlloc->getGpuAddress() + ipcData.allocOffset;
        uint64_t hostGpuVa = deviceGpuVa;
        uint64_t *hostCpuVa = static_cast<uint64_t *>(ptrOffset(imported.deviceAlloc->getUnderlyingBuffer(), ipcData.allocOffset));

        inOrderExecHelper.assignData(ipcData.oneWayCounterValue, 0, ipcData.oneWayPartitionCount, ipcData.oneWayPartitionCount,
                                     imported.deviceAlloc, imported.deviceAlloc, deviceGpuVa, hostGpuVa, hostCpuVa, 0, 0, false, true);
    }

    *eventHandle = event;

    return result;
}

ze_result_t Event::getCounterBasedIpcHandle(IpcCounterBasedEventData &ipcData) {
    if (!this->isSharableCounterBased || !isCounterBasedExplicitlyEnabled() || isEventTimestampFlagSet() || inOrderExecHelper.isFromExternalMemory()) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    auto &sharableEventDataHelper = inOrderExecHelper.getSharableEventDataHelper();
    auto memoryManager = device->getNEODevice()->getMemoryManager();
    auto context = Context::fromHandle(device->getDriverHandle()->getDefaultContext());

    inOrderExecHelper.set2WayIpcSharingEnabled(context->settings.useOpaqueHandle != OpaqueHandlingType::none);

    if (!inOrderExecHelper.is2WayIpcSharingEnabled() && !inOrderExecHelper.isDataAssigned()) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    ipcData = {};
    ipcData.counterBasedFlags = static_cast<uint8_t>(this->counterBasedFlags);
    ipcData.signalScopeFlags = static_cast<uint8_t>(this->signalScope);
    ipcData.waitScopeFlags = static_cast<uint8_t>(this->waitScope);
    ipcData.processId = NEO::SysCalls::getCurrentProcessId();

    if (auto ret = exportCbAllocationsFor2WayIpcSharing(inOrderExecHelper.is2WayIpcSharingEnabled()); ret != ZE_RESULT_SUCCESS) {
        return ret;
    }

    if (!inOrderExecHelper.is2WayIpcSharingEnabled()) {
        auto eventData = inOrderExecHelper.getEventData();

        ipcData.oneWayCounterValue = eventData->counterValue;
        ipcData.oneWayPartitionCount = static_cast<uint8_t>(eventData->devicePartitions);
        ipcData.oneWayAllocCounterHandle = eventData->deviceAllocIpcHandle;
        ipcData.allocOffset = static_cast<uint32_t>(eventData->deviceIpcAllocOffset);

        // 1-way device alloc handle is captured earlier (not via createInternalHandle here), so no
        // reserved fallback handle is available on this path.
        return ZE_RESULT_SUCCESS;
    }

    auto &communicationAlloc = *sharableEventDataHelper.getAllocation();
    uint64_t communicationHandle = 0;
    // Primary handle first - must not be affected by reserved handle data availability.
    if (communicationAlloc.createInternalHandle(memoryManager, 0, communicationHandle, nullptr) != 0) {
        return ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY;
    }
    registerExportedIpcHandle(*context, communicationAlloc, communicationHandle);

    ipcData.communicationAllocHandle = communicationHandle;
    ipcData.allocOffset = static_cast<uint32_t>(sharableEventDataHelper.getAllocationOffset());

    // Best-effort reserved fallback handle for the importer, only when fabric access is supported.
    // Never fails the export - reservedHandleData is left zero-filled if unavailable.
    if (device->getDriverHandle()->isFabricAccessSupported()) {
        uint64_t unusedHandle = communicationHandle;
        uint8_t reservedHandleDataStorage[sizeof(ipcData.reservedHandleData)] = {0};
        if (communicationAlloc.createInternalHandle(memoryManager, 0, unusedHandle, reservedHandleDataStorage) == 0) {
            memcpy_s(ipcData.reservedHandleData, sizeof(ipcData.reservedHandleData), reservedHandleDataStorage, sizeof(reservedHandleDataStorage));
        }
    }

    return ZE_RESULT_SUCCESS;
}

ze_result_t EventPool::getIpcHandle(ze_ipc_event_pool_handle_t *ipcHandle) {
    if (!this->isShareableEventMemory) {
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }

    auto memoryManager = context->getDriverHandle()->getMemoryManager();
    auto allocation = eventPoolAllocations->getDefaultGraphicsAllocation();

    std::lock_guard lock{ipcExportMutex};
    // Get the primary handle first, exactly as before - this must not be affected by whether
    // reserved handle data is available or not.
    uint64_t handle{};
    if (allocation->peekInternalHandle(memoryManager, handle, nullptr) != 0) {
        return ZE_RESULT_ERROR_OUT_OF_HOST_MEMORY;
    }
    memoryManager->registerIpcExportedAllocation(allocation);

    // Track the exported handle so that zeEventPoolPutIpcHandle can release it (mirrors IPC memory).
    context->trackIpcEventPoolHandle(handle, allocation);
    unexportedIpcHandle.reset();
    this->exportedIpcHandle = handle;
    this->hasExportedIpcHandle = true;

    // Best-effort reserved fallback handle for the importer, only when fabric access is supported.
    // Never fails the export - reservedHandleData is left zero-filled if unavailable.
    uint8_t reservedHandleDataStorage[32] = {0};
    bool hasReservedHandleData = false;
    if (context->settings.useOpaqueHandle &&
        getDevice()->getDriverHandle()->isFabricAccessSupported()) {
        uint64_t unusedHandle = handle;
        hasReservedHandleData = (allocation->peekInternalHandle(memoryManager, unusedHandle, reservedHandleDataStorage) == 0);
    }

    IpcOpaqueEventPoolData &ipcData = *reinterpret_cast<IpcOpaqueEventPoolData *>(ipcHandle->data);
    ipcData = {};
    ipcData.handle.val = handle;
    ipcData.numEvents = static_cast<uint32_t>(numEvents);
    ipcData.maxEventPackets = static_cast<uint8_t>(getEventMaxPackets());
    ipcData.numDevices = static_cast<uint8_t>(devices.size());
    ipcData.isDeviceEventPoolAllocation = isDeviceEventPoolAllocation;
    ipcData.isHostVisibleEventPoolAllocation = isHostVisibleEventPoolAllocation;
    ipcData.isImplicitScalingCapable = isImplicitScalingCapable;
    ipcData.isEventPoolKernelMappedTsFlagSet = isEventPoolKernelMappedTsFlagSet();
    ipcData.isEventPoolTsFlagSet = isEventPoolTimestampFlagSet();
    if (context->settings.useOpaqueHandle) {
        ipcData.type = context->settings.handleType;
        ipcData.processId = NEO::SysCalls::getCurrentProcessId();
        // Set opaqueHandle to same value as handle (similar to IPC memory)
        ipcData.opaqueHandle.val = handle;
        if (hasReservedHandleData) {
            memcpy_s(ipcData.reservedHandleData, sizeof(ipcData.reservedHandleData), reservedHandleDataStorage, sizeof(reservedHandleDataStorage));
        }
    }
    return ZE_RESULT_SUCCESS;
}

ze_result_t EventPool::openEventPoolIpcHandle(const ze_ipc_event_pool_handle_t &ipcEventPoolHandle, ze_event_pool_handle_t *eventPoolHandle,
                                              DriverHandle *driver, Context *context, uint32_t numDevices, ze_device_handle_t *deviceHandles) {
    // IpcOpaqueEventPoolData is the wire format written by getIpcHandle - parse it directly (see event.h).
    const IpcOpaqueEventPoolData &poolData = *reinterpret_cast<const IpcOpaqueEventPoolData *>(ipcEventPoolHandle.data);

    ze_event_pool_desc_t desc = {ZE_STRUCTURE_TYPE_EVENT_POOL_DESC};
    if (poolData.isEventPoolKernelMappedTsFlagSet) {
        desc.flags |= ZE_EVENT_POOL_FLAG_KERNEL_MAPPED_TIMESTAMP;
    }
    if (poolData.isEventPoolTsFlagSet) {
        desc.flags |= ZE_EVENT_POOL_FLAG_KERNEL_TIMESTAMP;
    }
    desc.count = static_cast<uint32_t>(poolData.numEvents);
    auto eventPool = std::make_unique<EventPool>(&desc);
    eventPool->isDeviceEventPoolAllocation = poolData.isDeviceEventPoolAllocation;
    eventPool->isHostVisibleEventPoolAllocation = poolData.isHostVisibleEventPoolAllocation;
    eventPool->isImplicitScalingCapable = poolData.isImplicitScalingCapable;
    UNRECOVERABLE_IF(numDevices == 0);
    auto device = Device::fromHandle(*deviceHandles);
    auto neoDevice = device->getNEODevice();
    const auto rootDeviceIndex = neoDevice->getRootDeviceIndex();
    if (poolData.numDevices == 1) {
        numDevices = 1;
    }
    NEO::MemoryManager::OsHandleData osHandleData{static_cast<uint64_t>(poolData.handle.val)};

    uint32_t parentID = 0;
    uint32_t shareWithNoNTHandle = 0;
    uint64_t importHandle = static_cast<uint64_t>(poolData.handle.val);
    bool ownsImportHandle = false;
    bool importOnlyFromReservedHandleData = false;

    // Non-empty reservedHandleData: exporter captured a fallback handle. Only trust it if this side
    // also enables useOpaqueHandle.
    void *reservedHandleData = nullptr;

    if (context->settings.useOpaqueHandle) {
        reservedHandleData = getReservedHandleDataIfSet(poolData.reservedHandleData);
        parentID = poolData.processId;

        // Check if opaque handle should be used (similar to IPC memory)
        uint64_t handle = static_cast<uint64_t>(poolData.handle.val);
        uint64_t opaqueHandle = static_cast<uint64_t>(poolData.opaqueHandle.val);
        bool isOpaqueHandle = (handle == opaqueHandle);

        if (isOpaqueHandle) {
            // Per-handle cacheId so the importer-side fd cache is not keyed on a constant across pools.
            auto cacheId = Context::computeIpcCacheId(handle, 0, parentID, static_cast<uint8_t>(context->settings.handleType), static_cast<uint8_t>(InternalMemoryType::notSpecified));

            auto importResult = context->importOpaqueHandleWithFallback(
                handle,
                parentID,
                cacheId,
                reservedHandleData,
                neoDevice);

            if (importResult.success) {
                importHandle = importResult.importHandle;
                ownsImportHandle = importResult.ownsImportHandle;

                // Record the cache ref taken above so ~EventPool releases it on both success and open-failure paths.
                eventPool->importedIpcCacheId = cacheId;
                eventPool->importedIpcDriverHandle = driver;
            } else if (reservedHandleData != nullptr) {
                importOnlyFromReservedHandleData = true;
            } else {
                return ZE_RESULT_ERROR_INVALID_ARGUMENT;
            }
        }

        if (NEO::debugManager.flags.EnableipcSupportedAllocationByDefault.get()) {
            const auto &hwInfo = neoDevice->getHardwareInfo();
            shareWithNoNTHandle = hwInfo.caps.shareMemoryWithoutNTHandle;
        }
    }
    osHandleData.parentProcessId = parentID;
    osHandleData.handle = static_cast<NEO::osHandle>(importHandle);

    eventPool->initializeSizeParameters(numDevices, deviceHandles, *driver, neoDevice->getRootDeviceEnvironment());
    if (eventPool->getEventMaxPackets() != poolData.maxEventPackets) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(),
                     stderr,
                     "IPC handle max event packets %u does not match context devices max event packet %u\n",
                     poolData.maxEventPackets, eventPool->getEventMaxPackets());
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    NEO::AllocationProperties unifiedMemoryProperties{rootDeviceIndex,
                                                      eventPool->getEventPoolSize(),
                                                      eventPool->getAllocationType(),
                                                      NEO::systemMemoryBitfield};

    unifiedMemoryProperties.flags.ipcSupportedAllocationByDefault = shareWithNoNTHandle;
    unifiedMemoryProperties.subDevicesBitfield = neoDevice->getDeviceBitfield();
    auto memoryManager = driver->getMemoryManager();
    auto importFromSharedHandle = [&]() {
        return memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData,
                                                                       unifiedMemoryProperties,
                                                                       false,
                                                                       eventPool->isHostVisibleEventPoolAllocation,
                                                                       false,
                                                                       nullptr);
    };

    NEO::GraphicsAllocation *alloc = nullptr;
    if (!importOnlyFromReservedHandleData) {
        alloc = importFromSharedHandle();
        if (alloc == nullptr && ownsImportHandle) {
            memoryManager->closeInternalHandle(importHandle, 0u, nullptr);
        }
    }

    // Primary import failed - retry via the reserved fallback handle (mirrors importMemHandle).
    int fallbackFd = 0;
    if (alloc == nullptr && reservedHandleData != nullptr) {
        fallbackFd = memoryManager->getImportHandleFromReservedHandleData(reservedHandleData, rootDeviceIndex);
        if (fallbackFd >= 0) {
            osHandleData.handle = static_cast<NEO::osHandle>(fallbackFd);
            alloc = importFromSharedHandle();
            if (alloc == nullptr) {
                uint64_t fallbackHandle = static_cast<uint64_t>(fallbackFd);
                memoryManager->closeInternalHandle(fallbackHandle, 0u, nullptr);
            }
        } else if (importOnlyFromReservedHandleData) {
            return getErrorCodeForFabricError(fallbackFd, ZE_RESULT_ERROR_INVALID_ARGUMENT);
        }
    }

    if (alloc == nullptr) {
        return getErrorCodeForFabricError(fallbackFd, ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY);
    }
    setWriteMemoryOnlyIfTbxMode(*neoDevice, *alloc);

    eventPool->context = context;
    const auto maxRootDeviceIndex = *std::max_element(context->rootDeviceIndices.begin(), context->rootDeviceIndices.end());
    eventPool->eventPoolAllocations = std::make_unique<NEO::MultiGraphicsAllocation>(maxRootDeviceIndex);
    eventPool->eventPoolAllocations->addAllocation(alloc);
    eventPool->eventPoolPtr = reinterpret_cast<void *>(alloc->getUnderlyingBuffer());
    for (uint32_t i = 0; i < numDevices; i++) {
        eventPool->devices.push_back(Device::fromHandle(deviceHandles[i]));
    }
    eventPool->isImportedIpcPool = true;

    for (auto currDeviceIndex : context->rootDeviceIndices) {
        if (currDeviceIndex == rootDeviceIndex) {
            continue;
        }

        NEO::GraphicsAllocation *graphicsAllocation = nullptr;
        if (eventPool->isDeviceEventPoolAllocation) {
            auto peerDevice = Device::fromHandle(context->getDevices().at(currDeviceIndex))->getNEODevice();
            if (!neoDevice->canAccessPeer(peerDevice)) {
                continue;
            }

            uint64_t peerHandle = 0;
            if (alloc->peekInternalHandle(memoryManager, peerHandle, nullptr) < 0) {
                return ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY;
            }
            NEO::AllocationProperties peerProperties = unifiedMemoryProperties;
            peerProperties.rootDeviceIndex = currDeviceIndex;
            peerProperties.subDevicesBitfield = peerDevice->getDeviceBitfield();
            graphicsAllocation = memoryManager->createGraphicsAllocationFromSharedHandle(NEO::MemoryManager::OsHandleData{peerHandle},
                                                                                         peerProperties,
                                                                                         false,
                                                                                         false,
                                                                                         false,
                                                                                         nullptr);
            if (graphicsAllocation) {
                graphicsAllocation->setSharedHandle(std::numeric_limits<NEO::osHandle>::max());
            }
            memoryManager->closeInternalHandle(peerHandle, 0u, alloc);
            if (!graphicsAllocation) {
                return ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY;
            }
        } else {
            unifiedMemoryProperties.rootDeviceIndex = currDeviceIndex;
            unifiedMemoryProperties.flags.isUSMHostAllocation = true;
            unifiedMemoryProperties.flags.forceSystemMemory = true;
            unifiedMemoryProperties.flags.allocateMemory = false;
            graphicsAllocation = memoryManager->createGraphicsAllocationFromExistingStorage(unifiedMemoryProperties,
                                                                                            eventPool->eventPoolPtr,
                                                                                            eventPool->getAllocation());
            if (!graphicsAllocation) {
                return ZE_RESULT_ERROR_OUT_OF_HOST_MEMORY;
            }
        }
        eventPool->eventPoolAllocations->addAllocation(graphicsAllocation);
    }

    *eventPoolHandle = eventPool.release();

    return ZE_RESULT_SUCCESS;
}

ze_result_t Event::destroy() {
    resetInOrderTimestampNode(nullptr, 0);
    resetAdditionalTimestampNode(nullptr, 0, true);
    inOrderExecHelper.releaseNotUsedTempTimestampNodes();

    if (isCounterBasedExplicitlyEnabled()) {
        unregisterExportedIpcHandles();
        if (inOrderExecHelper.containsImportedIpcAllocs()) {
            auto memoryManager = device->getNEODevice()->getMemoryManager();

            memoryManager->freeGraphicsMemory(inOrderExecHelper.getDeviceCounterAllocation());
            if (inOrderExecHelper.isHostStorageDuplicated()) {
                memoryManager->freeGraphicsMemory(inOrderExecHelper.getHostCounterAllocation());
            }
        }
        inOrderExecHelper.releaseResources(*device->getNEODevice()->getMemoryManager());
    }

    delete this;
    return ZE_RESULT_SUCCESS;
}

void Event::unregisterExportedIpcHandles() {
    if (exportedIpcServerHandles.empty()) {
        return;
    }

    auto context = Context::fromHandle(device->getDriverHandle()->getDefaultContext());
    for (auto handle : exportedIpcServerHandles) {
        context->unregisterIpcHandleWithServer(handle);
    }
    exportedIpcServerHandles.clear();
}

void Event::registerExportedIpcHandle(Context &context, NEO::GraphicsAllocation &allocation, uint64_t handle) {
    device->getNEODevice()->getMemoryManager()->registerIpcExportedAllocation(&allocation);
    if (context.isSocketHandleSharingSupported()) {
        context.registerIpcHandleWithServer(handle);
        exportedIpcServerHandles.push_back(handle);
    }
}

void Event::enableCounterBasedMode(bool apiRequest, uint32_t flags) {
    if (counterBasedMode == CounterBasedMode::initiallyDisabled) {
        counterBasedMode = apiRequest ? CounterBasedMode::explicitlyEnabled : CounterBasedMode::implicitlyEnabled;
        counterBasedFlags = flags;
    }
}

void Event::disableImplicitCounterBasedMode() {
    if (counterBasedMode == CounterBasedMode::implicitlyEnabled || counterBasedMode == CounterBasedMode::initiallyDisabled) {
        counterBasedMode = CounterBasedMode::implicitlyDisabled;
        counterBasedFlags = 0;
        unsetInOrderExecInfo();
    }
}

uint64_t Event::getGpuAddress(Device *device) const {
    if (inOrderExecHelper.hasTimestampNodes()) {
        return inOrderExecHelper.getLatestTimestampNode()->getGpuAddress();
    }
    return getAllocation(device)->getGpuAddress() + this->eventPoolOffset + this->offsetInSharedAlloc;
}

void *Event::getHostAddress() const {
    if (inOrderExecHelper.hasTimestampNodes()) {
        return inOrderExecHelper.getLatestTimestampNode()->getCpuBase();
    }

    return this->hostAddressFromPool;
}

NEO::GraphicsAllocation *Event::getAllocation(Device *device) const {
    auto rootDeviceIndex = device->getNEODevice()->getRootDeviceIndex();

    if (inOrderExecHelper.hasTimestampNodes()) {
        return inOrderExecHelper.getLatestTimestampNode()->getBaseGraphicsAllocation()->getGraphicsAllocation(rootDeviceIndex);
    } else if (eventPoolAllocation) {
        return eventPoolAllocation->getGraphicsAllocation(rootDeviceIndex);
    }

    return nullptr;
}

void Event::setGpuStartTimestamp() {
    if (isEventTimestampFlagSet()) {
        this->device->getGlobalTimestamps(&cpuStartTimestamp, &gpuStartTimestamp);
        cpuStartTimestamp = cpuStartTimestamp / this->device->getNEODevice()->getDeviceInfo().outProfilingTimerResolution;
    }
}

void Event::setGpuEndTimestamp() {
    if (isEventTimestampFlagSet()) {
        auto resolution = this->device->getNEODevice()->getDeviceInfo().outProfilingTimerResolution;
        uint64_t cpuEndTimestamp = 0;
        this->device->getNEODevice()->getOSTime()->getCpuTime(&cpuEndTimestamp);
        cpuEndTimestamp = cpuEndTimestamp / resolution;
        this->gpuEndTimestamp = gpuStartTimestamp + std::max<size_t>(1u, (cpuEndTimestamp - cpuStartTimestamp));
    }
}

void *Event::getCompletionFieldHostAddress() const {
    return ptrOffset(getHostAddress(), getCompletionFieldOffset());
}

void Event::resetPackets(bool resetAllPackets) {
    if (resetAllPackets) {
        resetPacketsUsedCount();
    }
    cpuStartTimestamp = 0;
    gpuStartTimestamp = 0;
    gpuEndTimestamp = 0;
    this->csrs.clear();
    this->csrs.push_back(this->device->getNEODevice()->getDefaultEngine().commandStreamReceiver);
    this->csrForCacheFlush = nullptr;
    this->signalerPreviousContexts.clear();
}

void Event::setIsCompleted() {
    if (this->isCompleted.load() == STATE_CLEARED) {
        this->isCompleted = STATE_SIGNALED;
    }
    unsetCmdQueue();
}

void Event::updateInOrderExecState(std::shared_ptr<NEO::InOrderExecInfo> &newInOrderExecInfo, uint64_t signalValue, uint32_t allocationOffset, uint32_t hostCounterSlot) {
    resetCompletionStatus();
    clearCleanupTaskCounts();

    const bool ipcExportUpdateNeeded = isCbIpcCommunicationUpdateNeeded(newInOrderExecInfo->getBaseDeviceAddress(), newInOrderExecInfo->getBaseHostGpuAddress(hostCounterSlot));

    if (ipcExportUpdateNeeded) {
        unregisterExportedIpcHandles();
        inOrderExecHelper.releaseImportedAllocations(*device->getNEODevice()->getMemoryManager());
    }

    inOrderExecHelper.updateInOrderExecState(newInOrderExecInfo, signalValue, allocationOffset, hostCounterSlot);

    if (ipcExportUpdateNeeded) {
        exportCbAllocationsFor2WayIpcSharing(false);
    }
}

void Event::updateInOrdeState(NEO::InOrderExecEventHelper &input) {
    resetCompletionStatus();
    clearCleanupTaskCounts();

    input.copyData(this->inOrderExecHelper);
}

uint64_t Event::getInOrderIncrementValue(uint32_t partitionCount) const {
    DEBUG_BREAK_IF(inOrderExecHelper.getIncrementValue() % partitionCount != 0);
    return (inOrderExecHelper.getIncrementValue() / partitionCount);
}

void Event::setLatestUsedCmdQueue(CommandQueue *newCmdQ) {
    this->latestUsedCmdQueue.store(newCmdQ, std::memory_order_release);
}

void Event::unsetCmdQueue() {
    auto cmdQueue = this->latestUsedCmdQueue.exchange(nullptr, std::memory_order_acq_rel);
    if (!cmdQueue) {
        return;
    }

    for (auto &csr : csrs) {
        csr->unregisterClient(cmdQueue);
    }
}

void Event::setReferenceTs(uint64_t currentCpuTimeStamp) {
    auto referenceTs = peekReferenceTs();
    const auto recalculate =
        (currentCpuTimeStamp - referenceTs->cpuTimeinNS) > timestampRefreshIntervalInNanoSec;
    if (referenceTs->cpuTimeinNS == 0 || recalculate) {
        device->getNEODevice()->getOSTime()->getGpuCpuTime(referenceTs, true);
    }
}

void Event::unsetInOrderExecInfo() {
    resetInOrderTimestampNode(nullptr, 0);
    inOrderExecHelper.unsetInOrderExecInfo();
    apiRequiredGraphExternalEvent = false;
    isSignalledAsGraphInternalEvent = false;
}

void Event::clearTimestampTagDataIfRequired(uint32_t partitionCount, NEO::TagNodeBase *node) {
    if (NEO::debugManager.flags.ClearStandaloneInOrderTimestampAllocation.get() != 0) {
        clearTimestampTagData(partitionCount, node);
    }
}

void Event::resetInOrderTimestampNode(NEO::TagNodeBase *newNode, uint32_t partitionCount) {
    if (inOrderExecHelper.getIncrementValue() == 0 || !newNode) {
        inOrderExecHelper.moveTimestampNodeToReleaseList();
    }

    if (newNode) {
        inOrderExecHelper.addTimestampNode(newNode);
        clearTimestampTagDataIfRequired(partitionCount, newNode);
    }
}

void Event::resetAdditionalTimestampNode(NEO::TagNodeBase *newNode, uint32_t partitionCount, bool resetAggregatedEvent) {
    if (inOrderExecHelper.getIncrementValue() > 0) {
        if (newNode) {
            inOrderExecHelper.addAdditionalTimestampNode(newNode);
            clearTimestampTagDataIfRequired(partitionCount, newNode);
        } else if (resetAggregatedEvent) {
            // If we are resetting aggregated event, we need to clear all additional timestamp nodes
            inOrderExecHelper.moveAdditionalTimestampNodesToReleaseList();
        }

        return;
    }

    inOrderExecHelper.moveAdditionalTimestampNodesToReleaseList();

    if (newNode) {
        inOrderExecHelper.addAdditionalTimestampNode(newNode);
        clearTimestampTagDataIfRequired(partitionCount, newNode);
    }
}

NEO::GraphicsAllocation *Event::getExternalCounterAllocationFromAddress(uint64_t *address) const {
    NEO::SvmAllocationData *allocData = nullptr;
    if (!address || !device->getDriverHandle()->findAllocationDataForRange(address, sizeof(uint64_t), allocData)) {
        return nullptr;
    }

    return allocData->gpuAllocations.getGraphicsAllocation(device->getRootDeviceIndex());
}

ze_result_t Event::getCounterBasedFlags(ze_event_counter_based_flags_t *pFlags) const {
    *pFlags = this->isCounterBased() ? this->counterBasedFlags : 0;
    return ZE_RESULT_SUCCESS;
}

ze_result_t Event::enableExtensions(const EventDescriptor &eventDescriptor) {
    bool interruptMode = false;
    bool kmdWaitMode = false;
    bool externalInterruptWait = false;

    auto applySyncMode = [&](const auto &syncModeDesc, uint32_t signalInterruptFlag, uint32_t lowPowerWaitFlag, uint32_t externalInterruptWaitFlag) {
        interruptMode = !!(syncModeDesc.syncModeFlags & signalInterruptFlag);
        kmdWaitMode = !!(syncModeDesc.syncModeFlags & lowPowerWaitFlag);
        externalInterruptWait = !!(syncModeDesc.syncModeFlags & externalInterruptWaitFlag);

        if (interruptMode && !device->getProductHelper().isInterruptSupported(device->getNEODevice()->getRootDeviceEnvironment())) {
            return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
        }

        if (externalInterruptWait) {
            setExternalInterruptId(syncModeDesc.externalInterruptId);
            UNRECOVERABLE_IF(syncModeDesc.externalInterruptId > 0 && eventDescriptor.eventPoolAllocation);
        }
        return ZE_RESULT_SUCCESS;
    };

    auto applyExternalSyncAllocation = [&](const auto &externalSyncAllocDesc) {
        if (!externalSyncAllocDesc.deviceAddress || externalSyncAllocDesc.completionValue > device->getL0GfxCoreHelper().getCounterBasedEventMaxValue()) {
            return ZE_RESULT_ERROR_INVALID_ARGUMENT;
        }

        auto deviceAlloc = getExternalCounterAllocationFromAddress(externalSyncAllocDesc.deviceAddress);
        auto hostAlloc = getExternalCounterAllocationFromAddress(externalSyncAllocDesc.hostAddress);

        inOrderExecHelper.assignData(externalSyncAllocDesc.completionValue, 0, 1, 1, deviceAlloc, hostAlloc, castToUint64(externalSyncAllocDesc.deviceAddress), 0,
                                     externalSyncAllocDesc.hostAddress, 0, 0, (deviceAlloc != hostAlloc), true);
        disableHostCaching(true);
        return ZE_RESULT_SUCCESS;
    };

    auto applyExternalAggregateStorage = [&](const auto &externalStorageDesc) {
        auto deviceAlloc = getExternalCounterAllocationFromAddress(externalStorageDesc.deviceAddress);
        if (!deviceAlloc || externalStorageDesc.incrementValue == 0 || externalStorageDesc.completionValue > device->getL0GfxCoreHelper().getCounterBasedEventMaxValue()) {
            return ZE_RESULT_ERROR_INVALID_ARGUMENT;
        }

        const auto deviceAddress = castToUint64(externalStorageDesc.deviceAddress);
        auto hostAddress = ptrOffset(device->getNEODevice()->getMemoryManager()->lockResource(deviceAlloc), ptrDiff(deviceAddress, deviceAlloc->getGpuAddress()));

        inOrderExecHelper.assignData(externalStorageDesc.completionValue, 0, 1, 1, deviceAlloc, deviceAlloc, deviceAddress, deviceAddress, reinterpret_cast<uint64_t *>(hostAddress),
                                     externalStorageDesc.incrementValue, 0, false, true);
        disableHostCaching(true);
        return ZE_RESULT_SUCCESS;
    };

    for (auto extendedDesc = reinterpret_cast<const ze_base_desc_t *>(eventDescriptor.extensions); extendedDesc; extendedDesc = reinterpret_cast<const ze_base_desc_t *>(extendedDesc->pNext)) {
        auto result = ZE_RESULT_SUCCESS;
        switch (static_cast<uint32_t>(extendedDesc->stype)) {
        case ZE_STRUCTURE_TYPE_EVENT_SYNC_MODE_DESC:
            result = applySyncMode(*reinterpret_cast<const ze_event_sync_mode_desc_t *>(extendedDesc), ZE_EVENT_SYNC_MODE_FLAG_SIGNAL_INTERRUPT,
                                   ZE_EVENT_SYNC_MODE_FLAG_LOW_POWER_WAIT, ZE_EVENT_SYNC_MODE_FLAG_EXTERNAL_INTERRUPT_WAIT);
            break;
        case ZEX_INTEL_STRUCTURE_TYPE_EVENT_SYNC_MODE_EXP_DESC:
            result = applySyncMode(*reinterpret_cast<const zex_intel_event_sync_mode_exp_desc_t *>(extendedDesc), ZEX_INTEL_EVENT_SYNC_MODE_EXP_FLAG_SIGNAL_INTERRUPT,
                                   ZEX_INTEL_EVENT_SYNC_MODE_EXP_FLAG_LOW_POWER_WAIT, ZEX_INTEL_EVENT_SYNC_MODE_EXP_FLAG_EXTERNAL_INTERRUPT_WAIT);
            break;
        case ZE_STRUCTURE_TYPE_EVENT_COUNTER_BASED_EXTERNAL_SYNC_ALLOCATION_DESC:
            result = applyExternalSyncAllocation(*reinterpret_cast<const ze_event_counter_based_external_sync_allocation_desc_t *>(extendedDesc));
            break;
        case ZEX_STRUCTURE_COUNTER_BASED_EVENT_EXTERNAL_SYNC_ALLOC_PROPERTIES:
            result = applyExternalSyncAllocation(*reinterpret_cast<const zex_counter_based_event_external_sync_alloc_properties_t *>(extendedDesc));
            break;
        case ZE_STRUCTURE_TYPE_EVENT_COUNTER_BASED_EXTERNAL_AGGREGATE_STORAGE_DESC:
            result = applyExternalAggregateStorage(*reinterpret_cast<const ze_event_counter_based_external_aggregate_storage_desc_t *>(extendedDesc));
            break;
        case ZEX_STRUCTURE_COUNTER_BASED_EVENT_EXTERNAL_STORAGE_ALLOC_PROPERTIES:
            result = applyExternalAggregateStorage(*reinterpret_cast<const zex_counter_based_event_external_storage_properties_t *>(extendedDesc));
            break;
        default:
            break;
        }

        if (result != ZE_RESULT_SUCCESS) {
            return result;
        }
    }

    const bool waitForUserFenceOnHostSynchronize = (NEO::debugManager.flags.WaitForUserFenceOnEventHostSynchronize.get() == 1);
    interruptMode |= waitForUserFenceOnHostSynchronize;
    kmdWaitMode |= waitForUserFenceOnHostSynchronize;

    if (interruptMode) {
        enableInterruptMode();
    }

    [[maybe_unused]] const bool userFenceNotEqualSupported = !csrs.empty() && csrs[0]->isWaitUserFenceNotEqualSupported();
    [[maybe_unused]] const bool hostVisibleForKmdWait = eventDescriptor.hostVisibleEventPoolAllocation ||
                                                        (this->isCounterBased() && this->isSignalScope(ZE_EVENT_SCOPE_FLAG_HOST));
    setLinuxUserFenceKmdWaitEnabled(NEO::debugManager.flags.EventHostSynchronizeLinuxUserFenceKmdWait.get() &&
                                    hostVisibleForKmdWait &&
                                    userFenceNotEqualSupported);
    setWindowsDiscreteKmdWaitEnabled(NEO::debugManager.flags.EventHostSynchronizeWindowsDiscreteKmdWait.get() &&
                                     hostVisibleForKmdWait &&
                                     !this->device->getNEODevice()->getHardwareInfo().capabilityTable.isIntegratedDevice &&
                                     !csrs.empty() && EventHostSynchronize::isNativeWddm(*csrs[0]));

    if (externalInterruptWait || (interruptMode && kmdWaitMode)) {
        enableKmdWaitMode();
    }

    return ZE_RESULT_SUCCESS;
}

CommandList *Event::getRecordedSignalFrom() const {
    auto entry = this->recordedSignalEntry.lock();
    return (entry && (false == entry->paused)) ? entry->signalFrom : nullptr;
}

bool Event::isBeingUsedInActiveGraphRecording(const Event *event) {
    auto entry = event->recordedSignalEntry.lock();
    return entry && (nullptr != entry->signalFrom);
}

NEO::InOrderExecEventHelper &Event::getInOrderExecEventHelper() { return inOrderExecHelper; }

uint64_t Event::getInOrderExecBaseSignalValue() const { return inOrderExecHelper.getEventData()->counterValue; }

uint32_t Event::getInOrderAllocationOffset() const { return inOrderExecHelper.getEventData()->counterOffset; }

bool Event::hasInOrderTimestampNode() const { return inOrderExecHelper.hasTimestampNodes(); }

uint64_t *Event::getInOrderCounterHostAddress() const {
    return ptrOffset(inOrderExecHelper.getBaseHostCpuAddress(), getInOrderAllocationOffset());
}

NEO::GraphicsAllocation *Event::getInOrderCounterHostAllocation() const {
    return inOrderExecHelper.isHostStorageDuplicated() ? inOrderExecHelper.getHostCounterAllocation() : inOrderExecHelper.getDeviceCounterAllocation();
}

} // namespace L0
