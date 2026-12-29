/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/source/command_stream/task_count_helper.h"
#include "shared/source/helpers/common_types.h"
#include "shared/source/helpers/completion_stamp.h"
#include "shared/source/helpers/in_order_cmd_helpers.h"
#include "shared/source/helpers/ptr_math.h"
#include "shared/source/helpers/timestamp_packet_constants.h"
#include "shared/source/helpers/timestamp_packet_container.h"
#include "shared/source/memory_manager/multi_graphics_allocation.h"
#include "shared/source/utilities/mockable_virtual_defaults.h"
#include "shared/source/utilities/pool_allocators.h"
#include "shared/source/utilities/shared_pool_allocation.h"

#include "level_zero/core/source/helpers/api_handle_helper.h"

#include <algorithm>
#include <atomic>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

struct _ze_event_handle_t : BaseHandle {};
static_assert(IsCompliantWithDdiHandlesExt<_ze_event_handle_t>);

struct _ze_event_pool_handle_t : BaseHandle {};
static_assert(IsCompliantWithDdiHandlesExt<_ze_event_pool_handle_t>);

namespace NEO {
class AssertHandler;
class CommandStreamReceiver;
class Device;
class GraphicsAllocation;
class HostWaitTimer;
class KmdWaiter;
class MultiGraphicsAllocation;
struct RootDeviceEnvironment;
class InOrderExecInfo;
class TagNodeBase;
struct TimeStampData;
enum class WaitStatus;
template <typename TSize, uint32_t packetCount>
class TimestampPackets;
} // namespace NEO

namespace L0 {
typedef uint64_t FlushStamp;
struct EventPool;
struct MetricCollectorEventNotify;
struct Context;
struct CommandQueue;
class DriverHandle;
struct Device;
struct Kernel;
struct CommandList;
struct GraphInternalEventEntry;

// Sole wire format for event-pool IPC: getIpcHandle always writes it, openEventPoolIpcHandle always
// parses it. reservedHandleData[32] is an opaque OS fallback handle tried if the primary fd/NT
// import fails (mirrors IpcOpaqueMemoryData). Fields are ordered largest-to-smallest so each lands
// naturally aligned under #pragma pack(1) - a misaligned reference (e.g. gtest EXPECT_EQ binding
// processId) is UB and trips UBSan.
#pragma pack(1)
struct IpcOpaqueEventPoolData {
    union {
        int fd;
        uint64_t nt;
        uint64_t val; // Generic value
    } handle = {};
    union {
        int fd;
        uint64_t nt;
        uint64_t val; // Generic value
    } opaqueHandle = {};
    uint32_t numEvents = 0;
    unsigned int processId = 0;
    uint8_t maxEventPackets = 0; // max is EventPacketsCount::maxKernelSplit (3)
    uint8_t numDevices = 0;
    bool isDeviceEventPoolAllocation : 1 = false;
    bool isHostVisibleEventPoolAllocation : 1 = false;
    bool isImplicitScalingCapable : 1 = false;
    bool isEventPoolKernelMappedTsFlagSet : 1 = false;
    bool isEventPoolTsFlagSet : 1 = false;
    IpcHandleType type = IpcHandleType::maxHandle;
    uint8_t reservedHandleData[32] = {0}; // opaque OS-specific fallback handle, mirrors IpcOpaqueMemoryData
};
#pragma pack()
static_assert(sizeof(IpcOpaqueEventPoolData) <= ZE_MAX_IPC_HANDLE_SIZE, "IpcOpaqueEventPoolData is bigger than ZE_MAX_IPC_HANDLE_SIZE");

// communicationAllocHandle (2-way) and oneWayAllocCounterHandle (1-way) are mutually exclusive, so
// they are unioned to make room for reservedHandleData[32] - an opaque OS fallback handle tried if
// the primary fd/NT import fails (mirrors IpcOpaqueMemoryData). Fields are largest-to-smallest for
// natural alignment under #pragma pack(1) - see IpcOpaqueEventPoolData above.
#pragma pack(1)
struct IpcCounterBasedEventData {
    union {
        uint64_t oneWayAllocCounterHandle;
        uint64_t communicationAllocHandle;
    };
    uint64_t oneWayCounterValue = 0;
    uint32_t allocOffset = 0;
    uint32_t processId = 0;
    uint8_t oneWayPartitionCount = 0;     // max is device/tile partition count
    uint8_t counterBasedFlags = 0;        // values are ZEX_COUNTER_BASED_EVENT_FLAG_* bits 0-6
    uint8_t signalScopeFlags = 0;         // values are ZE_EVENT_SCOPE_FLAG_* bits 0-2
    uint8_t waitScopeFlags = 0;           // values are ZE_EVENT_SCOPE_FLAG_* bits 0-2
    uint8_t reservedHandleData[32] = {0}; // opaque OS-specific fallback handle, mirrors IpcOpaqueMemoryData
};
#pragma pack()
static_assert(sizeof(IpcCounterBasedEventData) <= ZE_MAX_IPC_HANDLE_SIZE, "IpcCounterBasedEventData is bigger than ZE_MAX_IPC_HANDLE_SIZE");

struct ImportedCbAllocationsForIpc {
    NEO::GraphicsAllocation *deviceAlloc = nullptr;
    NEO::GraphicsAllocation *hostAlloc = nullptr;
    ze_result_t result = ZE_RESULT_SUCCESS;
};

struct EventDescriptor {
    NEO::MultiGraphicsAllocation *eventPoolAllocation = nullptr;
    const void *extensions = nullptr;
    size_t offsetInSharedAlloc = 0;
    uint32_t totalEventSize = 0;
    uint32_t maxPacketsCount = 0;
    uint32_t counterBasedFlags = 0;
    uint32_t index = 0;
    uint32_t signalScope = 0;
    uint32_t waitScope = 0;
    bool timestampPool = false;
    bool kernelMappedTsPoolFlag = false;
    bool importedIpcPool = false;
    bool ipcPool = false;
    bool externalEvent = false;
    bool hostVisibleEventPoolAllocation = false;
};

class KernelEventCompletionData {
  public:
    using TimestampPacketsT = NEO::TimestampPackets<uint64_t, NEO::TimestampPacketConstants::preferredPacketCount>;

