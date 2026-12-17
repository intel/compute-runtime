/*
 * Copyright (C) 2022-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/source/command_stream/transfer_direction.h"
#include "shared/source/helpers/bcs_split_settings.h"
#include "shared/source/helpers/engine_control.h"

#include "level_zero/core/source/cmdlist/cmdlist_hw_immediate.h"
#include "level_zero/core/source/cmdqueue/cmdqueue.h"
#include "level_zero/core/source/context/context.h"
#include "level_zero/core/source/device/bcs_split_params.h"
#include "level_zero/core/source/event/event.h"

#include <functional>
#include <mutex>
#include <vector>

namespace NEO {
class CommandStreamReceiver;
enum class TransferDirection;
enum class EngineUsage : uint32_t;
} // namespace NEO

namespace L0 {
struct CommandQueue;
struct Device;
class BcsSplit;

class BcsSplitEvents {
  public:
    BcsSplitEvents(BcsSplit &bcsSplit) : bcsSplit(bcsSplit) {}

    bool isAggregatedEventMode() const { return aggregatedEventsMode; }
    void setAggregatedEventMode(bool mode) { aggregatedEventsMode = mode; }
    BcsSplitParams::SplitEventPackage *obtainForImmediateSplit(Context *context, size_t maxEventCountInPool);
    BcsSplitParams::SplitEventPackage *obtainForRecordedSplit(Context *context);
    void releaseResources();
    std::lock_guard<std::mutex> obtainLock() { return std::lock_guard<std::mutex>(mtx); }
    void resetAggregatedEventState(BcsSplitParams::SplitEventPackage &package, bool markerCompleted, bool keepRecordedCmdListReservation);
    const BcsSplitParams::EventsResources &getEventResources() const { return eventResources; }
    void resetAggregatedEventsStateForRecordedSubmission(const std::vector<BcsSplitParams::SplitEventPackage *> &packages, bool keepRecordedCmdListReservation, bool resetCounterStorage);

  protected:
    void resetAggregatedEventMarkerState(BcsSplitParams::SplitEventPackage &package, bool markerCompleted, bool keepRecordedCmdListReservation);
    BcsSplitParams::SplitEventPackage *acquireAggregatedPackage(Context *context, bool reserveForRecordedCmdList);
    BcsSplitParams::SplitEventPackage *tryRecyclePoolPackage();
    BcsSplitParams::SplitEventPackage &acquireOldestPackageBlocking();
    void resetPoolPackage(BcsSplitParams::SplitEventPackage &package);
    bool allocatePool(Context *context, size_t maxEventCountInPool, size_t neededEvents);
    BcsSplitParams::SplitEventPackage *createFromPool(Context *context, size_t maxEventCountInPool);
    BcsSplitParams::SplitEventPackage *createAggregatedEvents(Context *context);
    uint64_t *getNextAllocationForAggregatedEvent();

    BcsSplit &bcsSplit;

    BcsSplitParams::EventsResources eventResources;

    std::mutex mtx;
    bool aggregatedEventsMode = false;
};

class BcsSplit {
  public:
    template <GFXCORE_FAMILY gfxCoreFamily>
    using AppendCallFuncT = std::function<ze_result_t(CommandListCoreFamily<gfxCoreFamily> *, const BcsSplitParams::CopyParams &, size_t, ze_event_handle_t, uint64_t)>;

    template <typename GfxFamily>
    static constexpr size_t maxEventCountInPool = MemoryConstants::pageSize64k / sizeof(typename GfxFamily::TimestampPacketType);

    BcsSplitEvents events;

    std::vector<CommandList *> cmdLists;
    std::vector<CommandList *> h2dCmdLists;
    std::vector<CommandList *> d2hCmdLists;

    std::vector<CommandList *> hpCmdLists;
    std::vector<CommandList *> hpH2dCmdLists;
    std::vector<CommandList *> hpD2hCmdLists;

    template <GFXCORE_FAMILY gfxCoreFamily>
    ze_result_t appendImmediateSplitCall(CommandListCoreFamilyImmediate<gfxCoreFamily> *cmdList,
                                         const BcsSplitParams::CopyParams &copyParams,
                                         size_t size,
                                         ze_event_handle_t hSignalEvent,
                                         uint32_t numWaitEvents,
                                         ze_event_handle_t *phWaitEvents,
                                         bool performMigration,
                                         bool hasRelaxedOrderingDependencies,
                                         NEO::TransferDirection direction,
                                         size_t estimatedCmdBufferSize,
                                         AppendCallFuncT<gfxCoreFamily> appendCall);

    template <GFXCORE_FAMILY gfxCoreFamily>
    ze_result_t appendRecordedInOrderSplitCall(CommandListCoreFamily<gfxCoreFamily> *cmdList,
                                               const BcsSplitParams::CopyParams &copyParams,
                                               size_t size,
                                               ze_event_handle_t hSignalEvent,
                                               uint32_t numWaitEvents,
                                               ze_event_handle_t *phWaitEvents,
                                               AppendCallFuncT<gfxCoreFamily> appendCall);

    std::vector<CommandList *> &getCmdListsForRecordedSplit(bool highPriority);

    bool setupDevice(NEO::CommandStreamReceiver *csr, bool copyOffloadEnabled, bool highPriority);
    void releaseResources(bool forceRelease);
    Device &getDevice() const { return device; }

    BcsSplitParams::CmdListsForSplitContainer getCmdListsForSplit(NEO::TransferDirection direction, size_t totalTransferSize, bool highPriority);

    BcsSplit(Device &device) : events(*this), device(device) {};

  protected:
    using EngineLookupFuncT = std::function<NEO::EngineControl *(NEO::Device &, aub_stream::EngineType)>;

    std::vector<CommandList *> &selectCmdLists(NEO::TransferDirection direction, bool highPriority);
    uint64_t getAggregatedEventIncrementValForSplit(const Event *signalEvent, bool useSignalEventForSplit, size_t engineCountForSplit);
    void setupEnginesMask();
    bool collectRegularCsrs(BcsSplitParams::CsrContainer &csrs);
    bool collectHighPriorityCsrs(BcsSplitParams::CsrContainer &csrs);
    bool ensureHighPriorityQueues();
    void createHighPriorityCmdLists(const BcsSplitParams::CsrContainer &csrs);
    void createCmdListsForCsrs(const BcsSplitParams::CsrContainer &csrs, std::vector<CommandList *> &allCmdLists, std::vector<CommandList *> &h2dLists, std::vector<CommandList *> &d2hLists);
    void populateCsrsForQueues(BcsSplitParams::CsrContainer &csrs, const EngineLookupFuncT &getEngine);

    template <GFXCORE_FAMILY gfxCoreFamily>
    ze_result_t appendSubSplitCommon(CommandListCoreFamily<gfxCoreFamily> *mainCmdList,
                                     CommandListCoreFamily<gfxCoreFamily> *subCmdList,
                                     const BcsSplitParams::CopyParams &copyParams,
                                     size_t size,
                                     Event *signalEvent,
                                     uint32_t numWaitEvents,
                                     ze_event_handle_t *phWaitEvents,
                                     ze_event_handle_t subCopyOutEventHandle,
                                     uint64_t aggregatedEventIncrementVal,
                                     size_t &totalSize,
                                     size_t &engineCount,
                                     bool useSignalEventForSubcopy,
                                     bool appendStartProfiling,
                                     AppendCallFuncT<gfxCoreFamily> appendCall);

    template <GFXCORE_FAMILY gfxCoreFamily>
    ze_result_t appendPostSubCopySync(CommandListCoreFamily<gfxCoreFamily> *mainCmdList,
                                      StackVec<ze_event_handle_t, 16> &subCopyEvents,
                                      Event *signalEvent,
                                      Event *markerEvent,
                                      bool useSignalEventForSubCopy,
                                      bool hasRelaxedOrderingDependencies);

    Device &device;
    NEO::BcsSplitSettings splitSettings = {};
    uint32_t clientCount = 0u;
    BcsSplitParams::CsrContainer hpCsrs;
    bool highPriorityQueuesUnavailable = false;

    std::mutex mtx;
};

} // namespace L0

#include "level_zero/core/source/device/bcs_split.inl"
