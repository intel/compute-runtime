/*
 * Copyright (C) 2022-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/core/source/device/bcs_split.h"

#include "shared/source/command_stream/command_stream_receiver.h"
#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/helpers/bcs_split_settings.h"
#include "shared/source/helpers/hw_info.h"
#include "shared/source/os_interface/os_context.h"
#include "shared/source/os_interface/product_helper.h"

#include "level_zero/api/internal/l0_event.h"
#include "level_zero/core/source/device/device.h"
#include "level_zero/core/source/driver/driver_handle.h"

#include <algorithm>

namespace L0 {

bool BcsSplit::setupDevice(NEO::CommandStreamReceiver *csr, bool copyOffloadEnabled, bool highPriority) {
    auto &productHelper = this->device.getProductHelper();
    this->splitSettings = productHelper.getBcsSplitSettings(this->device.getHwInfo());

    NEO::debugManager.flags.SplitBcsRequiredTileCount.assignIfNotDefault(splitSettings.requiredTileCount);

    // If expectedTileCount==1, route root device to Tile0, otherwise use all Tiles
    bool tileCountMatch = (splitSettings.requiredTileCount == 1) || (this->device.getNEODevice()->getNumSubDevices() == splitSettings.requiredTileCount);
    bool engineMatch = (csr->getOsContext().getEngineType() == productHelper.getDefaultCopyEngine());
    if (copyOffloadEnabled && NEO::debugManager.flags.SplitBcsForCopyOffload.get() != 0) {
        engineMatch = NEO::EngineHelpers::isComputeEngine(csr->getOsContext().getEngineType());
    }

    if (!(engineMatch && tileCountMatch)) {
        return false;
    }

    std::lock_guard<std::mutex> lock(this->mtx);

    NEO::debugManager.flags.SplitBcsPerEngineMaxSize.assignIfNotDefault(splitSettings.perEngineMaxSize);
    UNRECOVERABLE_IF(splitSettings.perEngineMaxSize == 0);

    setupEnginesMask();

    const bool createRegularQueues = this->cmdLists.empty();
    const bool createHighPriorityQueues = highPriority && splitSettings.highPriorityQueuesSupported && this->hpCmdLists.empty();

    BcsSplitParams::CsrContainer regularCsrs;
    if (createRegularQueues && !collectRegularCsrs(regularCsrs)) {
        return false;
    }

    BcsSplitParams::CsrContainer highPriorityCsrs;
    if (createHighPriorityQueues && !collectHighPriorityCsrs(highPriorityCsrs)) {
        return false;
    }

    if (createRegularQueues) {
        events.setAggregatedEventMode(NEO::debugManager.flags.SplitBcsAggregatedEventsMode.getIfNotDefault(device.getHwInfo().caps.bcsSplitAggregatedModeEnabled));
        createCmdListsForCsrs(regularCsrs, this->cmdLists, this->h2dCmdLists, this->d2hCmdLists);
    }

    if (createHighPriorityQueues) {
        createHighPriorityCmdLists(highPriorityCsrs);
    }

    this->clientCount++;

    return true;
}

void BcsSplit::populateCsrsForQueues(BcsSplitParams::CsrContainer &csrs, const EngineLookupFuncT &getEngine) {
    for (uint32_t tileId = 0; tileId < splitSettings.requiredTileCount; tileId++) {
        auto subDevice = this->device.getNEODevice()->getNearestGenericSubDevice(tileId);

        UNRECOVERABLE_IF(!subDevice);

        for (uint32_t engineId = 0; engineId < NEO::bcsInfoMaskSize; engineId++) {
            if (splitSettings.allEngines.test(engineId)) {
                if (auto engine = getEngine(*subDevice, NEO::EngineHelpers::getBcsEngineAtIdx(engineId))) {
                    csrs.push_back(engine->commandStreamReceiver);
                }
            }

            if (csrs.size() >= splitSettings.minRequiredTotalCsrCount) {
                break;
            }
        }
    }
}

bool BcsSplit::collectRegularCsrs(BcsSplitParams::CsrContainer &csrs) {
    populateCsrsForQueues(csrs, [](NEO::Device &subDevice, aub_stream::EngineType engineType) { return subDevice.tryGetEngine(engineType, NEO::EngineUsage::regular); });

    if (csrs.size() < splitSettings.minRequiredTotalCsrCount) {
        populateCsrsForQueues(csrs, [](NEO::Device &subDevice, aub_stream::EngineType engineType) { return subDevice.tryGetEngine(engineType, NEO::EngineUsage::highPriority); });
        if (csrs.size() < splitSettings.minRequiredTotalCsrCount) {
            return false;
        }
    }

    return true;
}

bool BcsSplit::collectHighPriorityCsrs(BcsSplitParams::CsrContainer &csrs) {
    populateCsrsForQueues(csrs, [](NEO::Device &subDevice, aub_stream::EngineType engineType) { return subDevice.getSecondaryEngineCsr({engineType, NEO::EngineUsage::highPriority}, std::nullopt); });

    if (csrs.size() < splitSettings.minRequiredTotalCsrCount) {
        for (auto csr : csrs) {
            csr->releaseQueueOwnership();
        }
        return false;
    }

    return true;
}

bool BcsSplit::ensureHighPriorityQueues() {
    std::lock_guard<std::mutex> lock(this->mtx);

    if (!this->hpCmdLists.empty()) {
        return true;
    }

    if (this->highPriorityQueuesUnavailable) {
        return false;
    }

    BcsSplitParams::CsrContainer highPriorityCsrs;
    if (!collectHighPriorityCsrs(highPriorityCsrs)) {
        this->highPriorityQueuesUnavailable = true;
        return false;
    }

    createHighPriorityCmdLists(highPriorityCsrs);

    return true;
}

void BcsSplit::createHighPriorityCmdLists(const BcsSplitParams::CsrContainer &csrs) {
    this->hpCsrs = csrs;
    createCmdListsForCsrs(csrs, this->hpCmdLists, this->hpH2dCmdLists, this->hpD2hCmdLists);
}

void BcsSplit::createCmdListsForCsrs(const BcsSplitParams::CsrContainer &csrs, std::vector<CommandList *> &allCmdLists, std::vector<CommandList *> &h2dLists, std::vector<CommandList *> &d2hLists) {
    ze_command_queue_flags_t flags = events.isAggregatedEventMode() ? static_cast<ze_command_queue_flags_t>(ZE_COMMAND_QUEUE_FLAG_IN_ORDER) : 0u;
    ze_command_queue_desc_t splitDesc = {.stype = ZE_STRUCTURE_TYPE_COMMAND_QUEUE_DESC, .flags = flags, .mode = ZE_COMMAND_QUEUE_MODE_ASYNCHRONOUS};

    for (const auto &csr : csrs) {
        ze_result_t result;

        auto engineGroupType = NEO::EngineHelpers::engineTypeToEngineGroupType(csr->getOsContext().getEngineType());
        device.getNEODevice()->getProductHelper().adjustEngineGroupType(engineGroupType);

        const auto &regularEngines = device.getNEODevice()->getRegularEngineGroups();
        auto ordinalIt = std::find_if(regularEngines.cbegin(), regularEngines.cend(), [engineGroupType](const NEO::EngineGroupT &engineGroup) { return (engineGroup.engineGroupType == engineGroupType); });

        if (ordinalIt == regularEngines.cend()) {
            const auto &subDeviceCopyEngineGroups = device.getSubDeviceCopyEngineGroups();
            ordinalIt = std::find_if(subDeviceCopyEngineGroups.cbegin(), subDeviceCopyEngineGroups.cend(), [engineGroupType](const NEO::EngineGroupT &engineGroup) { return (engineGroup.engineGroupType == engineGroupType); });
            UNRECOVERABLE_IF(ordinalIt == subDeviceCopyEngineGroups.cend());

            splitDesc.ordinal = static_cast<uint32_t>(std::distance(subDeviceCopyEngineGroups.cbegin(), ordinalIt) + regularEngines.size());
        } else {
            splitDesc.ordinal = static_cast<uint32_t>(std::distance(regularEngines.cbegin(), ordinalIt));
        }

        auto cmdList = CommandList::createImmediate(&device, &splitDesc, true, engineGroupType, csr, result, 0u);
        UNRECOVERABLE_IF(result != ZE_RESULT_SUCCESS);

        cmdList->forceDisableInOrderWaits();
        cmdList->setForSubCopyBcsSplit();
        cmdList->setOrdinal(splitDesc.ordinal);

        allCmdLists.push_back(cmdList);

        auto engineType = csr->getOsContext().getEngineType();
        auto bcsId = NEO::EngineHelpers::getBcsIndex(engineType);

        if (splitSettings.h2dEngines.test(bcsId)) {
            h2dLists.push_back(cmdList);
        }
        if (splitSettings.d2hEngines.test(bcsId)) {
            d2hLists.push_back(cmdList);
        }
    }
}

void BcsSplit::setupEnginesMask() {
    NEO::debugManager.flags.SplitBcsMask.assignIfNotDefault(splitSettings.allEngines);
    NEO::debugManager.flags.SplitBcsMaskH2D.assignIfNotDefault(splitSettings.h2dEngines);
    NEO::debugManager.flags.SplitBcsMaskD2H.assignIfNotDefault(splitSettings.d2hEngines);
    NEO::debugManager.flags.SplitBcsRequiredEnginesCount.assignIfNotDefault(splitSettings.minRequiredTotalCsrCount);
}

void BcsSplit::releaseResources(bool forceRelease) {
    std::lock_guard<std::mutex> lock(this->mtx);
    if (this->clientCount == 0u) {
        return;
    }
    this->clientCount = forceRelease ? 0u : this->clientCount - 1;

    if (this->clientCount == 0u) {
        for (auto cmdList : cmdLists) {
            cmdList->destroy();
        }
        cmdLists.clear();
        d2hCmdLists.clear();
        h2dCmdLists.clear();
        for (auto cmdList : hpCmdLists) {
            cmdList->destroy();
        }
        hpCmdLists.clear();
        hpD2hCmdLists.clear();
        hpH2dCmdLists.clear();
        for (auto csr : hpCsrs) {
            csr->releaseQueueOwnership();
        }
        hpCsrs.clear();
        this->highPriorityQueuesUnavailable = false;
        this->events.releaseResources();
    }
}

std::vector<CommandList *> &BcsSplit::selectCmdLists(NEO::TransferDirection direction, bool highPriority) {
    if (highPriority && splitSettings.highPriorityQueuesSupported) {
        DEBUG_BREAK_IF(hpCmdLists.empty());
        if (direction == NEO::TransferDirection::hostToLocal) {
            return hpH2dCmdLists;
        } else if (direction == NEO::TransferDirection::localToHost) {
            return hpD2hCmdLists;
        }
        return hpCmdLists;
    }

    if (direction == NEO::TransferDirection::hostToLocal) {
        return h2dCmdLists;
    } else if (direction == NEO::TransferDirection::localToHost) {
        return d2hCmdLists;
    }

    return cmdLists;
}

BcsSplitParams::CmdListsForSplitContainer BcsSplit::getCmdListsForSplit(NEO::TransferDirection direction, size_t totalTransferSize, bool highPriority) {
    auto &selectedCmdListType = selectCmdLists(direction, highPriority);

    size_t maxEnginesToUse = std::max(totalTransferSize / splitSettings.perEngineMaxSize, size_t(1));
    auto engineCount = std::min(selectedCmdListType.size(), maxEnginesToUse);

    return {selectedCmdListType.begin(), selectedCmdListType.begin() + engineCount};
}

uint64_t BcsSplit::getAggregatedEventIncrementValForSplit(const Event *signalEvent, bool useSignalEventForSplit, size_t engineCountForSplit) {
    if (!events.isAggregatedEventMode()) {
        return 0;
    }

    uint64_t retVal = useSignalEventForSplit ? signalEvent->getInOrderIncrementValue(1)
                                             : static_cast<uint64_t>(this->getDevice().getAggregatedCopyOffloadIncrementValue());

    UNRECOVERABLE_IF(retVal % engineCountForSplit != 0);
    retVal /= engineCountForSplit;

    return retVal;
}

std::vector<CommandList *> &BcsSplit::getCmdListsForRecordedSplit(bool highPriority) {
    const bool useHighPriorityQueues = highPriority && splitSettings.highPriorityQueuesSupported && ensureHighPriorityQueues() && (this->hpCmdLists.size() == this->cmdLists.size());
    return useHighPriorityQueues ? this->hpCmdLists : this->cmdLists;
}

BcsSplitParams::SplitEventPackage *BcsSplitEvents::acquireAggregatedPackage(Context *context, bool reserveForRecordedCmdList) {
    for (auto &package : this->eventResources.packages) {
        if (!package->reservedForRecordedCmdList && package->marker->queryStatus(0) == ZE_RESULT_SUCCESS) {
            resetAggregatedEventState(*package, false, false);
            if (reserveForRecordedCmdList) {
                package->reservedForRecordedCmdList = true;
            }
            return package.get();
        }
    }

    auto package = this->createAggregatedEvents(context);
    if (reserveForRecordedCmdList) {
        package->reservedForRecordedCmdList = true;
    }
    return package;
}

BcsSplitParams::SplitEventPackage *BcsSplitEvents::obtainForRecordedSplit(Context *context) {
    UNRECOVERABLE_IF(!this->aggregatedEventsMode);
    auto lock = obtainLock();
    return acquireAggregatedPackage(context, true);
}

BcsSplitParams::SplitEventPackage *BcsSplitEvents::tryRecyclePoolPackage() {
    for (auto &package : this->eventResources.packages) {
        if (package->marker->queryStatus(0) == ZE_RESULT_SUCCESS) {
            this->resetPoolPackage(*package);
            return package.get();
        }
    }
    return nullptr;
}

BcsSplitParams::SplitEventPackage &BcsSplitEvents::acquireOldestPackageBlocking() {
    auto &package = *this->eventResources.packages.front();
    package.marker->hostSynchronize(std::numeric_limits<uint64_t>::max());
    this->resetPoolPackage(package);
    return package;
}

BcsSplitParams::SplitEventPackage *BcsSplitEvents::obtainForImmediateSplit(Context *context, size_t maxEventCountInPool) {
    auto lock = obtainLock();

    if (this->aggregatedEventsMode) {
        return acquireAggregatedPackage(context, false);
    }

    if (auto recycledPackage = this->tryRecyclePoolPackage()) {
        return recycledPackage;
    }

    if (auto newPackage = this->createFromPool(context, maxEventCountInPool)) {
        return newPackage;
    }

    if (this->eventResources.packages.empty()) {
        return nullptr;
    }

    return &this->acquireOldestPackageBlocking();
}

uint64_t *BcsSplitEvents::getNextAllocationForAggregatedEvent() {
    constexpr size_t allocationSize = MemoryConstants::pageSize64k;

    if (!this->eventResources.allocsForAggregatedEvents.empty() && (eventResources.currentAggregatedAllocOffset + MemoryConstants::cacheLineSize) < allocationSize) {
        eventResources.currentAggregatedAllocOffset += MemoryConstants::cacheLineSize;
    } else {
        ze_device_mem_alloc_desc_t desc = {ZE_STRUCTURE_TYPE_DEVICE_MEM_ALLOC_DESC};
        void *ptr = nullptr;

        auto context = Context::fromHandle(bcsSplit.getDevice().getDriverHandle()->getDefaultContext());

        context->allocDeviceMem(bcsSplit.getDevice().toHandle(), &desc, allocationSize, MemoryConstants::pageSize64k, &ptr);
        UNRECOVERABLE_IF(!ptr);
        eventResources.currentAggregatedAllocOffset = 0;

        this->eventResources.allocsForAggregatedEvents.push_back(ptr);
    }

    auto basePtr = reinterpret_cast<uint64_t *>(this->eventResources.allocsForAggregatedEvents.back());

    return ptrOffset(basePtr, eventResources.currentAggregatedAllocOffset);
}

BcsSplitParams::SplitEventPackage *BcsSplitEvents::createAggregatedEvents(Context *context) {
    constexpr int preallocationCount = 8;
    const size_t firstNewPackageIndex = this->eventResources.packages.size();

    const auto deviceIncValue = static_cast<uint64_t>(bcsSplit.getDevice().getAggregatedCopyOffloadIncrementValue());
    const auto engineCount = static_cast<uint64_t>(bcsSplit.cmdLists.size());
    UNRECOVERABLE_IF(deviceIncValue % engineCount != 0);

    // Use deviceIncValue as completion value. Its dividable by engine count to get increment value per subcopy event.
    ze_event_counter_based_external_aggregate_storage_desc_t externalAggregateStorageAllocProperties = {.stype = ZE_STRUCTURE_TYPE_EVENT_COUNTER_BASED_EXTERNAL_AGGREGATE_STORAGE_DESC,
                                                                                                        .incrementValue = deviceIncValue / engineCount,
                                                                                                        .completionValue = deviceIncValue};

    const ze_event_counter_based_desc_t counterBasedDesc = {.stype = ZE_STRUCTURE_TYPE_EVENT_COUNTER_BASED_DESC,
                                                            .pNext = &externalAggregateStorageAllocProperties,
                                                            .flags = ZE_EVENT_COUNTER_BASED_FLAG_IMMEDIATE | ZE_EVENT_COUNTER_BASED_FLAG_NON_IMMEDIATE,
                                                            .signal = ZE_EVENT_SCOPE_FLAG_DEVICE};

    const ze_event_counter_based_desc_t markerCounterBasedDesc = {.stype = ZE_STRUCTURE_TYPE_EVENT_COUNTER_BASED_DESC,
                                                                  .flags = ZE_EVENT_COUNTER_BASED_FLAG_IMMEDIATE | ZE_EVENT_COUNTER_BASED_FLAG_HOST_VISIBLE | ZE_EVENT_COUNTER_BASED_FLAG_NON_IMMEDIATE,
                                                                  .signal = ZE_EVENT_SCOPE_FLAG_HOST};

    for (int i = 0; i < preallocationCount; i++) {
        externalAggregateStorageAllocProperties.deviceAddress = getNextAllocationForAggregatedEvent();

        ze_event_handle_t handle = nullptr;
        zeEventCounterBasedCreate(context, bcsSplit.getDevice().toHandle(), &counterBasedDesc, &handle);
        UNRECOVERABLE_IF(handle == nullptr);

        ze_event_handle_t markerHandle = nullptr;
        zeEventCounterBasedCreate(context, bcsSplit.getDevice().toHandle(), &markerCounterBasedDesc, &markerHandle);
        UNRECOVERABLE_IF(markerHandle == nullptr);

        auto package = std::make_unique<BcsSplitParams::SplitEventPackage>();
        package->marker = Event::fromHandle(markerHandle);
        package->subcopyEvents.push_back(Event::fromHandle(handle));
        this->eventResources.packages.push_back(std::move(package));

        resetAggregatedEventState(*this->eventResources.packages.back(), (i != 0), false);
    }

    return this->eventResources.packages[firstNewPackageIndex].get();
}

bool BcsSplitEvents::allocatePool(Context *context, size_t maxEventCountInPool, size_t neededEvents) {
    if (this->eventResources.pools.empty() ||
        this->eventResources.createdFromLatestPool + neededEvents > maxEventCountInPool) {
        ze_result_t result;
        ze_event_pool_desc_t desc = {ZE_STRUCTURE_TYPE_EVENT_POOL_DESC};
        desc.count = static_cast<uint32_t>(maxEventCountInPool);
        auto hDevice = this->bcsSplit.getDevice().toHandle();
        auto pool = EventPool::create(this->bcsSplit.getDevice().getDriverHandle(), context, 1, &hDevice, &desc, result);
        if (!pool) {
            return false;
        }
        this->eventResources.pools.push_back(pool);
        this->eventResources.createdFromLatestPool = 0u;
    }

    return true;
}

BcsSplitParams::SplitEventPackage *BcsSplitEvents::createFromPool(Context *context, size_t maxEventCountInPool) {
    /* Internal events needed for split:
     *  - event per subcopy to signal completion of given subcopy (subcopyEvents of the package),
     *  - 1 event to signal completion of entire split (marker event),
     *  - 1 event to handle barrier.
     */

    const size_t neededEvents = this->bcsSplit.cmdLists.size() + 2;

    if (!allocatePool(context, maxEventCountInPool, neededEvents)) {
        return nullptr;
    }

    auto pool = this->eventResources.pools[this->eventResources.pools.size() - 1];
    ze_event_desc_t desc = {ZE_STRUCTURE_TYPE_EVENT_DESC};

    auto package = std::make_unique<BcsSplitParams::SplitEventPackage>();

    for (size_t i = 0; i < neededEvents; i++) {
        // Marker event is the only one of internal split events that will be read from host, so create it at the end with appended scope flag.
        bool markerEvent = (i == neededEvents - 1);
        bool barrierEvent = (i == neededEvents - 2);

        desc.signal = markerEvent ? ZE_EVENT_SCOPE_FLAG_HOST : ZE_EVENT_SCOPE_FLAG_DEVICE;
        desc.index = static_cast<uint32_t>(this->eventResources.createdFromLatestPool++);

        ze_event_handle_t hEvent = {};
        pool->createEvent(&desc, &hEvent);

        auto event = Event::fromHandle(hEvent);

        event->disableImplicitCounterBasedMode();

        // Last event, created with host scope flag, is marker event.
        if (markerEvent) {
            package->marker = event;

            // One event to handle barrier and others to handle subcopy completion.
        } else if (barrierEvent) {
            package->barrier = event;
        } else {
            package->subcopyEvents.push_back(event);
        }
    }

    this->eventResources.packages.push_back(std::move(package));

    return this->eventResources.packages.back().get();
}