    KernelEventCompletionData();
    ~KernelEventCompletionData();

    uint32_t getPacketsUsed() const { return packetsUsed; }
    void setPacketsUsed(uint32_t value) { packetsUsed = value; }

    void assignDataToAllTimestamps(uint32_t packetIndex, const void *source, size_t timestampTagSize);

    uint64_t getContextStartValue(uint32_t packetIndex);
    uint64_t getGlobalStartValue(uint32_t packetIndex);
    uint64_t getContextEndValue(uint32_t packetIndex);
    uint64_t getGlobalEndValue(uint32_t packetIndex);

    const uint64_t *getContextStartAddress(uint32_t packetIndex);
    const uint64_t *getContextEndAddress(uint32_t packetIndex);

    bool areTimestampPacketsAllocated() const { return timestampPacketsAllocated.load(std::memory_order_acquire); }

  protected:
    TimestampPacketsT &getTimestampPackets();

    std::unique_ptr<TimestampPacketsT> timestampPackets;
    std::once_flag timestampPacketsAllocation;
    std::atomic<bool> timestampPacketsAllocated{false};
    uint32_t packetsUsed = 1;
};

struct Event : _ze_event_handle_t {
    Event(int index, Device *device, bool tbxMode, size_t timestampTagSize);
    virtual ~Event() = default;
    virtual ze_result_t destroy();
    MOCKABLE_VIRTUAL ze_result_t hostSignal(bool allowCounterBased);
    MOCKABLE_VIRTUAL ze_result_t hostSynchronize(uint64_t timeout);
    MOCKABLE_VIRTUAL ze_result_t queryStatus(int64_t timeSinceWait, bool blockOnMiss);
    ze_result_t queryStatus(int64_t timeSinceWait) { return queryStatus(timeSinceWait, false); }
    MOCKABLE_VIRTUAL ze_result_t reset();
    MOCKABLE_VIRTUAL ze_result_t queryKernelTimestamp(ze_kernel_timestamp_result_t *dstptr);
    MOCKABLE_VIRTUAL ze_result_t queryTimestampsExp(Device *device, uint32_t *count, ze_kernel_timestamp_result_t *timestamps);
    MOCKABLE_VIRTUAL ze_result_t queryKernelTimestampsExt(Device *device, uint32_t *pCount, ze_event_query_kernel_timestamps_results_ext_properties_t *pResults);
    MOCKABLE_VIRTUAL ze_result_t getEventPool(ze_event_pool_handle_t *phEventPool);
    MOCKABLE_VIRTUAL ze_result_t getSignalScope(ze_event_scope_flags_t *pSignalScope);
    MOCKABLE_VIRTUAL ze_result_t getWaitScope(ze_event_scope_flags_t *pWaitScope);

    enum State : uint32_t {
        STATE_SIGNALED = 2u,
        HOST_CACHING_DISABLED_PERMANENT = std::numeric_limits<uint32_t>::max() - 2,
        HOST_CACHING_DISABLED = std::numeric_limits<uint32_t>::max() - 1,
        STATE_CLEARED = std::numeric_limits<uint32_t>::max(),
        STATE_INITIAL = STATE_CLEARED
    };

    enum class CounterBasedMode : uint32_t {
        // For default flow (API)
        initiallyDisabled,
        explicitlyEnabled,
        // For internal conversion (Immediate CL)
        implicitlyEnabled,
        implicitlyDisabled
    };

