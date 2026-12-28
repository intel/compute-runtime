/*
 * Copyright (C) 2023-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/source/command_stream/wait_status.h"
#include "shared/source/helpers/api_specific_config.h"
#include "shared/source/helpers/timestamp_packet.h"
#include "shared/source/utilities/mockable_virtual_defaults.h"

#include "level_zero/core/source/event/event.h"

#include <atomic>
#include <memory>
#include <mutex>

namespace L0 {

template <typename TagSizeT>
class KernelEventCompletionData {
  public:
    using TimestampPacketsT = NEO::TimestampPackets<TagSizeT, NEO::TimestampPacketConstants::preferredPacketCount>;

    uint32_t getPacketsUsed() const { return packetsUsed; }
    void setPacketsUsed(uint32_t value) { packetsUsed = value; }

    void assignDataToAllTimestamps(uint32_t packetIndex, const void *source) { getTimestampPackets().assignDataToAllTimestamps(packetIndex, source); }

    uint64_t getContextStartValue(uint32_t packetIndex) { return getTimestampPackets().getContextStartValue(packetIndex); }
    uint64_t getGlobalStartValue(uint32_t packetIndex) { return getTimestampPackets().getGlobalStartValue(packetIndex); }
    uint64_t getContextEndValue(uint32_t packetIndex) { return getTimestampPackets().getContextEndValue(packetIndex); }
    uint64_t getGlobalEndValue(uint32_t packetIndex) { return getTimestampPackets().getGlobalEndValue(packetIndex); }

    void const *getContextStartAddress(uint32_t packetIndex) { return getTimestampPackets().getContextStartAddress(packetIndex); }
    void const *getContextEndAddress(uint32_t packetIndex) { return getTimestampPackets().getContextEndAddress(packetIndex); }

    bool areTimestampPacketsAllocated() const { return timestampPacketsAllocated.load(std::memory_order_acquire); }

  protected:
    TimestampPacketsT &getTimestampPackets() {
        if (!areTimestampPacketsAllocated()) {
            std::call_once(timestampPacketsAllocation, [this] {
                timestampPackets = std::make_unique<TimestampPacketsT>();
                timestampPacketsAllocated.store(true, std::memory_order_release);
            });
        }
        return *timestampPackets;
    }

    std::unique_ptr<TimestampPacketsT> timestampPackets;
    std::once_flag timestampPacketsAllocation;
    std::atomic<bool> timestampPacketsAllocated{false};
    uint32_t packetsUsed = 1;
};

template <typename TagSizeT>
struct EventImp : public Event {
    using TimestampPacketsT = typename KernelEventCompletionData<TagSizeT>::TimestampPacketsT;

    EventImp(int index, Device *device, bool tbxMode);

    ~EventImp() override {}

    ze_result_t hostSignal(bool allowCounterBased) override;

    ze_result_t hostSynchronize(uint64_t timeout) override;

    using Event::queryStatus;
    ze_result_t queryStatus(int64_t timeSinceWait, bool blockOnMiss) override;

    ze_result_t reset() override;

    ze_result_t queryKernelTimestamp(ze_kernel_timestamp_result_t *dstptr) override;
    ze_result_t queryTimestampsExp(Device *device, uint32_t *count, ze_kernel_timestamp_result_t *timestamps) override;
    ze_result_t queryKernelTimestampsExt(Device *device, uint32_t *pCount, ze_event_query_kernel_timestamps_results_ext_properties_t *pResults) override;
    ze_result_t getEventPool(ze_event_pool_handle_t *phEventPool) override;
    ze_result_t getSignalScope(ze_event_scope_flags_t *pSignalScope) override;
    ze_result_t getWaitScope(ze_event_scope_flags_t *pWaitScope) override;

    void resetDeviceCompletionData(bool resetAllPackets);
    void resetPacketsUsedCount() override;

    uint64_t getPacketAddress(Device *device) override;
    uint32_t getPacketsInUse() const override;
    void setPacketsInUse(uint32_t value) override;
    ze_result_t hostEventSetValue(State eventState) override;

    KernelEventCompletionData<TagSizeT> kernelEventCompletionData;

    const bool tbxMode = false;
    const bool isHeaplessModeEnabled = false;
    const bool isDcFlushAllowed = false;
    const bool isNonCoherentTimestampsModeEnabled = false;

    bool statusQueryAssignedCompletionData = false;

  protected:
    struct TbxDownloadState {
        bool eventAllocation = false;
        bool inOrderAllocation = false;
        bool patchPreambleAllocation = false;

        bool isComplete() const { return eventAllocation && inOrderAllocation && patchPreambleAllocation; }
    };

    ze_result_t waitForUserFence(uint64_t timeout, int64_t timeSinceWait);
    void downloadAllTbxAllocations();

    bool handlePreQueryStatusOperationsAndCheckCompletion();
    void downloadTbxAllocationsForQuery();
    bool tbxDownload(NEO::CommandStreamReceiver &csr, TbxDownloadState &state);
    void tbxDownload(NEO::Device &device, TbxDownloadState &state);
    TaskCountType getTaskCount(const NEO::CommandStreamReceiver &csr) const;
    NEO::WaitStatus tryKmdWaitForHostSynchronize(NEO::CommandStreamReceiver &csrForCacheFlush,
                                                 bool cacheFlushRequiredForHostSync,
                                                 TaskCountType &taskCountToWaitForCacheFlush,
                                                 bool &taskCountWaitedForCacheFlush,
                                                 uint64_t timeoutNanoseconds);
    NEO::WaitStatus tryUserFenceWaitForHostSynchronize(int64_t timeSinceWait);

    ze_result_t calculateProfilingData();
    ze_result_t queryStatusEventPackets(int64_t timeSinceWait, bool blockOnMiss);
    ze_result_t queryCounterBasedEventStatus(int64_t timeSinceWait, bool blockOnMiss);
    ze_result_t queryCounterBasedEventWithProfilingStatus(int64_t timeSinceWait, bool blockOnMiss);
    bool pollHostPartitionCounters(const uint64_t *hostAddress, uint64_t waitValue, int64_t timeSinceWait, bool blockOnMiss) const;
    template <typename PredicateT>
    bool allTimestampNodes(PredicateT &&predicate) const;
    void handleSuccessfulHostSynchronization();
    MOCKABLE_VIRTUAL ze_result_t hostEventSetValueTimestamps(State eventState);
    void clearTimestampTagData(uint32_t partitionCount, NEO::TagNodeBase *newNode) override;
    void assignAggregatedEventCompletionData();
    MOCKABLE_VIRTUAL void assignKernelEventCompletionData(void *address);
    void setRemainingPackets(TagSizeT eventVal, uint64_t nextPacketGpuVa, void *nextPacketAddress, uint32_t packetsAlreadySet);
    void getSynchronizedKernelTimestamps(ze_synchronized_timestamp_result_ext_t *pSynchronizedTimestampsBuffer,
                                         const uint32_t count, const ze_kernel_timestamp_result_t *pKernelTimestampsBuffer);
    void copyDataToEventAlloc(void *dstHostAddr, uint64_t dstGpuVa, size_t copySize, const void *copyData);
    void copyTbxData(uint64_t dstGpuVa, size_t copySize);
    bool isTimestampPopulated() const { return (contextEndTS != Event::STATE_CLEARED || globalEndTS != Event::STATE_CLEARED); }
    void refreshTimestampCompletionData();
    void synchronizeTimestampCompletionWithTimeout();
    bool isCacheFlushRequiredForHostSync() const;
    TaskCountType flushTagUpdateForHostSync(NEO::CommandStreamReceiver &csrForCacheFlush) const;
    bool isGpuHangDetectedOnSignalingContexts(const NEO::CommandStreamReceiver &csrForCacheFlush) const;
    bool isPatchPreambleCounterCompleted(int64_t timeSinceWait, bool blockOnMiss) override;
};

} // namespace L0