void BcsSplitEvents::resetPoolPackage(BcsSplitParams::SplitEventPackage &package) {
    package.marker->reset();
    package.barrier->reset();
    for (auto subcopyEvent : package.subcopyEvents) {
        subcopyEvent->reset();
    }
}

void BcsSplitEvents::resetAggregatedEventsStateForRecordedSubmission(const std::vector<BcsSplitParams::SplitEventPackage *> &packages, bool keepRecordedCmdListReservation, bool resetCounterStorage) {
    auto lock = obtainLock();

    for (auto package : packages) {
        if (resetCounterStorage) {
            resetAggregatedEventState(*package, false, keepRecordedCmdListReservation);
        } else {
            resetAggregatedEventMarkerState(*package, false, keepRecordedCmdListReservation);
        }
    }
}

void BcsSplitEvents::resetAggregatedEventState(BcsSplitParams::SplitEventPackage &package, bool markerCompleted, bool keepRecordedCmdListReservation) {
    *package.subcopyEvents[0]->getInOrderExecEventHelper().getBaseHostCpuAddress() = 0;

    resetAggregatedEventMarkerState(package, markerCompleted, keepRecordedCmdListReservation);
}

void BcsSplitEvents::resetAggregatedEventMarkerState(BcsSplitParams::SplitEventPackage &package, bool markerCompleted, bool keepRecordedCmdListReservation) {
    package.marker->resetCompletionStatus();
    if (!keepRecordedCmdListReservation) {
        package.marker->unsetInOrderExecInfo();
        package.reservedForRecordedCmdList = false;
    }
    package.marker->setReportEmptyCbEventAsReady(markerCompleted);
}

void BcsSplitEvents::releaseResources() {
    for (auto &package : eventResources.packages) {
        package->marker->destroy();
        for (auto subcopyEvent : package->subcopyEvents) {
            subcopyEvent->destroy();
        }
        if (package->barrier) {
            package->barrier->destroy();
        }
    }
    eventResources.packages.clear();
    for (auto &pool : eventResources.pools) {
        pool->destroy();
    }
    eventResources.pools.clear();
    auto context = Context::fromHandle(bcsSplit.getDevice().getDriverHandle()->getDefaultContext());
    for (auto &ptr : eventResources.allocsForAggregatedEvents) {
        context->freeMem(ptr);
    }
    eventResources.allocsForAggregatedEvents.clear();
}

} // namespace L0