    static Event *create(EventPool *eventPool, const ze_event_desc_t *desc, Device *device, size_t timestampTagSize, ze_result_t &result);
    static Event *create(const EventDescriptor &eventDescriptor, Device *device, size_t timestampTagSize, ze_result_t &result);

    template <typename TagSizeT>
    static Event *create(EventPool *eventPool, const ze_event_desc_t *desc, Device *device, ze_result_t &result) {
        return create(eventPool, desc, device, sizeof(TagSizeT), result);
    }

    template <typename TagSizeT>
    static Event *create(const EventDescriptor &eventDescriptor, Device *device, ze_result_t &result) {
        return create(eventDescriptor, device, sizeof(TagSizeT), result);
    }

    static ze_result_t counterBasedCreate(ze_context_handle_t hContext, ze_device_handle_t hDevice, const ze_event_counter_based_desc_t *desc, ze_event_handle_t *phEvent);
    static ze_result_t counterBasedGetDeviceAddress(ze_event_handle_t event, uint64_t *completionValue, uint64_t *address);
    static ze_result_t counterBasedGetIncrementValue(ze_device_handle_t hDevice, uint32_t *incrementValue);
    static ze_result_t counterBasedGetMaxValue(ze_device_handle_t hDevice, uint64_t *maxValue);

    static Event *fromHandle(ze_event_handle_t handle) { return static_cast<Event *>(handle); }

    static ze_result_t counterBasedGetIpcHandle(ze_event_handle_t hEvent, ze_ipc_event_counter_based_handle_t *phIpc);

    static ze_result_t counterBasedOpenIpcHandle(ze_context_handle_t hContext, ze_ipc_event_counter_based_handle_t hIpc, ze_event_handle_t *phEvent);

    static ze_result_t openCounterBasedIpcHandle(const IpcCounterBasedEventData &ipcData, ze_event_handle_t *eventHandle,
                                                 DriverHandle *driver, Context *context, uint32_t numDevices, ze_device_handle_t *deviceHandles);

    ze_result_t getCounterBasedIpcHandle(IpcCounterBasedEventData &ipcData);

    static ImportedCbAllocationsForIpc importCbAllocationsForIpcFor2WaySharing(Device &device, const NEO::InOrderExecEventData &importedInOrderExecEventData, bool allowEventWithoutAssignedData);

    inline ze_event_handle_t toHandle() { return this; }

    MOCKABLE_VIRTUAL NEO::GraphicsAllocation *getAllocation(Device *device) const;

    void setEventPool(EventPool *eventPool) { this->eventPool = eventPool; }
    EventPool *peekEventPool() { return this->eventPool; }

    MOCKABLE_VIRTUAL uint64_t getGpuAddress(Device *device) const;
    MOCKABLE_VIRTUAL uint32_t getPacketsInUse() const;
    MOCKABLE_VIRTUAL uint64_t getPacketAddress(Device *device);
    MOCKABLE_VIRTUAL void resetPackets(bool resetAllPackets);
    MOCKABLE_VIRTUAL void resetPacketsUsedCount();
    void *getHostAddress() const;
    MOCKABLE_VIRTUAL void setPacketsInUse(uint32_t value);
    MOCKABLE_VIRTUAL void setGpuStartTimestamp();
    MOCKABLE_VIRTUAL void setGpuEndTimestamp();
    size_t getCompletionFieldOffset() const {
        return this->isEventTimestampFlagSet() ? this->getContextEndOffset() : 0;
    }
    uint64_t getCompletionFieldGpuAddress(Device *device) const {
        return this->getGpuAddress(device) + getCompletionFieldOffset();
    }
    void *getCompletionFieldHostAddress() const;
    size_t getContextStartOffset() const {
        return contextStartOffset;
    }
    size_t getContextEndOffset() const {
        return contextEndOffset;
    }
    size_t getGlobalStartOffset() const {
        return globalStartOffset;
    }
    size_t getGlobalEndOffset() const {
        return globalEndOffset;
    }
    size_t getSinglePacketSize() const {
        return singlePacketSize;
    }
    void setSinglePacketSize(size_t size) {
        singlePacketSize = size;
    }
    size_t getTimestampSizeInDw() const {
        return timestampSizeInDw;
    }
    size_t getTimestampTagSize() const {
        return timestampSizeInDw * sizeof(uint32_t);
    }
    void setEventTimestampFlag(bool timestampFlag) {
        isTimestampEvent = timestampFlag;
    }
    bool isEventTimestampFlagSet() const {
        return isTimestampEvent;
    }

    void setCsr(NEO::CommandStreamReceiver *csr, bool clearPreviousCsrs) {
        if (clearPreviousCsrs) {
            this->csrs.clear();
            this->csrs.resize(1);
        }
        this->csrs[0] = csr;
    }
    void appendAdditionalCsr(NEO::CommandStreamReceiver *additionalCsr) {
        if (std::find(this->csrs.begin(), this->csrs.end(), additionalCsr) == this->csrs.end()) {
            this->csrs.push_back(additionalCsr);
        }
    }
    void setCleanupTaskCount(NEO::CommandStreamReceiver *csr, TaskCountType taskCount) {
        this->cleanupCsr = csr;
        this->cleanupTaskCount = taskCount;
    }
    bool getCleanupTaskCount(NEO::CommandStreamReceiver *csr, TaskCountType &taskCount) const {
        if (csr == this->cleanupCsr) {
            taskCount = this->cleanupTaskCount;
            return true;
        }
        return false;
    }
    void setSignalFlushStamp(NEO::FlushStamp flushStamp) { this->signalFlushStamp = flushStamp; }
    bool getSignalFlushStamp(NEO::CommandStreamReceiver *csr, NEO::FlushStamp &flushStamp) const {
        flushStamp = this->signalFlushStamp;
        return (csr == this->cleanupCsr) && (flushStamp != 0);
    }
    void setSignalCompletesPriorWork(bool signalCompletesPriorWork) { this->signalCompletesPriorWork = signalCompletesPriorWork; }
    void clearCleanupTaskCounts() {
        this->cleanupCsr = nullptr;
        this->cleanupTaskCount = 0;
        this->signalFlushStamp = 0;
        this->signalCompletesPriorWork = false;
    }
    void setCsrForCacheFlush(NEO::CommandStreamReceiver *csr) {
        this->csrForCacheFlush = csr;
    }
    void setSignalerPreviousContexts(const std::vector<std::pair<NEO::CommandStreamReceiver *, TaskCountType>> &previousContexts) {
        this->signalerPreviousContexts = previousContexts;
    }
    NEO::CommandStreamReceiver *getCsrForCacheFlush() const {
        return this->csrForCacheFlush;
    }
    NEO::CommandStreamReceiver *getCsrForCrossCsrCacheFlushWait(const NEO::CommandStreamReceiver *waitingCsr, TaskCountType &signalTaskCount) const {
        if (!this->cacheFlushDeferredToHostSync || (this->csrForCacheFlush == nullptr) || (this->csrForCacheFlush == waitingCsr) ||
            !this->getCleanupTaskCount(this->csrForCacheFlush, signalTaskCount)) {
            return nullptr;
        }
        return this->csrForCacheFlush;
    }

    void resetCompletionStatus() {
        if (this->isCompleted.load() != HOST_CACHING_DISABLED_PERMANENT) {
            this->isCompleted.store(STATE_CLEARED);
        }
    }

    void disableHostCaching(bool disableFromRegularList) {
        this->isCompleted.store(disableFromRegularList ? HOST_CACHING_DISABLED_PERMANENT : HOST_CACHING_DISABLED);
    }

    void setIsCompleted();

    bool isAlreadyCompleted() {
        return this->isCompleted == STATE_SIGNALED;
    }

    uint32_t getMaxPacketsCount() const {
        return maxPacketCount;
    }
    void setKernelForPrintf(std::weak_ptr<Kernel> inputKernelWeakPtr) {
        kernelWithPrintf = inputKernelWeakPtr;
    }
    std::weak_ptr<Kernel> getKernelForPrintf() {
        return kernelWithPrintf;
    }
    void resetKernelForPrintf() {
        kernelWithPrintf.reset();
    }
    void setKernelWithPrintfDeviceMutex(std::mutex *mutexPtr) {
        kernelWithPrintfDeviceMutex = mutexPtr;
    }
    std::mutex *getKernelWithPrintfDeviceMutex() {
        return kernelWithPrintfDeviceMutex;
    }
    void resetKernelWithPrintfDeviceMutex() {
        kernelWithPrintfDeviceMutex = nullptr;
    }

    bool isSignalScope() const {
        return !!signalScope;
    }
    bool isSignalScope(ze_event_scope_flags_t flag) const {
        return !!(signalScope & flag);
    }
    bool isWaitScope() const {
        return !!waitScope;
    }
    bool isWaitScope(ze_event_scope_flags_t flag) const {
        return !!(waitScope & flag);
    }
    void setMetricNotification(MetricCollectorEventNotify *metricNotification) {
        this->metricNotification = metricNotification;
    }
    void updateInOrderExecState(std::shared_ptr<NEO::InOrderExecInfo> &newInOrderExecInfo, uint64_t signalValue, uint32_t allocationOffset, uint32_t hostCounterSlot);
    void updateInOrdeState(NEO::InOrderExecEventHelper &input);
    bool isCounterBased() const { return ((counterBasedMode == CounterBasedMode::explicitlyEnabled) || (counterBasedMode == CounterBasedMode::implicitlyEnabled)); }
    bool isCounterBasedExplicitlyEnabled() const { return (counterBasedMode == CounterBasedMode::explicitlyEnabled); }
    bool isFlushRequiredForSignal() const { return !isCounterBased() && isSignalScope() && !cacheFlushDeferredToHostSync; }
    void enableCounterBasedMode(bool apiRequest, uint32_t flags);
    void disableImplicitCounterBasedMode();
    uint64_t getInOrderExecBaseSignalValue() const;
    uint32_t getInOrderAllocationOffset() const;
    uint64_t getInOrderIncrementValue(uint32_t partitionCount) const;
    void setLatestUsedCmdQueue(CommandQueue *newCmdQ);
    NEO::TimeStampData *peekReferenceTs() {
        return static_cast<NEO::TimeStampData *>(ptrOffset(getHostAddress(), getMaxPacketsCount() * getSinglePacketSize()));
    }
    void setReferenceTs(uint64_t currentCpuTimeStamp);
    const CommandQueue *getLatestUsedCmdQueue() const { return latestUsedCmdQueue; }
    bool hasKernelMappedTsCapability = false;
    NEO::InOrderExecEventHelper &getInOrderExecEventHelper();
    void enableKmdWaitMode() { kmdWaitMode = true; }
    void enableInterruptMode() { interruptMode = true; }
    bool isKmdWaitModeEnabled() const { return kmdWaitMode; }
    bool isInterruptModeEnabled() const { return interruptMode; }
    void setSignalWithUserInterrupt(bool value) { signalWithUserInterrupt = value; }
    bool isSignalWithUserInterrupt() const { return signalWithUserInterrupt; }
    void setLinuxUserFenceKmdWaitEnabled(bool value) { linuxUserFenceKmdWaitEnabled = value; }
    bool isLinuxUserFenceKmdWaitEnabled() const { return linuxUserFenceKmdWaitEnabled; }
    void setWindowsDiscreteKmdWaitEnabled(bool value) { windowsDiscreteKmdWaitEnabled = value; }
    bool isWindowsDiscreteKmdWaitEnabled() const { return windowsDiscreteKmdWaitEnabled; }
    void unsetInOrderExecInfo();
    uint32_t getCounterBasedFlags() const { return counterBasedFlags; }

    uint32_t getPacketsToWait() const {
        return getMaxPacketsCount();
    }

    void setExternalInterruptId(uint32_t interruptId) { externalInterruptId = interruptId; }

    void resetInOrderTimestampNode(NEO::TagNodeBase *newNode, uint32_t partitionCount);
    void resetAdditionalTimestampNode(NEO::TagNodeBase *newNode, uint32_t partitionCount, bool resetAggregatedEvent);

    bool hasInOrderTimestampNode() const;

    bool isIpcImported() const { return isFromIpcPool; }
    void refreshImported2WayIpcCbData();

    MOCKABLE_VIRTUAL ze_result_t hostEventSetValue(State eventState);
    void resetDeviceCompletionData(bool resetAllPackets);

    size_t getOffsetInSharedAlloc() const { return offsetInSharedAlloc; }
    void setReportEmptyCbEventAsReady(bool reportEmptyCbEventAsReady) { this->reportEmptyCbEventAsReady = reportEmptyCbEventAsReady; }

    static bool isAggregatedEvent(const Event *event) { return (event && event->getInOrderIncrementValue(1) > 0); }

    MOCKABLE_VIRTUAL CommandList *getRecordedSignalFrom() const;

    void setRecordedSignalEntry(std::weak_ptr<const GraphInternalEventEntry> entry) {
        this->recordedSignalEntry = std::move(entry);
    }

    void setCbEventWithProfiling(bool value) {
        this->cbEventWithProfiling = value;
    }

    bool isCbEventWithProfiling() const {
        return this->cbEventWithProfiling;
    }

    bool isExternalEvent() const {
        return this->externalEvent;
    }

    Device *getDevice() const {
        return this->device;
    }

    void setDualCopyOffload(bool value) {
        this->isDualCopyOffloadEvent = value;
    }

    void setCacheFlushDeferredToHostSync(bool value) {
        this->cacheFlushDeferredToHostSync = value;
    }
    bool isCacheFlushDeferredToHostSync() const {
        return this->cacheFlushDeferredToHostSync;
    }

    ze_result_t getCounterBasedFlags(ze_event_counter_based_flags_t *pFlags) const;

    void setPerfCounterNode(NEO::TagNodeBase *node) { this->perfCounterNode = node; }
    NEO::TagNodeBase *getPerfCounterNode() const { return this->perfCounterNode; }

    bool isActiveExternalCbEvent() const {
        return inOrderExecHelper.getPatchPreambleCounter() > 0;
    }

    bool isExternalForCurrentSignal() const {
        return isExternalEvent() || getApiRequiredGraphExternalEvent();
    }

    bool isCapturedGraphInternalEvent() const {
        return (nullptr != getRecordedSignalFrom()) &&
               isCounterBased() && (false == isExternalForCurrentSignal());
    }

    bool isGraphInternalEvent() const {
        return (isCapturedGraphInternalEvent() && (false == wasGraphExternalSignalRecorded())) ||
               getIsSignalledAsGraphInternalEvent();
    }

    MOCKABLE_VIRTUAL bool isPatchPreambleCounterCompleted(int64_t timeSinceWait, bool blockOnMiss);

    static bool isBeingUsedInActiveGraphRecording(const Event *event);

    bool getIsSignalledAsGraphInternalEvent() const {
        return isSignalledAsGraphInternalEvent;
    }

    bool getApiRequiredGraphExternalEvent() const {
        return apiRequiredGraphExternalEvent;
    }

    void setApiRequiredGraphExternalEvent(bool value) {
        apiRequiredGraphExternalEvent = value;
    }

    bool wasGraphExternalSignalRecorded() const {
        return graphExternalSignalRecorded;
    }

    void setGraphExternalSignalRecorded() {
        graphExternalSignalRecorded = true;
    }

    void setIsSignalledAsGraphInternalEvent(bool signalledFromGraph) {
        isSignalledAsGraphInternalEvent = signalledFromGraph &&
                                          isCounterBasedExplicitlyEnabled() &&
                                          !(isExternalForCurrentSignal() || wasGraphExternalSignalRecorded()) &&
                                          !isAggregatedEvent(this);
    }

    KernelEventCompletionData kernelEventCompletionData;

    const bool tbxMode = false;
    const bool isHeaplessModeEnabled = false;
    const bool isDcFlushAllowed = false;
    const bool isNonCoherentTimestampsModeEnabled = false;

    bool statusQueryAssignedCompletionData = false;

  protected:
    Event(int index, Device *device) : device(device), index(index) {}

    ze_result_t enableExtensions(const EventDescriptor &eventDescriptor);
    NEO::GraphicsAllocation *getExternalCounterAllocationFromAddress(uint64_t *address) const;
    ze_result_t exportCbAllocationsFor2WayIpcSharing(bool allowEventWithoutAssignedData);
    bool isCbIpcCommunicationUpdateNeeded(uint64_t newCounterDeviceGpuVa, uint64_t newCounterHostGpuVa) const;
    void unregisterExportedIpcHandles();
    void registerExportedIpcHandle(Context &context, NEO::GraphicsAllocation &allocation, uint64_t handle);
    MOCKABLE_VIRTUAL uint64_t getCompletionTimeout() const { return completionTimeoutMs; }

    void unsetCmdQueue();
    MOCKABLE_VIRTUAL void clearTimestampTagData(uint32_t partitionCount, NEO::TagNodeBase *newNode);
    void clearTimestampTagDataIfRequired(uint32_t partitionCount, NEO::TagNodeBase *node);
    bool isPatchPreambleReady(int64_t timeSinceWait, bool blockOnMiss) {
        return !isActiveExternalCbEvent() || isPatchPreambleCounterCompleted(timeSinceWait, blockOnMiss);
    }
    uint64_t *getInOrderCounterHostAddress() const;
    NEO::GraphicsAllocation *getInOrderCounterHostAllocation() const;

    struct TbxDownloadState {
        bool eventAllocation = false;
        bool inOrderAllocation = false;
        bool patchPreambleAllocation = false;

        bool isComplete() const { return eventAllocation && inOrderAllocation && patchPreambleAllocation; }
    };

    struct HostSyncCacheFlush {
        NEO::CommandStreamReceiver *csr = nullptr;
        TaskCountType taskCountToWait = 0;
        bool required = false;
        bool secondaryContextsSupported = false;
        bool taskCountWaited = false;
    };

    struct HostSyncKmdWaits {
        std::unique_ptr<NEO::KmdWaiter> kmdWaiter;
        NEO::FlushStamp signalFlushStamp = 0;
        uint64_t monitoredFenceTimeoutNs = 0;
        int64_t initialPollUs = 0;
        bool interruptFence = false;
        bool taskCount = false;
        bool userFence = false;
        bool monitoredFence = false;
    };

    enum class HostSyncKmdWaitResult {
        notWaited,
        retry,
        gpuHang
    };

    ze_result_t waitForUserFence(uint64_t timeout, int64_t timeSinceWait);
    void downloadAllTbxAllocations();

    bool handlePreQueryStatusOperationsAndCheckCompletion();
    void downloadTbxAllocationsForQuery();
    bool tbxDownload(NEO::CommandStreamReceiver &csr, TbxDownloadState &state);
    void tbxDownload(NEO::Device &device, TbxDownloadState &state);
    TaskCountType getTaskCount(const NEO::CommandStreamReceiver &csr) const;
    HostSyncCacheFlush getHostSyncCacheFlush();
    HostSyncKmdWaits getHostSyncKmdWaits(const HostSyncCacheFlush &cacheFlush, uint64_t timeout);
    ze_result_t queryStatusForHostSynchronize(const NEO::HostWaitTimer &waitTimer, bool interruptFenceWait);
    ze_result_t completeHostSynchronize(HostSyncCacheFlush &cacheFlush, uint64_t timeout, NEO::AssertHandler *assertHandler);
    HostSyncKmdWaitResult tryKmdWaitsForHostSynchronize(HostSyncKmdWaits &kmdWaits, HostSyncCacheFlush &cacheFlush, const NEO::HostWaitTimer &waitTimer);
    NEO::WaitStatus tryKmdWaitForHostSynchronize(HostSyncCacheFlush &cacheFlush, uint64_t timeoutNanoseconds);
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
    void assignAggregatedEventCompletionData();
    MOCKABLE_VIRTUAL void assignKernelEventCompletionData(void *address);
    void setRemainingPackets(uint64_t eventVal, uint64_t nextPacketGpuVa, void *nextPacketAddress, uint32_t packetsAlreadySet);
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

    static const uint64_t completionTimeoutMs;

    EventPool *eventPool = nullptr;
    std::weak_ptr<const GraphInternalEventEntry> recordedSignalEntry;

    uint64_t timestampRefreshIntervalInNanoSec = 0;

    uint64_t globalStartTS = 1;
    uint64_t globalEndTS = 1;
    uint64_t contextStartTS = 1;
    uint64_t contextEndTS = 1;

    size_t contextStartOffset = 0u;
    size_t contextEndOffset = 0u;
    size_t globalStartOffset = 0u;
    size_t globalEndOffset = 0u;
    size_t timestampSizeInDw = 0u;
    size_t singlePacketSize = 0u;
    size_t eventPoolOffset = 0u;
    size_t offsetInSharedAlloc = 0u;

    size_t cpuStartTimestamp = 0u;
    size_t gpuStartTimestamp = 0u;
    size_t gpuEndTimestamp = 0u;

    // Metric instance associated with the event.
    MetricCollectorEventNotify *metricNotification = nullptr;
    NEO::TagNodeBase *perfCounterNode = nullptr;
    NEO::MultiGraphicsAllocation *eventPoolAllocation = nullptr;
    StackVec<NEO::CommandStreamReceiver *, 1> csrs;
    // Per-signaling-CSR task count of the operation that signaled this event, captured at signal
    // time. Used to clean the CSR's temporary allocation list up to this event's own completion
    // rather than a live (and possibly stale) tag read. See handleSuccessfulHostSynchronization.
    NEO::CommandStreamReceiver *cleanupCsr = nullptr;
    TaskCountType cleanupTaskCount = 0;
    bool signalCompletesPriorWork = false;
    NEO::FlushStamp signalFlushStamp = 0;
    NEO::CommandStreamReceiver *csrForCacheFlush = nullptr;
    std::vector<std::pair<NEO::CommandStreamReceiver *, TaskCountType>> signalerPreviousContexts;
    StackVec<uint64_t, 3> exportedIpcServerHandles;
    void *hostAddressFromPool = nullptr;
    Device *device = nullptr;
    std::weak_ptr<Kernel> kernelWithPrintf = std::weak_ptr<Kernel>{};
    std::mutex *kernelWithPrintfDeviceMutex = nullptr;
    NEO::InOrderExecEventHelper inOrderExecHelper;
    std::atomic<CommandQueue *> latestUsedCmdQueue = nullptr;

    uint32_t maxPacketCount = 0;
    uint32_t totalEventSize = 0;
    uint32_t counterBasedFlags = 0;
    uint32_t externalInterruptId = NEO::InterruptId::notUsed;

    CounterBasedMode counterBasedMode = CounterBasedMode::initiallyDisabled;

    ze_event_scope_flags_t signalScope = 0u;
    ze_event_scope_flags_t waitScope = 0u;

    int index = 0;

    std::atomic<State> isCompleted{STATE_INITIAL};

    bool isTimestampEvent = false;
    bool isFromIpcPool = false;
    bool kmdWaitMode = false;
    bool interruptMode = false;
    bool signalWithUserInterrupt = false;
    bool linuxUserFenceKmdWaitEnabled = false;
    bool windowsDiscreteKmdWaitEnabled = false;
    bool isSharableCounterBased = false;
    bool reportEmptyCbEventAsReady = true;
    bool cbEventWithProfiling = false;
    bool externalEvent = false;
    bool isDualCopyOffloadEvent = false;
    bool cacheFlushDeferredToHostSync = false;
    bool isSignalledAsGraphInternalEvent = false;
    bool apiRequiredGraphExternalEvent = false;
    bool graphExternalSignalRecorded = false;
};

struct EventPool : _ze_event_pool_handle_t {
    static EventPool *create(DriverHandle *driver, Context *context, uint32_t numDevices, ze_device_handle_t *deviceHandles, const ze_event_pool_desc_t *desc, ze_result_t &result);
    static ze_result_t openEventPoolIpcHandle(const ze_ipc_event_pool_handle_t &ipcEventPoolHandle, ze_event_pool_handle_t *eventPoolHandle,
                                              DriverHandle *driver, Context *context, uint32_t numDevices, ze_device_handle_t *deviceHandles);
    EventPool(const ze_event_pool_desc_t *desc) : EventPool(desc->count) {
        setupDescriptorFlags(desc);
    }
    virtual ~EventPool();
    MOCKABLE_VIRTUAL ze_result_t destroy();
    MOCKABLE_VIRTUAL ze_result_t getIpcHandle(ze_ipc_event_pool_handle_t *ipcHandle);
    MOCKABLE_VIRTUAL ze_result_t closeIpcHandle();
    MOCKABLE_VIRTUAL ze_result_t createEvent(const ze_event_desc_t *desc, ze_event_handle_t *eventHandle);
    ze_result_t getContextHandle(ze_context_handle_t *phContext);
    ze_result_t getFlags(ze_event_pool_flags_t *pFlags);

    static EventPool *fromHandle(ze_event_pool_handle_t handle) {
        return static_cast<EventPool *>(handle);
    }

    inline ze_event_pool_handle_t toHandle() { return this; }

    MOCKABLE_VIRTUAL NEO::MultiGraphicsAllocation &getAllocation() { return *eventPoolAllocations; }
    std::unique_ptr<NEO::SharedPoolAllocation> &getSharedTimestampAllocation() {
        return sharedTimestampAllocation;
    }

    uint32_t getEventSize() const { return eventSize; }
    void setEventSize(uint32_t size) { eventSize = size; }
    void setEventAlignment(uint32_t alignment) { eventAlignment = alignment; }
    size_t getNumEvents() const { return numEvents; }
    uint32_t getEventMaxPackets() const { return eventPackets; }
    size_t getEventPoolSize() const { return eventPoolSize; }

    bool isEventPoolTimestampFlagSet() const;

    bool isEventPoolDeviceAllocationFlagSet() const {
        return !(this->eventPoolFlags & ZE_EVENT_POOL_FLAG_HOST_VISIBLE);
    }

    bool isEventPoolKernelMappedTsFlagSet() const {
        return !!(this->eventPoolFlags & ZE_EVENT_POOL_FLAG_KERNEL_MAPPED_TIMESTAMP);
    }

    ze_result_t initialize(DriverHandle *driver, Context *context, uint32_t numDevices, ze_device_handle_t *deviceHandles);

    void initializeSizeParameters(uint32_t numDevices, ze_device_handle_t *deviceHandles, DriverHandle &driver, const NEO::RootDeviceEnvironment &rootDeviceEnvironment);

    Device *getDevice() const { return devices[0]; }

    bool getImportedIpcPool() const {
        return isImportedIpcPool;
    }

    bool isImplicitScalingCapableFlagSet() const {
        return isImplicitScalingCapable;
    }

    uint32_t getCounterBasedFlags() const { return counterBasedFlags; }
    bool isIpcPoolFlagSet() const { return isIpcPoolFlag; }

  protected:
    EventPool() = default;
    EventPool(size_t numEvents) : numEvents(numEvents) {}
    void setupDescriptorFlags(const ze_event_pool_desc_t *desc);
    NEO::AllocationType getAllocationType() const;

    std::vector<Device *> devices;

    std::unique_ptr<NEO::MultiGraphicsAllocation> eventPoolAllocations;
    std::unique_ptr<NEO::SharedPoolAllocation> sharedTimestampAllocation;

    void *eventPoolPtr = nullptr;
    Context *context = nullptr;

    size_t numEvents = 1;
    size_t eventPoolSize = 0;

    uint32_t eventAlignment = 0;
    uint32_t eventSize = 0;
    uint32_t eventPackets = 0;

    uint32_t counterBasedFlags = 0;

    ze_event_pool_flags_t eventPoolFlags{};

    std::mutex ipcExportMutex;
    std::optional<uint64_t> unexportedIpcHandle;
    uint64_t exportedIpcHandle = 0;

    // Opaque-handle import cache ref taken when this pool was imported; released in ~EventPool.
    // Driver handle stored separately so open-failure paths (devices/context still empty) can release it.
    uint64_t importedIpcCacheId = 0;
    DriverHandle *importedIpcDriverHandle = nullptr;

    bool hasExportedIpcHandle = false;
    bool isDeviceEventPoolAllocation = false;
    bool isHostVisibleEventPoolAllocation = false;
    bool isImportedIpcPool = false;
    bool isIpcPoolFlag = false;
    bool isShareableEventMemory = false;
    bool isImplicitScalingCapable = false;
};

} // namespace L0
