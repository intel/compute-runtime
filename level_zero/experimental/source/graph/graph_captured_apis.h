/*
 * Copyright (C) 2025-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/source/helpers/aligned_memory.h"
#include "shared/source/helpers/in_order_cmd_helpers.h"
#include "shared/source/helpers/non_copyable_or_moveable.h"
#include "shared/source/helpers/string.h"
#include "shared/source/kernel/kernel_arg_descriptor.h"
#include "shared/source/utilities/stackvec.h"

#include "level_zero/core/source/cmdqueue/patch_preamble_data_types.h"
#include "level_zero/core/source/event/event.h"
#include "level_zero/core/source/kernel/kernel_imp.h"
#include "level_zero/driver_experimental/zex_cmdlist.h"
#include "level_zero/driver_experimental/zex_graph.h"
#include "level_zero/ze_api.h"
#include "level_zero/zet_api.h"

#include <concepts>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace NEO {
class GraphicsAllocation;
} // namespace NEO

namespace L0 {

struct Context;
struct Event;
struct GraphNode;

#ifndef RR_CAPTURED_APIS_EXT
#define RR_CAPTURED_APIS_EXT()
#endif

#define RR_CAPTURED_APIS()                                            \
    RR_CAPTURED_API(NoopedCommandListFailedFunction)                  \
    RR_CAPTURED_API(zeCommandListGetNextCommandIdExp)                 \
    RR_CAPTURED_API(zeCommandListGetNextCommandIdWithKernelsExp)      \
    RR_CAPTURED_API(zeCommandListGetNextCommandIdExt)                 \
    RR_CAPTURED_API(zeCommandListGetNextCommandIdWithKernelsExt)      \
    RR_CAPTURED_API(zeCommandListAppendWriteGlobalTimestamp)          \
    RR_CAPTURED_API(zeCommandListAppendBarrier)                       \
    RR_CAPTURED_API(zeCommandListAppendMemoryRangesBarrier)           \
    RR_CAPTURED_API(zeCommandListAppendMemoryCopy)                    \
    RR_CAPTURED_API(zeCommandListAppendMemoryFill)                    \
    RR_CAPTURED_API(zeCommandListAppendMemoryCopyRegion)              \
    RR_CAPTURED_API(zeCommandListAppendMemoryCopyFromContext)         \
    RR_CAPTURED_API(zeCommandListAppendImageCopy)                     \
    RR_CAPTURED_API(zeCommandListAppendImageCopyRegion)               \
    RR_CAPTURED_API(zeCommandListAppendImageCopyToMemory)             \
    RR_CAPTURED_API(zeCommandListAppendImageCopyFromMemory)           \
    RR_CAPTURED_API(zeCommandListAppendMemoryPrefetch)                \
    RR_CAPTURED_API(zeCommandListAppendMemAdvise)                     \
    RR_CAPTURED_API(zeCommandListAppendSignalEvent)                   \
    RR_CAPTURED_API(zeCommandListAppendWaitOnEvents)                  \
    RR_CAPTURED_API(zeCommandListAppendEventReset)                    \
    RR_CAPTURED_API(zeCommandListAppendQueryKernelTimestamps)         \
    RR_CAPTURED_API(zeCommandListAppendLaunchKernel)                  \
    RR_CAPTURED_API(zeCommandListAppendLaunchCooperativeKernel)       \
    RR_CAPTURED_API(zeCommandListAppendLaunchKernelIndirect)          \
    RR_CAPTURED_API(zeCommandListAppendLaunchKernelWithParameters)    \
    RR_CAPTURED_API(zeCommandListAppendLaunchKernelWithArguments)     \
    RR_CAPTURED_API(zeCommandListAppendLaunchMultipleKernelsIndirect) \
    RR_CAPTURED_API(zeCommandListAppendSignalExternalSemaphoreExt)    \
    RR_CAPTURED_API(zeCommandListAppendWaitExternalSemaphoreExt)      \
    RR_CAPTURED_API(zeCommandListAppendImageCopyToMemoryExt)          \
    RR_CAPTURED_API(zeCommandListAppendImageCopyFromMemoryExt)        \
    RR_CAPTURED_API(zeCommandListAppendMemoryCopyWithParameters)      \
    RR_CAPTURED_API(zeCommandListAppendMemoryFillWithParameters)      \
    RR_CAPTURED_API(zeCommandListAppendHostFunction)                  \
    RR_CAPTURED_API(zetCommandListAppendMetricStreamerMarker)         \
    RR_CAPTURED_API(zetCommandListAppendMetricQueryBegin)             \
    RR_CAPTURED_API(zetCommandListAppendMetricQueryEnd)               \
    RR_CAPTURED_API(zetCommandListAppendMetricMemoryBarrier)          \
    RR_CAPTURED_API(zetCommandListAppendMarkerExp)                    \
    RR_CAPTURED_API(zeCommandListAppendSignalEventWithParameters)     \
    RR_CAPTURED_API(zeCommandListAppendWaitOnEventsWithParameters)    \
    RR_CAPTURED_APIS_EXT()

enum class CaptureApi {
#define RR_CAPTURED_API(X) X,
    RR_CAPTURED_APIS()
#undef RR_CAPTURED_API
};

using CapturedCommandId = uint32_t;

namespace CaptureApiStrings {
#define RR_CAPTURED_API(X) #X,
constexpr const char *names[] = {
    RR_CAPTURED_APIS()};
#undef RR_CAPTURED_API

} // namespace CaptureApiStrings

constexpr size_t numCapturedApis =
#define RR_CAPTURED_API(X) +1
    RR_CAPTURED_APIS()
#undef RR_CAPTURED_API
    ;

constexpr bool isAllowedPostJoin(CaptureApi api) {
    switch (api) {
    case CaptureApi::zeCommandListAppendWriteGlobalTimestamp:
    case CaptureApi::zeCommandListAppendBarrier:
    case CaptureApi::zeCommandListAppendMemoryRangesBarrier:
    case CaptureApi::zeCommandListAppendSignalEvent:
    case CaptureApi::zeCommandListAppendWaitOnEvents:
    case CaptureApi::zeCommandListAppendEventReset:
    case CaptureApi::zeCommandListAppendQueryKernelTimestamps:
    case CaptureApi::zeCommandListAppendSignalExternalSemaphoreExt:
    case CaptureApi::zeCommandListAppendWaitExternalSemaphoreExt:
    case CaptureApi::zetCommandListAppendMetricStreamerMarker:
    case CaptureApi::zetCommandListAppendMetricQueryEnd:
    case CaptureApi::zetCommandListAppendMetricMemoryBarrier:
    case CaptureApi::zetCommandListAppendMarkerExp:
    case CaptureApi::zeCommandListAppendSignalEventWithParameters:
    case CaptureApi::zeCommandListAppendWaitOnEventsWithParameters:
        return true;
    default:
        return false;
    }
}

struct CommandList;
struct Event;

struct EventParams {
    ze_event_handle_t hSignalEvent;
    uint32_t numWaitEvents;
    ze_event_handle_t *phWaitEvents;
};

struct ExternalSignalCbEventInfo {
    L0::Event *event = nullptr;
    L0::CommandList *executorCommandList = nullptr;
    NEO::InOrderExecEventHelper inOrderExecEventHelper;
    bool apiRequiredSignalEvent = false;
    bool cbEventWithProfiling = false;
    // TS nodes from previous append instantiations signaling this event within the graph,
    // still used by the graph, not attached to the event, released at graph destruction
    std::vector<NEO::TagNodeBase *> previousAppendInstantiationNodes;
};

using PatchPreambleData = std::tuple<PatchPreambleCounter, PatchPreambleHostAddress, PatchPreambleHostGpuAddress, PatchPreambleHostGraphicsAllocation, PatchPreambleDeviceGpuAddress, PatchPreambleDeviceGraphicsAllocation>;
struct PatchPreambleItem {
    PatchPreambleItem(uint64_t counter, uint64_t *hostAddress, uint64_t hostGpuAddress, NEO::GraphicsAllocation *hostAllocation,
                      uint64_t deviceGpuAddress, NEO::GraphicsAllocation *deviceAllocation, L0::CommandList *key)
        : key(key),
          data(counter, hostAddress, hostGpuAddress, hostAllocation, deviceGpuAddress, deviceAllocation) {}
    PatchPreambleItem() : PatchPreambleItem(0, nullptr, 0, nullptr, 0, nullptr, nullptr) {}

    PatchPreambleCounter &counter() { return std::get<0>(data); }
    PatchPreambleHostAddress &hostAddress() { return std::get<1>(data); }
    PatchPreambleHostGpuAddress &hostGpuAddress() { return std::get<2>(data); }
    PatchPreambleHostGraphicsAllocation &hostAllocation() { return std::get<3>(data); }
    PatchPreambleDeviceGpuAddress &deviceGpuAddress() { return std::get<4>(data); }
    PatchPreambleDeviceGraphicsAllocation &deviceAllocation() { return std::get<5>(data); }

    const PatchPreambleCounter &counter() const { return std::get<0>(data); }
    const PatchPreambleHostAddress &hostAddress() const { return std::get<1>(data); }
    const PatchPreambleHostGpuAddress &hostGpuAddress() const { return std::get<2>(data); }
    const PatchPreambleHostGraphicsAllocation &hostAllocation() const { return std::get<3>(data); }
    const PatchPreambleDeviceGpuAddress &deviceGpuAddress() const { return std::get<4>(data); }
    const PatchPreambleDeviceGraphicsAllocation &deviceAllocation() const { return std::get<5>(data); }

    L0::CommandList *key = nullptr;

  private:
    PatchPreambleData data;
};
using PatchPreambleDataContainer = std::vector<PatchPreambleItem>;

struct ExternalWaitCbEventsInfo {
    std::vector<ze_event_handle_t> waitEvents;
    uint64_t commandId = 0;
    L0::CommandList *executor = nullptr;
};

struct ExternalCbEventInfoContainer {
    ExternalCbEventInfoContainer() = default;
    ~ExternalCbEventInfoContainer();

    ExternalCbEventInfoContainer(const ExternalCbEventInfoContainer &) = delete;
    ExternalCbEventInfoContainer &operator=(const ExternalCbEventInfoContainer &) = delete;
    ExternalCbEventInfoContainer(ExternalCbEventInfoContainer &&) = delete;
    ExternalCbEventInfoContainer &operator=(ExternalCbEventInfoContainer &&) = delete;

    void addSignalCbEventInfo(L0::Event *event, L0::CommandList *executorCommandList, bool apiRequiredSignalEvent) {
        auto it = std::find_if(signalEventStorage.begin(),
                               signalEventStorage.end(),
                               [event](const ExternalSignalCbEventInfo &info) { return info.event == event; });

        auto &eventHelper = event->getInOrderExecEventHelper();
        if (it != signalEventStorage.end()) {
            eventHelper.copyData(it->inOrderExecEventHelper);
            it->executorCommandList = executorCommandList;
            // event signaled again within the graph - latest append defines the TS nodes attached to the event,
            // nodes from previous append instantiations are still used by the graph, store them away
            it->inOrderExecEventHelper.takeTimestampNodes(it->previousAppendInstantiationNodes);
            eventHelper.swapTimestampNodes(it->inOrderExecEventHelper);
            it->apiRequiredSignalEvent = apiRequiredSignalEvent;
            it->cbEventWithProfiling = event->isCbEventWithProfiling();
        } else {
            ExternalSignalCbEventInfo &info = signalEventStorage.emplace_back(event, executorCommandList);
            info.inOrderExecEventHelper.initializeLocalTempStorage();
            eventHelper.copyData(info.inOrderExecEventHelper);
            eventHelper.swapTimestampNodes(info.inOrderExecEventHelper);
            info.apiRequiredSignalEvent = apiRequiredSignalEvent;
            info.cbEventWithProfiling = event->isCbEventWithProfiling();
        }
    }
    bool externalCbSignalEventsPresent() const {
        return false == signalEventStorage.empty();
    }
    void attachExternalCbSignalEventsToExecutableGraph();
    const std::vector<ExternalSignalCbEventInfo> &getCbSignalEventInfos() const {
        return signalEventStorage;
    }
    const PatchPreambleDataContainer &getExecutorInfos() const {
        return executorStorage;
    }

    PatchPreambleDataContainer::iterator getExecutorInfo(L0::CommandList *executor) {
        return getExecutorInfo(&this->executorStorage, executor);
    }

    PatchPreambleDataContainer::iterator getExecutorInfo(PatchPreambleDataContainer *container, L0::CommandList *executor) {
        return std::find_if(container->begin(),
                            container->end(),
                            [executor](const PatchPreambleItem &item) { return item.key == executor; });
    }

    void finalizeExecutorContainer();
    void updateExecutorContainer(L0::CommandList *currentRoot, PatchPreambleDataContainer &patchPreambleCrossSyncs);
    PatchPreambleItem &getPreambleData(L0::CommandList *executor) {
        static PatchPreambleItem nullPatchPreambleItem;
        auto it = getExecutorInfo(executor);
        return it == executorStorage.end() ? nullPatchPreambleItem : *it;
    }
    uint64_t getPreambleCounter(L0::CommandList *executor) {
        auto it = getExecutorInfo(executor);
        return it == executorStorage.end() ? 0u : it->counter();
    }
    void getPreambleCounterAndDeviceGpuAddress(L0::CommandList *executor, uint64_t &counter, uint64_t &deviceGpuAddress) {
        auto it = getExecutorInfo(executor);
        if (it == executorStorage.end()) {
            counter = 0;
            deviceGpuAddress = 0;
        } else {
            counter = it->counter();
            deviceGpuAddress = it->deviceGpuAddress();
        }
    }

    void addWaitCbEventsInfo(uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents, uint64_t commandId, L0::CommandList *executor) {
        ExternalWaitCbEventsInfo &info = waitEventsContainer.emplace_back();
        info.waitEvents.assign(phWaitEvents, phWaitEvents + numWaitEvents);
        info.commandId = commandId;
        info.executor = executor;
        auto it = std::find_if(waitEventMclContainer.begin(),
                               waitEventMclContainer.end(),
                               [executor](const L0::CommandList *savedExecutor) { return savedExecutor == executor; });
        // commiting a mcl (command list close operation) should be done only once
        if (it == waitEventMclContainer.end()) {
            waitEventMclContainer.push_back(executor);
        }
    }
    const std::vector<ExternalWaitCbEventsInfo> &getCbWaitEventInfos() const {
        return waitEventsContainer;
    }
    bool externalCbWaitEventsPresent() const {
        return false == waitEventsContainer.empty();
    }
    void refreshExternalCbWaitEvents();
    void commitMclForExternalCbWaitEvents();
    void retainTimestampNodes(const NEO::InOrderExecEventHelper &eventHelper);

  protected:
    std::vector<ExternalSignalCbEventInfo> signalEventStorage;
    std::vector<ExternalWaitCbEventsInfo> waitEventsContainer;
    std::vector<L0::CommandList *> waitEventMclContainer;
    PatchPreambleDataContainer executorStorage;
    std::vector<NEO::TagNodeBase *> retainedTimestampNodes;
};

struct GraphInternalEventEntry {
    L0::Event *internalEvent = nullptr;
    L0::CommandList *signalFrom = nullptr;
    bool paused = false;
};

class GraphInternalEvents {
  public:
    GraphInternalEvents() = default;
    GraphInternalEvents(const GraphInternalEvents &) = delete;
    GraphInternalEvents &operator=(const GraphInternalEvents &) = delete;

    ~GraphInternalEvents() {
        for (const auto &entry : entries) {
            if (entry.second.internalEvent) {
                entry.second.internalEvent->destroy();
            }
        }
    }

    static bool isInternalEventDependency(L0::Event *event) {
        bool isQualifiedForInternal = event->isCounterBasedExplicitlyEnabled() && (false == event->isIpcImported()) &&
                                      (0 == (event->getCounterBasedFlags() & ZE_EVENT_COUNTER_BASED_FLAG_IPC)) &&
                                      (false == event->isExternalForCurrentSignal()) &&
                                      (false == L0::Event::isAggregatedEvent(event));
        // api required is one time append decision (in runtime/instantiation it is cleared when signal event is assigned to the next append)
        // clear it once is checked for being external
        event->setApiRequiredGraphExternalEvent(false);
        return isQualifiedForInternal;
    }

    ze_result_t addInternalEvent(L0::Event *originalEvent, ze_context_handle_t hContext);

    void unbindInternalEvents() {
        std::lock_guard lock(entriesMutex);
        for (const auto &entry : entries) {
            if (entry.second.internalEvent) {
                entry.second.internalEvent->unsetInOrderExecInfo();
            }
        }
    }

    GraphInternalEventEntry &getEntry(ze_event_handle_t hOriginalEvent) {
        std::lock_guard lock(entriesMutex);
        return entries[hOriginalEvent];
    }

    void setSignalFrom(ze_event_handle_t hOriginalEvent, L0::CommandList *signalFrom) {
        std::lock_guard lock(entriesMutex);
        auto it = entries.find(hOriginalEvent);
        if (it != entries.end()) {
            it->second.signalFrom = signalFrom;
        }
    }

    void setPaused(ze_event_handle_t hOriginalEvent, const L0::CommandList *signalFrom, bool paused) {
        std::lock_guard lock(entriesMutex);
        auto it = entries.find(hOriginalEvent);
        if ((it != entries.end()) && (it->second.signalFrom == signalFrom)) {
            it->second.paused = paused;
        }
    }

    L0::Event *getInternal(L0::Event *originalEvent) const {
        std::lock_guard lock(entriesMutex);
        auto it = entries.find(originalEvent);
        if (it == entries.end()) {
            return nullptr;
        }

        return it->second.internalEvent;
    }

    ze_event_handle_t getInternal(ze_event_handle_t hOriginalEvent) const {
        std::lock_guard lock(entriesMutex);
        auto it = entries.find(hOriginalEvent);
        if ((it == entries.end()) || (nullptr == it->second.internalEvent)) {
            return hOriginalEvent;
        }

        return it->second.internalEvent->toHandle();
    }

  protected:
    mutable std::mutex entriesMutex;
    std::unordered_map<ze_event_handle_t, GraphInternalEventEntry> entries;
};

using SubstitutedWaitEvents = StackVec<ze_event_handle_t, 8>;

struct StoredCbEventState {
    StoredCbEventState() {
        storedExecEventHelper.initializeLocalTempStorage();
    }

    void storeFromEvent(L0::Event *event) {
        auto &eventInOrderHelper = event->getInOrderExecEventHelper();

        if (eventInOrderHelper.isDataAssigned()) {
            eventInOrderHelper.copyData(this->storedExecEventHelper);
            this->storedExecEventHelper.assignPatchPreambleData(eventInOrderHelper.getPatchPreambleCounter(),
                                                                eventInOrderHelper.getPatchPreambleHostAddress(),
                                                                eventInOrderHelper.getPatchPreambleHostGpuAddress(),
                                                                eventInOrderHelper.getPatchPreambleHostAllocation(),
                                                                eventInOrderHelper.getPatchPreambleDeviceGpuAddress(),
                                                                eventInOrderHelper.getPatchPreambleDeviceAllocation());
        } else {
            this->storedExecEventHelper.unsetInOrderExecInfo();
        }
        this->storedExecEventHelper.swapTimestampNodes(eventInOrderHelper);
        this->apiRequiredSignalEvent = event->getApiRequiredGraphExternalEvent();
        this->cbEventWithProfiling = event->isCbEventWithProfiling();
    }

    void restoreToEvent(L0::Event *event) {
        auto &eventInOrderHelper = event->getInOrderExecEventHelper();

        if (this->storedExecEventHelper.isDataAssigned()) {
            this->storedExecEventHelper.copyData(eventInOrderHelper);
            eventInOrderHelper.assignPatchPreambleData(this->storedExecEventHelper.getPatchPreambleCounter(),
                                                       this->storedExecEventHelper.getPatchPreambleHostAddress(),
                                                       this->storedExecEventHelper.getPatchPreambleHostGpuAddress(),
                                                       this->storedExecEventHelper.getPatchPreambleHostAllocation(),
                                                       this->storedExecEventHelper.getPatchPreambleDeviceGpuAddress(),
                                                       this->storedExecEventHelper.getPatchPreambleDeviceAllocation());
        } else {
            eventInOrderHelper.unsetInOrderExecInfo();
        }
        eventInOrderHelper.swapTimestampNodes(this->storedExecEventHelper);
        event->setApiRequiredGraphExternalEvent(this->apiRequiredSignalEvent);
        event->setCbEventWithProfiling(this->cbEventWithProfiling);
    }

    NEO::InOrderExecEventHelper storedExecEventHelper;
    bool apiRequiredSignalEvent = false;
    bool cbEventWithProfiling = false;
};

struct ExecutableGraphNodeCommand {
    static constexpr uint64_t invalidCommandId = std::numeric_limits<uint64_t>::max();

    uint64_t commandId = invalidCommandId;
    L0::CommandList *commandList = nullptr;
};

using ExecutableGraphNodeCommands = std::vector<ExecutableGraphNodeCommand>;

struct ClosureInstantiateContext {
    ExternalCbEventInfoContainer *cbEventInfoContainer = nullptr;
    L0::CommandList *executorCommandList = nullptr;
    const GraphInternalEvents *internalEvents = nullptr;
    ExecutableGraphNodeCommands *nodeCommands = nullptr;
    StoredCbEventState storedCbEventState;
};

struct ClosureExternalStorage {
    using EventsListId = uint32_t;
    using ImageRegionId = uint32_t;
    using CopyRegionId = uint32_t;
    using KernelArgumentsId = uint32_t;
    using KernelArguments = StackVec<void *, decltype(NEO::KernelDescriptor::PayloadMappings::explicitArgs)::onStackCaps>;

    static constexpr EventsListId invalidEventsListId = std::numeric_limits<EventsListId>::max();
    static constexpr ImageRegionId invalidImageRegionId = std::numeric_limits<ImageRegionId>::max();
    static constexpr CopyRegionId invalidCopyRegionId = std::numeric_limits<CopyRegionId>::max();
    static constexpr KernelArgumentsId invalidKernelArgumentsId = std::numeric_limits<KernelArgumentsId>::max();

    ClosureExternalStorage() = default;
    ~ClosureExternalStorage();
    ClosureExternalStorage(const ClosureExternalStorage &) = delete;
    ClosureExternalStorage &operator=(const ClosureExternalStorage &) = delete;
    ClosureExternalStorage(ClosureExternalStorage &&) = delete;
    ClosureExternalStorage &operator=(ClosureExternalStorage &&) = delete;

    void reset() {
        waitEvents.clear();
        imageRegions.clear();
        copyRegions.clear();
        kernelArguments.clear();
        lastResult = ZE_RESULT_SUCCESS;
    }

    EventsListId registerEventsList(ze_event_handle_t *begin, ze_event_handle_t *end) {
        if (begin == end) {
            return invalidEventsListId;
        }
        auto ret = waitEvents.size();
        waitEvents.insert(std::end(waitEvents), begin, end);
        return static_cast<EventsListId>(ret);
    }

    ImageRegionId registerImageRegion(const ze_image_region_t *imageRegion) {
        if (nullptr == imageRegion) {
            return invalidImageRegionId;
        }
        auto ret = imageRegions.size();
        imageRegions.push_back(*imageRegion);
        return static_cast<ImageRegionId>(ret);
    }

    CopyRegionId registerCopyRegion(const ze_copy_region_t *copyRegion) {
        if (nullptr == copyRegion) {
            return invalidCopyRegionId;
        }
        auto ret = copyRegions.size();
        copyRegions.push_back(*copyRegion);
        return static_cast<CopyRegionId>(ret);
    }

    KernelArgumentsId registerKernelArguments(std::span<const NEO::ArgDescriptor> argDescriptors, void **pArguments) {
        auto ret = kernelArguments.size();
        for (size_t i = 0; i < argDescriptors.size(); i++) {
            auto &argDesc = argDescriptors[i];
            auto offset = kernelArguments.size();
            kernelArguments.resize(offset + alignUp(argDesc.getTraits().argByValSize, sizeof(void *)) / sizeof(uint64_t));
            if (pArguments) {
                memcpy_s(kernelArguments.data() + offset, argDesc.getTraits().argByValSize, pArguments[i], argDesc.getTraits().argByValSize);
            }
        }
        return static_cast<KernelArgumentsId>(ret);
    }

    ze_event_handle_t *getEventsList(EventsListId id) {
        if (invalidEventsListId == id) {
            return nullptr;
        }
        return waitEvents.data() + id;
    }

    const ze_event_handle_t *getEventsList(EventsListId id) const {
        if (invalidEventsListId == id) {
            return nullptr;
        }
        return waitEvents.data() + id;
    }

    ze_image_region_t *getImageRegion(ImageRegionId id) {
        if (invalidImageRegionId == id) {
            return nullptr;
        }
        return imageRegions.data() + id;
    }

    ze_copy_region_t *getCopyRegion(CopyRegionId id) {
        if (invalidCopyRegionId == id) {
            return nullptr;
        }
        return copyRegions.data() + id;
    }

    const ze_image_region_t *getImageRegion(ImageRegionId id) const {
        return const_cast<ClosureExternalStorage *>(this)->getImageRegion(id);
    }

    const ze_copy_region_t *getCopyRegion(CopyRegionId id) const {
        return const_cast<ClosureExternalStorage *>(this)->getCopyRegion(id);
    }

    KernelArguments getKernelArguments(std::span<const NEO::ArgDescriptor> argDescriptors, KernelArgumentsId id) {
        if (invalidKernelArgumentsId == id) {
            return {};
        }
        auto offset = id;
        KernelArguments ret;
        ret.reserve(argDescriptors.size());
        for (size_t i = 0; i < argDescriptors.size(); i++) {
            auto &argDesc = argDescriptors[i];
            ret.push_back(reinterpret_cast<void *>(kernelArguments.data() + offset));
            offset += alignUp(argDesc.getTraits().argByValSize, sizeof(void *)) / sizeof(uint64_t);
        }
        return ret;
    }

  protected:
    std::vector<ze_event_handle_t> waitEvents;
    std::vector<ze_image_region_t> imageRegions;
    std::vector<ze_copy_region_t> copyRegions;
    std::vector<uint64_t> kernelArguments;

  public:
    ze_result_t lastResult = ZE_RESULT_SUCCESS;
    // 0 disables implicit node creation; it is not the spec default of ze_graph_node_exp_desc_t::flags = 0
    ze_mutable_graph_node_exp_flags_t implicitGraphNodeFlags = 0u;
    std::unique_ptr<GraphNode> graphNode;
    bool graphNodeCreationEnabled = false;
};

template <CaptureApi api>
struct Closure {
    static constexpr bool isSupported = false;

    struct ApiArgs {
        template <typename ArgsT>
        ApiArgs(ArgsT...) {}

        ze_event_handle_t hSignalEvent = nullptr;
        uint32_t numWaitEvents = 0;
        ze_event_handle_t *phWaitEvents = nullptr;
    };

    Closure(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) {}

    ze_result_t instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const {
        DEBUG_BREAK_IF(true);
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }

    ze_result_t invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const {
        DEBUG_BREAK_IF(true);
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }
};

template <class ApiArgsT>
concept HasPhWaitEvents = requires(ApiArgsT &apiArgs) {
    apiArgs.phWaitEvents;
};

template <class ApiArgsT>
concept HasPhEvents = requires(ApiArgsT &apiArgs) {
    apiArgs.phEvents;
};

template <class ApiArgsT>
concept HasHSignalEvent = requires(ApiArgsT &apiArgs) {
    apiArgs.hSignalEvent;
};

template <CaptureApi api, typename... TArgs>
    requires HasPhWaitEvents<typename Closure<api>::ApiArgs>
inline std::span<ze_event_handle_t> getCommandsWaitEventsList(TArgs... args) {
    typename Closure<api>::ApiArgs structuredApiArgs{args...};
    return std::span<ze_event_handle_t>{structuredApiArgs.phWaitEvents, structuredApiArgs.numWaitEvents};
}

template <CaptureApi api, typename... TArgs>
    requires(HasPhEvents<typename Closure<api>::ApiArgs> && (false == HasPhWaitEvents<typename Closure<api>::ApiArgs>))
inline std::span<ze_event_handle_t> getCommandsWaitEventsList(TArgs... args) {
    typename Closure<api>::ApiArgs structuredApiArgs{args...};
    return std::span<ze_event_handle_t>{structuredApiArgs.phEvents, structuredApiArgs.numEvents};
}

template <CaptureApi api, typename... TArgs>
    requires(false == (HasPhEvents<typename Closure<api>::ApiArgs> || HasPhWaitEvents<typename Closure<api>::ApiArgs>))
inline std::span<ze_event_handle_t> getCommandsWaitEventsList(TArgs... args) {
    return std::span<ze_event_handle_t>{};
}

template <CaptureApi api, typename... TArgs>
    requires HasHSignalEvent<typename Closure<api>::ApiArgs>
inline ze_event_handle_t getCommandsSignalEvent(TArgs... args) {
    typename Closure<api>::ApiArgs structuredApiArgs{args...};
    return structuredApiArgs.hSignalEvent;
}

template <CaptureApi api, typename... TArgs>
    requires(api == CaptureApi::zeCommandListAppendSignalEvent || api == CaptureApi::zeCommandListAppendSignalEventWithParameters)
inline ze_event_handle_t getCommandsSignalEvent(TArgs... args) {
    typename Closure<api>::ApiArgs structuredApiArgs{args...};
    return structuredApiArgs.hEvent;
}

template <CaptureApi api, typename... TArgs>
    requires((false == HasHSignalEvent<typename Closure<api>::ApiArgs>) && (api != CaptureApi::zeCommandListAppendSignalEvent && api != CaptureApi::zeCommandListAppendSignalEventWithParameters))
inline ze_event_handle_t getCommandsSignalEvent(TArgs... args) {
    return nullptr;
}

template <CaptureApi api, typename IndirectArgsT, typename ExternalStorageT>
    requires HasPhWaitEvents<typename Closure<api>::ApiArgs>
inline auto getClosureWaitEventsList(const typename Closure<api>::ApiArgs &structuredApiArgs, IndirectArgsT &indirectArgs, ExternalStorageT &externalStorage) {
    return std::span{externalStorage.getEventsList(indirectArgs.waitEvents), structuredApiArgs.numWaitEvents};
}

template <CaptureApi api, typename IndirectArgsT, typename ExternalStorageT>
    requires(HasPhEvents<typename Closure<api>::ApiArgs> && (false == HasPhWaitEvents<typename Closure<api>::ApiArgs>))
inline auto getClosureWaitEventsList(const typename Closure<api>::ApiArgs &structuredApiArgs, IndirectArgsT &indirectArgs, ExternalStorageT &externalStorage) {
    return std::span{externalStorage.getEventsList(indirectArgs.waitEvents), structuredApiArgs.numEvents};
}

template <CaptureApi api, typename IndirectArgsT, typename ExternalStorageT>
    requires(false == (HasPhEvents<typename Closure<api>::ApiArgs> || HasPhWaitEvents<typename Closure<api>::ApiArgs>))
inline auto getClosureWaitEventsList(const typename Closure<api>::ApiArgs &structuredApiArgs, IndirectArgsT &indirectArgs, ExternalStorageT &externalStorage) {
    return std::span<ze_event_handle_t>{};
}

template <CaptureApi api>
    requires HasHSignalEvent<typename Closure<api>::ApiArgs>
inline ze_event_handle_t getClosureSignalEvent(const typename Closure<api>::ApiArgs &structuredApiArgs) {
    return structuredApiArgs.hSignalEvent;
}

template <CaptureApi api>
    requires(api == CaptureApi::zeCommandListAppendSignalEvent || api == CaptureApi::zeCommandListAppendSignalEventWithParameters)
inline ze_event_handle_t getClosureSignalEvent(const typename Closure<api>::ApiArgs &structuredApiArgs) {
    return structuredApiArgs.hEvent;
}

template <CaptureApi api>
    requires((false == HasHSignalEvent<typename Closure<api>::ApiArgs>) && (api != CaptureApi::zeCommandListAppendSignalEvent && api != CaptureApi::zeCommandListAppendSignalEventWithParameters))
inline ze_event_handle_t getClosureSignalEvent(const typename Closure<api>::ApiArgs &structuredApiArgs) {
    return nullptr;
}

template <class ApiArgsT>
concept HasPCommandId = requires(ApiArgsT &apiArgs) {
    apiArgs.pCommandId;
    requires std::same_as<std::remove_cvref_t<decltype(*apiArgs.desc)>, ze_mutable_command_id_exp_desc_t>;
};

template <class ApiArgsT>
concept HasPCommandIdExt = requires(ApiArgsT &apiArgs) {
    apiArgs.pCommandId;
    requires std::same_as<std::remove_cvref_t<decltype(*apiArgs.desc)>, ze_mutable_command_id_ext_desc_t>;
};

bool getGraphExternalWaitEventFlagFromPNext(const void *pNext);

template <CaptureApi api, typename... TArgs>
    requires(api == CaptureApi::zeCommandListAppendWaitOnEventsWithParameters)
inline bool getCommandsGraphExternalWaitFlag(TArgs... args) {
    typename Closure<api>::ApiArgs structuredApiArgs{args...};
    return getGraphExternalWaitEventFlagFromPNext(structuredApiArgs.pNext);
}

template <CaptureApi api, typename... TArgs>
    requires(api != CaptureApi::zeCommandListAppendWaitOnEventsWithParameters)
inline bool getCommandsGraphExternalWaitFlag(TArgs... args) {
    return false;
}

bool getGraphExternalSignalEventFlagFromPNext(const void *pNext);

template <CaptureApi api, typename... TArgs>
    requires(api == CaptureApi::zeCommandListAppendSignalEventWithParameters)
inline bool getCommandsGraphExternalSignalFlag(TArgs... args) {
    typename Closure<api>::ApiArgs structuredApiArgs{args...};
    return getGraphExternalSignalEventFlagFromPNext(structuredApiArgs.pNext);
}

template <CaptureApi api, typename... TArgs>
    requires(api != CaptureApi::zeCommandListAppendSignalEventWithParameters)
inline bool getCommandsGraphExternalSignalFlag(TArgs... args) {
    return false;
}

template <CaptureApi api>
concept IsGraphNodeDescriptorApi = (api == CaptureApi::zeCommandListAppendLaunchKernelWithParameters) ||
                                   (api == CaptureApi::zeCommandListAppendLaunchKernelWithArguments);

template <CaptureApi api>
concept IsGraphNodeCreatingApi = IsGraphNodeDescriptorApi<api> ||
                                 (api == CaptureApi::zeCommandListAppendLaunchKernel) ||
                                 (api == CaptureApi::zeCommandListAppendLaunchCooperativeKernel);

inline constexpr ze_mutable_graph_node_exp_flags_t allMutableGraphNodeFlagsExceptKernelInstruction = ZE_MUTABLE_GRAPH_NODE_EXP_FLAG_KERNEL_ARGUMENT |
                                                                                                     ZE_MUTABLE_GRAPH_NODE_EXP_FLAG_GROUP_COUNT |
                                                                                                     ZE_MUTABLE_GRAPH_NODE_EXP_FLAG_GROUP_SIZE |
                                                                                                     ZE_MUTABLE_GRAPH_NODE_EXP_FLAG_GLOBAL_OFFSET |
                                                                                                     ZE_MUTABLE_GRAPH_NODE_EXP_FLAG_SIGNAL_EVENT |
                                                                                                     ZE_MUTABLE_GRAPH_NODE_EXP_FLAG_WAIT_EVENTS;

inline ze_mutable_graph_node_exp_flags_t resolveGraphNodeFlags(ze_mutable_graph_node_exp_flags_t flags) {
    if (0u == flags) {
        return allMutableGraphNodeFlagsExceptKernelInstruction;
    }
    return flags;
}

bool isGraphNodeDescriptorPresent(const void *pNext);
bool areGraphNodeDescriptorFlagsSupported(ze_command_list_handle_t hCommandList, const void *pNext);
void updateGraphNodeReferences(ze_graph_node_handle_t graphNodeHandle, ze_group_count_t *groupCounts, ze_group_size_t *groupSizes);

struct CapturedLaunchKernelState {
    CapturedLaunchKernelState() = default;
    ~CapturedLaunchKernelState();

    CapturedLaunchKernelState(const CapturedLaunchKernelState &) = delete;
    CapturedLaunchKernelState &operator=(const CapturedLaunchKernelState &) = delete;
    CapturedLaunchKernelState(CapturedLaunchKernelState &&) = delete;
    CapturedLaunchKernelState &operator=(CapturedLaunchKernelState &&) = delete;

    void *clonedPNext = nullptr;
    std::vector<ze_kernel_handle_t> kernelGroup; // the cloned kernel group descriptor points here, not to the application's array
    ze_graph_node_handle_t graphNodeHandle = nullptr;
    ze_group_count_t groupCounts = {};
};

static_assert(NEO::NonCopyableAndNonMovable<CapturedLaunchKernelState>);

template <CaptureApi api, typename... TArgs>
    requires IsGraphNodeDescriptorApi<api>
inline bool isCommandsGraphNodeDescriptorPresent(TArgs... args) {
    typename Closure<api>::ApiArgs structuredApiArgs{args...};
    return isGraphNodeDescriptorPresent(structuredApiArgs.pNext);
}

template <CaptureApi api, typename... TArgs>
    requires(false == IsGraphNodeDescriptorApi<api>)
inline bool isCommandsGraphNodeDescriptorPresent(TArgs... args) {
    return false;
}

template <CaptureApi api, typename... TArgs>
    requires IsGraphNodeDescriptorApi<api>
inline bool areCommandsGraphNodeDescriptorFlagsSupported(TArgs... args) {
    typename Closure<api>::ApiArgs structuredApiArgs{args...};
    return areGraphNodeDescriptorFlagsSupported(structuredApiArgs.hCommandList, structuredApiArgs.pNext);
}

template <CaptureApi api, typename... TArgs>
    requires(false == IsGraphNodeDescriptorApi<api>)
inline bool areCommandsGraphNodeDescriptorFlagsSupported(TArgs... args) {
    return true;
}

struct IndirectArgsWithWaitEvents {
    IndirectArgsWithWaitEvents() = default;
    template <typename ApiArgsT>
        requires HasPhWaitEvents<ApiArgsT>
    IndirectArgsWithWaitEvents(const ApiArgsT &apiArgs, ClosureExternalStorage &externalStorage) {
        waitEvents = externalStorage.registerEventsList(apiArgs.phWaitEvents, apiArgs.phWaitEvents + apiArgs.numWaitEvents);
        externalStorage.lastResult = ZE_RESULT_SUCCESS;
    }

    template <typename ApiArgsT>
        requires(HasPhEvents<ApiArgsT> && (false == HasPhWaitEvents<ApiArgsT>))
    IndirectArgsWithWaitEvents(const ApiArgsT &apiArgs, ClosureExternalStorage &externalStorage) {
        waitEvents = externalStorage.registerEventsList(apiArgs.phEvents, apiArgs.phEvents + apiArgs.numEvents);
        externalStorage.lastResult = ZE_RESULT_SUCCESS;
    }

    ClosureExternalStorage::EventsListId waitEvents = ClosureExternalStorage::invalidEventsListId;
};

struct EmptyIndirectArgs {
    template <typename ApiArgsT>
    EmptyIndirectArgs(const ApiArgsT &apiArgs, ClosureExternalStorage &externalStorage) {
        externalStorage.lastResult = ZE_RESULT_SUCCESS;
    }
};

struct GetNextCommandIdIndirectArgs {
    template <typename ApiArgsT>
        requires HasPCommandId<ApiArgsT>
    GetNextCommandIdIndirectArgs(const ApiArgsT &apiArgs, ClosureExternalStorage &externalStorage) {
        if (apiArgs.desc) {
            UNRECOVERABLE_IF(apiArgs.desc->pNext != nullptr);
            this->desc = *apiArgs.desc;
        }
        if (apiArgs.pCommandId) {
            this->commandId = *apiArgs.pCommandId;
        }
        externalStorage.lastResult = ZE_RESULT_SUCCESS;
    }

    ze_mutable_command_id_exp_desc_t desc{};
    uint64_t commandId = 0;
};

struct GetNextCommandIdIndirectArgsExt {
    template <typename ApiArgsT>
        requires HasPCommandIdExt<ApiArgsT>
    GetNextCommandIdIndirectArgsExt(const ApiArgsT &apiArgs, ClosureExternalStorage &externalStorage) {
        if (apiArgs.desc) {
            UNRECOVERABLE_IF(apiArgs.desc->pNext != nullptr);
            this->desc = *apiArgs.desc;
        }
        if (apiArgs.pCommandId) {
            this->commandId = *apiArgs.pCommandId;
        }
        externalStorage.lastResult = ZE_RESULT_SUCCESS;
    }

    ze_mutable_command_id_ext_desc_t desc{};
    uint64_t commandId = 0;
};

template <>
struct Closure<CaptureApi::NoopedCommandListFailedFunction> {
    static constexpr bool isSupported = true;

    struct ApiArgs {
        ze_command_list_handle_t hCommandList;
        const char *failedFunctionName;
    } apiArgs;

    struct IndirectArgs {
        IndirectArgs(const Closure::ApiArgs &apiArgs, ClosureExternalStorage &externalStorage)
            : failureResult(externalStorage.lastResult) {}
        ze_result_t failureResult;
    } indirectArgs;

    Closure(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : apiArgs(apiArgs), indirectArgs(apiArgs, externalStorage) {}

    ze_result_t instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const {
        return ZE_RESULT_SUCCESS;
    }
    ze_result_t invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const {
        return ZE_RESULT_SUCCESS;
    }
};

template <>
struct Closure<CaptureApi::zeCommandListAppendMemoryCopy> {
    static constexpr bool isSupported = true;

    struct ApiArgs {
        ze_command_list_handle_t hCommandList;
        void *dstptr;
        const void *srcptr;
        size_t size;
        ze_event_handle_t hSignalEvent;
        uint32_t numWaitEvents;
        ze_event_handle_t *phWaitEvents;
    } apiArgs;

    using IndirectArgs = IndirectArgsWithWaitEvents;
    IndirectArgs indirectArgs;

    Closure(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : apiArgs(apiArgs), indirectArgs(apiArgs, externalStorage) {}

    ze_result_t instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const;
    ze_result_t invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const;
};

template <>
struct Closure<CaptureApi::zeCommandListAppendBarrier> {
    static constexpr bool isSupported = true;

    struct ApiArgs {
        ze_command_list_handle_t hCommandList;
        ze_event_handle_t hSignalEvent;
        uint32_t numWaitEvents;
        ze_event_handle_t *phWaitEvents;
    } apiArgs;

    using IndirectArgs = IndirectArgsWithWaitEvents;
    IndirectArgs indirectArgs;

    Closure(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : apiArgs(apiArgs), indirectArgs(apiArgs, externalStorage) {}

    ze_result_t instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const;
    ze_result_t invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const;
};

template <>
struct Closure<CaptureApi::zeCommandListAppendWaitOnEvents> {
    static constexpr bool isSupported = true;

    struct ApiArgs {
        ze_command_list_handle_t hCommandList;
        uint32_t numEvents;
        ze_event_handle_t *phEvents;
    } apiArgs;

    using IndirectArgs = IndirectArgsWithWaitEvents;
    IndirectArgs indirectArgs;

    Closure(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : apiArgs(apiArgs), indirectArgs(apiArgs, externalStorage) {}

    ze_result_t instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const;
    ze_result_t invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const;
};

template <>
struct Closure<CaptureApi::zeCommandListAppendWaitOnEventsWithParameters> {
    static constexpr bool isSupported = true;

    struct ApiArgs {
        ze_command_list_handle_t hCommandList;
        const void *pNext;
        uint32_t numEvents;
        ze_event_handle_t *phEvents;
    } apiArgs;

    struct IndirectArgs : IndirectArgsWithWaitEvents {
        IndirectArgs(const Closure::ApiArgs &apiArgs, ClosureExternalStorage &externalStorage);
        IndirectArgs(IndirectArgs &&other) noexcept
            : IndirectArgsWithWaitEvents(std::move(static_cast<IndirectArgsWithWaitEvents &>(other))),
              clonedPNext(std::exchange(other.clonedPNext, nullptr)),
              isGraphExternalFlagSet(other.isGraphExternalFlagSet) {
        }
        IndirectArgs &operator=(IndirectArgs &&other) noexcept;
        ~IndirectArgs();
        void *clonedPNext = nullptr;
        bool isGraphExternalFlagSet = false;
    } indirectArgs;

    Closure(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : apiArgs(apiArgs), indirectArgs(apiArgs, externalStorage) {}

    ze_result_t instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const;
    ze_result_t invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const;
};

template <>
struct Closure<CaptureApi::zeCommandListAppendWriteGlobalTimestamp> {
    static constexpr bool isSupported = true;

    struct ApiArgs {
        ze_command_list_handle_t hCommandList;
        uint64_t *dstptr;
        ze_event_handle_t hSignalEvent;
        uint32_t numWaitEvents;
        ze_event_handle_t *phWaitEvents;
    } apiArgs;

    using IndirectArgs = IndirectArgsWithWaitEvents;
    IndirectArgs indirectArgs;

    Closure(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : apiArgs(apiArgs), indirectArgs(apiArgs, externalStorage) {}

    ze_result_t instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const;
    ze_result_t invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const;
};

template <>
struct Closure<CaptureApi::zeCommandListAppendMemoryRangesBarrier> {
    static constexpr bool isSupported = true;

    struct ApiArgs {
        ze_command_list_handle_t hCommandList;
        uint32_t numRanges;
        const size_t *pRangeSizes;
        const void **pRanges;
        ze_event_handle_t hSignalEvent;
        uint32_t numWaitEvents;
        ze_event_handle_t *phWaitEvents;
    } apiArgs;

    struct IndirectArgs : IndirectArgsWithWaitEvents {
        IndirectArgs(const Closure::ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : IndirectArgsWithWaitEvents(apiArgs, externalStorage) {
            rangeSizes.resize(apiArgs.numRanges);
            ranges.resize(apiArgs.numRanges);
            std::copy_n(apiArgs.pRangeSizes, apiArgs.numRanges, rangeSizes.begin());
            std::copy_n(apiArgs.pRanges, apiArgs.numRanges, ranges.begin());
        }
        StackVec<size_t, 1> rangeSizes;
        StackVec<const void *, 1> ranges;
    } indirectArgs;

    Closure(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : apiArgs(apiArgs), indirectArgs(apiArgs, externalStorage) {}

    ze_result_t instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const;
    ze_result_t invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const;
};

template <>
struct Closure<CaptureApi::zeCommandListAppendMemoryFill> {
    static constexpr bool isSupported = true;

    struct ApiArgs {
        ze_command_list_handle_t hCommandList;
        void *ptr;
        const void *pattern;
        size_t patternSize;
        size_t size;
        ze_event_handle_t hSignalEvent;
        uint32_t numWaitEvents;
        ze_event_handle_t *phWaitEvents;
    } apiArgs;

    struct IndirectArgs : IndirectArgsWithWaitEvents {
        IndirectArgs(const Closure::ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : IndirectArgsWithWaitEvents(apiArgs, externalStorage) {
            pattern.resize(apiArgs.patternSize);
            memcpy_s(pattern.data(), pattern.size(), apiArgs.pattern, apiArgs.patternSize);
        }
        StackVec<uint8_t, 16> pattern;
    } indirectArgs;

    Closure(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : apiArgs(apiArgs), indirectArgs(apiArgs, externalStorage) {}

    ze_result_t instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const;
    ze_result_t invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const;
};

template <>
struct Closure<CaptureApi::zeCommandListAppendMemoryCopyRegion> {
    static constexpr bool isSupported = true;

    struct ApiArgs {
        ze_command_list_handle_t hCommandList;
        void *dstptr;
        const ze_copy_region_t *dstRegion;
        uint32_t dstPitch;
        uint32_t dstSlicePitch;
        const void *srcptr;
        const ze_copy_region_t *srcRegion;
        uint32_t srcPitch;
        uint32_t srcSlicePitch;
        ze_event_handle_t hSignalEvent;
        uint32_t numWaitEvents;
        ze_event_handle_t *phWaitEvents;
    } apiArgs;

    struct IndirectArgs : IndirectArgsWithWaitEvents {
        IndirectArgs(const Closure::ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : IndirectArgsWithWaitEvents(apiArgs, externalStorage) {
            dstRegion = externalStorage.registerCopyRegion(apiArgs.dstRegion);
            srcRegion = externalStorage.registerCopyRegion(apiArgs.srcRegion);
        }
        ClosureExternalStorage::CopyRegionId dstRegion;
        ClosureExternalStorage::CopyRegionId srcRegion;
    } indirectArgs;

    Closure(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : apiArgs(apiArgs), indirectArgs(apiArgs, externalStorage) {}

    ze_result_t instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const;
    ze_result_t invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const;
};

template <>
struct Closure<CaptureApi::zeCommandListAppendMemoryCopyFromContext> {
    static constexpr bool isSupported = true;

    struct ApiArgs {
        ze_command_list_handle_t hCommandList;
        void *dstptr;
        ze_context_handle_t hContextSrc;
        const void *srcptr;
        size_t size;
        ze_event_handle_t hSignalEvent;
        uint32_t numWaitEvents;
        ze_event_handle_t *phWaitEvents;
    } apiArgs;

    using IndirectArgs = IndirectArgsWithWaitEvents;
    IndirectArgs indirectArgs;

    Closure(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : apiArgs(apiArgs), indirectArgs(apiArgs, externalStorage) {}

    ze_result_t instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const;
    ze_result_t invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const;
};

template <>
struct Closure<CaptureApi::zeCommandListAppendImageCopy> {
    static constexpr bool isSupported = true;

    struct ApiArgs {
        ze_command_list_handle_t hCommandList;
        ze_image_handle_t hDstImage;
        ze_image_handle_t hSrcImage;
        ze_event_handle_t hSignalEvent;
        uint32_t numWaitEvents;
        ze_event_handle_t *phWaitEvents;
    } apiArgs;

    using IndirectArgs = IndirectArgsWithWaitEvents;
    IndirectArgs indirectArgs;

    Closure(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : apiArgs(apiArgs), indirectArgs(apiArgs, externalStorage) {}

    ze_result_t instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const;
    ze_result_t invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const;
};

template <>
struct Closure<CaptureApi::zeCommandListAppendImageCopyRegion> {
    static constexpr bool isSupported = true;

    struct ApiArgs {
        ze_command_list_handle_t hCommandList;
        ze_image_handle_t hDstImage;
        ze_image_handle_t hSrcImage;
        const ze_image_region_t *pDstRegion;
        const ze_image_region_t *pSrcRegion;
        ze_event_handle_t hSignalEvent;
        uint32_t numWaitEvents;
        ze_event_handle_t *phWaitEvents;
    } apiArgs;

    struct IndirectArgs : IndirectArgsWithWaitEvents {
        IndirectArgs(const Closure::ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : IndirectArgsWithWaitEvents(apiArgs, externalStorage) {
            dstRegion = externalStorage.registerImageRegion(apiArgs.pDstRegion);
            srcRegion = externalStorage.registerImageRegion(apiArgs.pSrcRegion);
        }
        ClosureExternalStorage::ImageRegionId dstRegion;
        ClosureExternalStorage::ImageRegionId srcRegion;
    } indirectArgs;

    Closure(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : apiArgs(apiArgs), indirectArgs(apiArgs, externalStorage) {}

    ze_result_t instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const;
    ze_result_t invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const;
};

template <>
struct Closure<CaptureApi::zeCommandListAppendImageCopyToMemory> {
    static constexpr bool isSupported = true;

    struct ApiArgs {
        ze_command_list_handle_t hCommandList;
        void *dstptr;
        ze_image_handle_t hSrcImage;
        const ze_image_region_t *pSrcRegion;
        ze_event_handle_t hSignalEvent;
        uint32_t numWaitEvents;
        ze_event_handle_t *phWaitEvents;
    } apiArgs;

    struct IndirectArgs : IndirectArgsWithWaitEvents {
        IndirectArgs(const Closure::ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : IndirectArgsWithWaitEvents(apiArgs, externalStorage) {
            srcRegion = externalStorage.registerImageRegion(apiArgs.pSrcRegion);
        }
        ClosureExternalStorage::ImageRegionId srcRegion;
    } indirectArgs;

    Closure(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : apiArgs(apiArgs), indirectArgs(apiArgs, externalStorage) {}

    ze_result_t instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const;
    ze_result_t invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const;
};

template <>
struct Closure<CaptureApi::zeCommandListAppendImageCopyFromMemory> {
    static constexpr bool isSupported = true;

    struct ApiArgs {
        ze_command_list_handle_t hCommandList;
        ze_image_handle_t hDstImage;
        const void *srcptr;
        const ze_image_region_t *pDstRegion;
        ze_event_handle_t hSignalEvent;
        uint32_t numWaitEvents;
        ze_event_handle_t *phWaitEvents;
    } apiArgs;

    struct IndirectArgs : IndirectArgsWithWaitEvents {
        IndirectArgs(const Closure::ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : IndirectArgsWithWaitEvents(apiArgs, externalStorage) {
            dstRegion = externalStorage.registerImageRegion(apiArgs.pDstRegion);
        }
        ClosureExternalStorage::ImageRegionId dstRegion;
    } indirectArgs;

    Closure(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : apiArgs(apiArgs), indirectArgs(apiArgs, externalStorage) {}

    ze_result_t instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const;
    ze_result_t invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const;
};

template <>
struct Closure<CaptureApi::zeCommandListAppendMemoryPrefetch> {
    static constexpr bool isSupported = true;

    struct ApiArgs {
        ze_command_list_handle_t hCommandList;
        const void *ptr;
        size_t size;
    } apiArgs;

    using IndirectArgs = EmptyIndirectArgs;
    IndirectArgs indirectArgs;

    Closure(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : apiArgs(apiArgs), indirectArgs(apiArgs, externalStorage) {}

    ze_result_t instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const;
    ze_result_t invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const;
};

template <>
struct Closure<CaptureApi::zeCommandListAppendMemAdvise> {
    static constexpr bool isSupported = true;

    struct ApiArgs {
        ze_command_list_handle_t hCommandList;
        ze_device_handle_t hDevice;
        const void *ptr;
        size_t size;
        ze_memory_advice_t advice;
    } apiArgs;

    using IndirectArgs = EmptyIndirectArgs;
    IndirectArgs indirectArgs;

    Closure(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : apiArgs(apiArgs), indirectArgs(apiArgs, externalStorage) {}

    ze_result_t instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const;
    ze_result_t invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const;
};

template <>
struct Closure<CaptureApi::zeCommandListAppendSignalEvent> {
    static constexpr bool isSupported = true;

    struct ApiArgs {
        ze_command_list_handle_t hCommandList;
        ze_event_handle_t hEvent;
    } apiArgs;

    using IndirectArgs = EmptyIndirectArgs;
    IndirectArgs indirectArgs;

    Closure(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : apiArgs(apiArgs), indirectArgs(apiArgs, externalStorage) {}

    ze_result_t instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const;
    ze_result_t invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const;
};

template <>
struct Closure<CaptureApi::zeCommandListAppendSignalEventWithParameters> {
    static constexpr bool isSupported = true;

    struct ApiArgs {
        ze_command_list_handle_t hCommandList;
        const void *pNext;
        ze_event_handle_t hEvent;
    } apiArgs;

    struct IndirectArgs : EmptyIndirectArgs {
        IndirectArgs(const Closure::ApiArgs &apiArgs, ClosureExternalStorage &externalStorage);
        IndirectArgs(IndirectArgs &&other) noexcept
            : EmptyIndirectArgs(std::move(static_cast<EmptyIndirectArgs &>(other))),
              clonedPNext(std::exchange(other.clonedPNext, nullptr)),
              isGraphExternalFlagSet(other.isGraphExternalFlagSet) {
        }
        IndirectArgs &operator=(IndirectArgs &&other) noexcept;
        ~IndirectArgs();
        void *clonedPNext = nullptr;
        bool isGraphExternalFlagSet = false;
    } indirectArgs;

    Closure(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : apiArgs(apiArgs), indirectArgs(apiArgs, externalStorage) {}

    ze_result_t instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const;
    ze_result_t invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const;
};

template <>
struct Closure<CaptureApi::zeCommandListAppendEventReset> {
    static constexpr bool isSupported = true;

    struct ApiArgs {
        ze_command_list_handle_t hCommandList;
        ze_event_handle_t hEvent;
    } apiArgs;

    using IndirectArgs = EmptyIndirectArgs;
    IndirectArgs indirectArgs;

    Closure(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : apiArgs(apiArgs), indirectArgs(apiArgs, externalStorage) {}

    ze_result_t instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const;
    ze_result_t invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const;
};

template <>
struct Closure<CaptureApi::zeCommandListAppendQueryKernelTimestamps> {
    static constexpr bool isSupported = true;

    struct ApiArgs {
        ze_command_list_handle_t hCommandList;
        uint32_t numEvents;
        ze_event_handle_t *phEvents;
        void *dstptr;
        const size_t *pOffsets;
        ze_event_handle_t hSignalEvent;
        uint32_t numWaitEvents;
        ze_event_handle_t *phWaitEvents;
    } apiArgs;

    struct IndirectArgs : IndirectArgsWithWaitEvents {
        IndirectArgs(const Closure::ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : IndirectArgsWithWaitEvents(apiArgs, externalStorage) {
            events.resize(apiArgs.numEvents);
            std::copy_n(apiArgs.phEvents, apiArgs.numEvents, events.begin());
        }

        StackVec<ze_event_handle_t, 1> events;
    } indirectArgs;

    Closure(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : apiArgs(apiArgs), indirectArgs(apiArgs, externalStorage) {}

    ze_result_t instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const;
    ze_result_t invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const;
};

template <>
struct Closure<CaptureApi::zeCommandListAppendSignalExternalSemaphoreExt> {
    static constexpr bool isSupported = true;

    struct ApiArgs {
        ze_command_list_handle_t hCommandList;
        uint32_t numSemaphores;
        ze_external_semaphore_ext_handle_t *phSemaphores;
        ze_external_semaphore_signal_params_ext_t *signalParams;
        ze_event_handle_t hSignalEvent;
        uint32_t numWaitEvents;
        ze_event_handle_t *phWaitEvents;
    } apiArgs;

    struct IndirectArgs : IndirectArgsWithWaitEvents {
        IndirectArgs(const Closure::ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : IndirectArgsWithWaitEvents(apiArgs, externalStorage) {
            semaphores.resize(apiArgs.numSemaphores);
            std::copy_n(apiArgs.phSemaphores, apiArgs.numSemaphores, semaphores.begin());
            signalParams = *apiArgs.signalParams;
        }
        StackVec<ze_external_semaphore_ext_handle_t, 1> semaphores;
        ze_external_semaphore_signal_params_ext_t signalParams;
    } indirectArgs;

    Closure(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : apiArgs(apiArgs), indirectArgs(apiArgs, externalStorage) {}

    ze_result_t instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const;
    ze_result_t invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const;
};

template <>
struct Closure<CaptureApi::zeCommandListAppendWaitExternalSemaphoreExt> {
    static constexpr bool isSupported = true;

    struct ApiArgs {
        ze_command_list_handle_t hCommandList;
        uint32_t numSemaphores;
        ze_external_semaphore_ext_handle_t *phSemaphores;
        ze_external_semaphore_wait_params_ext_t *waitParams;
        ze_event_handle_t hSignalEvent;
        uint32_t numWaitEvents;
        ze_event_handle_t *phWaitEvents;
    } apiArgs;

    struct IndirectArgs : IndirectArgsWithWaitEvents {
        IndirectArgs(const Closure::ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : IndirectArgsWithWaitEvents(apiArgs, externalStorage) {
            semaphores.resize(apiArgs.numSemaphores);
            std::copy_n(apiArgs.phSemaphores, apiArgs.numSemaphores, semaphores.begin());
            waitParams = *apiArgs.waitParams;
        }
        StackVec<ze_external_semaphore_ext_handle_t, 1> semaphores;
        ze_external_semaphore_wait_params_ext_t waitParams;
    } indirectArgs;

    Closure(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : apiArgs(apiArgs), indirectArgs(apiArgs, externalStorage) {}

    ze_result_t instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const;
    ze_result_t invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const;
};

template <>
struct Closure<CaptureApi::zeCommandListAppendImageCopyToMemoryExt> {
    static constexpr bool isSupported = true;

    struct ApiArgs {
        ze_command_list_handle_t hCommandList;
        void *dstptr;
        ze_image_handle_t hSrcImage;
        const ze_image_region_t *pSrcRegion;
        uint32_t destRowPitch;
        uint32_t destSlicePitch;
        ze_event_handle_t hSignalEvent;
        uint32_t numWaitEvents;
        ze_event_handle_t *phWaitEvents;
    } apiArgs;

    struct IndirectArgs : IndirectArgsWithWaitEvents {
        IndirectArgs(const Closure::ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : IndirectArgsWithWaitEvents(apiArgs, externalStorage) {
            srcRegion = externalStorage.registerImageRegion(apiArgs.pSrcRegion);
        }
        ClosureExternalStorage::ImageRegionId srcRegion;
    } indirectArgs;

    Closure(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : apiArgs(apiArgs), indirectArgs(apiArgs, externalStorage) {}

    ze_result_t instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const;
    ze_result_t invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const;
};

template <>
struct Closure<CaptureApi::zeCommandListAppendImageCopyFromMemoryExt> {
    static constexpr bool isSupported = true;

    struct ApiArgs {
        ze_command_list_handle_t hCommandList;
        ze_image_handle_t hDstImage;
        const void *srcptr;
        const ze_image_region_t *pDstRegion;
        uint32_t srcRowPitch;
        uint32_t srcSlicePitch;
        ze_event_handle_t hSignalEvent;
        uint32_t numWaitEvents;
        ze_event_handle_t *phWaitEvents;
    } apiArgs;

    struct IndirectArgs : IndirectArgsWithWaitEvents {
        IndirectArgs(const Closure::ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : IndirectArgsWithWaitEvents(apiArgs, externalStorage) {
            dstRegion = externalStorage.registerImageRegion(apiArgs.pDstRegion);
        }
        ClosureExternalStorage::ImageRegionId dstRegion;
    } indirectArgs;

    Closure(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : apiArgs(apiArgs), indirectArgs(apiArgs, externalStorage) {}

    ze_result_t instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const;
    ze_result_t invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const;
};

template <>
struct Closure<CaptureApi::zeCommandListAppendLaunchKernel> {
    inline static constexpr bool isSupported = true;

    struct ApiArgs {
        ze_command_list_handle_t hCommandList;
        ze_kernel_handle_t kernelHandle;
        const ze_group_count_t *launchKernelArgs;
        ze_event_handle_t hSignalEvent;
        uint32_t numWaitEvents;
        ze_event_handle_t *phWaitEvents;
    } apiArgs;

    struct IndirectArgs : IndirectArgsWithWaitEvents {
        IndirectArgs(const Closure::ApiArgs &apiArgs, ClosureExternalStorage &externalStorage);
        ze_group_count_t launchKernelArgs;
        std::unique_ptr<KernelImp> capturedKernel;
        std::unique_ptr<CapturedLaunchKernelState> capturedLaunchKernelState;
    } indirectArgs;

    Closure(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : apiArgs(apiArgs), indirectArgs(apiArgs, externalStorage) {}

    ze_result_t instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const;
    ze_result_t invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const;

    auto getGroupCounts() -> ze_group_count_t & {
        return const_cast<ze_group_count_t &>(std::as_const(*this).getGroupCounts());
    }

    auto getGroupCounts() const -> const ze_group_count_t & {
        const auto *state = this->indirectArgs.capturedLaunchKernelState.get();
        return (nullptr != state) ? state->groupCounts : this->indirectArgs.launchKernelArgs;
    }
};

template <>
struct Closure<CaptureApi::zeCommandListAppendLaunchCooperativeKernel> {
    inline static constexpr bool isSupported = true;

    struct ApiArgs {
        ze_command_list_handle_t hCommandList;
        ze_kernel_handle_t kernelHandle;
        const ze_group_count_t *launchKernelArgs;
        ze_event_handle_t hSignalEvent;
        uint32_t numWaitEvents;
        ze_event_handle_t *phWaitEvents;
    } apiArgs;

    struct IndirectArgs : IndirectArgsWithWaitEvents {
        IndirectArgs(const Closure::ApiArgs &apiArgs, ClosureExternalStorage &externalStorage);
        ze_group_count_t launchKernelArgs;
        std::unique_ptr<KernelImp> capturedKernel;
        std::unique_ptr<CapturedLaunchKernelState> capturedLaunchKernelState;
    } indirectArgs;

    Closure(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : apiArgs(apiArgs), indirectArgs(apiArgs, externalStorage) {}

    ze_result_t instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const;
    ze_result_t invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const;

    auto getGroupCounts() -> ze_group_count_t & {
        return const_cast<ze_group_count_t &>(std::as_const(*this).getGroupCounts());
    }

    auto getGroupCounts() const -> const ze_group_count_t & {
        const auto *state = this->indirectArgs.capturedLaunchKernelState.get();
        return (nullptr != state) ? state->groupCounts : this->indirectArgs.launchKernelArgs;
    }
};

template <>
struct Closure<CaptureApi::zeCommandListAppendLaunchKernelIndirect> {
    inline static constexpr bool isSupported = true;

    struct ApiArgs {
        ze_command_list_handle_t hCommandList;
        ze_kernel_handle_t kernelHandle;
        const ze_group_count_t *launchArgsBuffer;
        ze_event_handle_t hSignalEvent;
        uint32_t numWaitEvents;
        ze_event_handle_t *phWaitEvents;
    } apiArgs;

    struct IndirectArgs : IndirectArgsWithWaitEvents {
        IndirectArgs(const Closure::ApiArgs &apiArgs, ClosureExternalStorage &externalStorage);
        std::unique_ptr<KernelImp> capturedKernel;
    } indirectArgs;

    Closure(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : apiArgs(apiArgs), indirectArgs(apiArgs, externalStorage) {}

    ze_result_t instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const;
    ze_result_t invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const;
};

template <>
struct Closure<CaptureApi::zeCommandListAppendLaunchMultipleKernelsIndirect> {
    inline static constexpr bool isSupported = true;

    struct ApiArgs {
        ze_command_list_handle_t hCommandList;
        uint32_t numKernels;
        ze_kernel_handle_t *phKernels;
        const uint32_t *pCountBuffer;
        const ze_group_count_t *launchArgsBuffer;
        ze_event_handle_t hSignalEvent;
        uint32_t numWaitEvents;
        ze_event_handle_t *phWaitEvents;
    } apiArgs;

    struct IndirectArgs : IndirectArgsWithWaitEvents {
        IndirectArgs(const Closure::ApiArgs &apiArgs, ClosureExternalStorage &externalStorage);
        std::vector<std::unique_ptr<KernelImp>> capturedKernels;
    } indirectArgs;

    Closure(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : apiArgs(apiArgs), indirectArgs(apiArgs, externalStorage) {}

    ze_result_t instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const;
    ze_result_t invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const;
};

template <>
struct Closure<CaptureApi::zeCommandListAppendLaunchKernelWithParameters> {
    inline static constexpr bool isSupported = true;

    struct ApiArgs {
        ze_command_list_handle_t hCommandList;
        ze_kernel_handle_t kernelHandle;
        const ze_group_count_t *pGroupCounts;
        const void *pNext;
        ze_event_handle_t hSignalEvent;
        uint32_t numWaitEvents;
        ze_event_handle_t *phWaitEvents;
    } apiArgs;

    struct IndirectArgs : IndirectArgsWithWaitEvents {
        IndirectArgs(const Closure::ApiArgs &apiArgs, ClosureExternalStorage &externalStorage);
        ze_group_count_t groupCounts;
        std::unique_ptr<KernelImp> capturedKernel;
        std::unique_ptr<CapturedLaunchKernelState> capturedLaunchKernelState;
    } indirectArgs;

    Closure(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : apiArgs(apiArgs), indirectArgs(apiArgs, externalStorage) {
        this->linkGraphNode();
    }
    Closure(Closure &&other) noexcept : apiArgs(other.apiArgs), indirectArgs(std::move(other.indirectArgs)) {
        this->linkGraphNode();
    }
    Closure &operator=(Closure &&other) noexcept {
        if (this != &other) {
            this->apiArgs = other.apiArgs;
            this->indirectArgs = std::move(other.indirectArgs);
            this->linkGraphNode();
        }
        return *this;
    }

    struct CurrentLaunchState {
        ze_kernel_handle_t kernelHandle;
        ze_group_count_t groupCounts;
    };

    auto linkGraphNode() -> void {
        if (const auto *state = this->indirectArgs.capturedLaunchKernelState.get(); (nullptr != state) && (nullptr != state->graphNodeHandle)) {
            updateGraphNodeReferences(state->graphNodeHandle, &this->indirectArgs.groupCounts, nullptr);
        }
    }

    auto getCurrentLaunchState() const -> CurrentLaunchState;

    ze_result_t instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const;
    ze_result_t invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const;
};

template <>
struct Closure<CaptureApi::zeCommandListAppendLaunchKernelWithArguments> {
    inline static constexpr bool isSupported = true;

    struct ApiArgs {
        ze_command_list_handle_t hCommandList;
        ze_kernel_handle_t kernelHandle;
        ze_group_count_t groupCounts = {0, 0, 0};
        ze_group_size_t groupSizes = {0, 0, 0};
        void **pArguments;
        const void *pNext;
        ze_event_handle_t hSignalEvent;
        uint32_t numWaitEvents;
        ze_event_handle_t *phWaitEvents;
    } apiArgs;

    struct IndirectArgs : IndirectArgsWithWaitEvents {
        IndirectArgs(const Closure::ApiArgs &apiArgs, ClosureExternalStorage &externalStorage);
        ClosureExternalStorage::KernelArgumentsId argumentsId = ClosureExternalStorage::invalidKernelArgumentsId;
        std::unique_ptr<KernelImp> capturedKernel;
        std::unique_ptr<CapturedLaunchKernelState> capturedLaunchKernelState;
    } indirectArgs;

    Closure(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : apiArgs(apiArgs), indirectArgs(apiArgs, externalStorage) {
        this->linkGraphNode();
    }
    Closure(Closure &&other) noexcept : apiArgs(other.apiArgs), indirectArgs(std::move(other.indirectArgs)) {
        this->linkGraphNode();
    }
    Closure &operator=(Closure &&other) noexcept {
        if (this != &other) {
            this->apiArgs = other.apiArgs;
            this->indirectArgs = std::move(other.indirectArgs);
            this->linkGraphNode();
        }
        return *this;
    }

    struct CurrentLaunchState {
        ze_kernel_handle_t kernelHandle;
        ze_group_count_t groupCounts;
        ze_group_size_t groupSizes;
        ClosureExternalStorage::KernelArguments arguments;
    };

    auto linkGraphNode() -> void {
        if (const auto *state = this->indirectArgs.capturedLaunchKernelState.get(); (nullptr != state) && (nullptr != state->graphNodeHandle)) {
            updateGraphNodeReferences(state->graphNodeHandle, &this->apiArgs.groupCounts, &this->apiArgs.groupSizes);
        }
    }

    auto getCurrentLaunchState(ClosureExternalStorage &externalStorage) const -> CurrentLaunchState;

    ze_result_t instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const;
    ze_result_t invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const;
};

template <>
struct Closure<CaptureApi::zetCommandListAppendMetricStreamerMarker> {
    static constexpr bool isSupported = true;

    struct ApiArgs {
        zet_command_list_handle_t hCommandList;
        zet_metric_streamer_handle_t hMetricStreamer;
        uint32_t value;
    } apiArgs;

    using IndirectArgs = EmptyIndirectArgs;
    IndirectArgs indirectArgs;

    Closure(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : apiArgs(apiArgs), indirectArgs(apiArgs, externalStorage) {}

    ze_result_t instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const;
    ze_result_t invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const;
};

template <>
struct Closure<CaptureApi::zetCommandListAppendMetricQueryBegin> {
    static constexpr bool isSupported = true;

    struct ApiArgs {
        zet_command_list_handle_t hCommandList;
        zet_metric_query_handle_t hMetricQuery;
    } apiArgs;

    using IndirectArgs = EmptyIndirectArgs;
    IndirectArgs indirectArgs;

    Closure(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : apiArgs(apiArgs), indirectArgs(apiArgs, externalStorage) {}

    ze_result_t instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const;
    ze_result_t invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const;
};

template <>
struct Closure<CaptureApi::zetCommandListAppendMetricQueryEnd> {
    static constexpr bool isSupported = true;

    struct ApiArgs {
        zet_command_list_handle_t hCommandList;
        zet_metric_query_handle_t hMetricQuery;
        ze_event_handle_t hSignalEvent;
        uint32_t numWaitEvents;
        ze_event_handle_t *phWaitEvents;
    } apiArgs;

    using IndirectArgs = IndirectArgsWithWaitEvents;
    IndirectArgs indirectArgs;

    Closure(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : apiArgs(apiArgs), indirectArgs(apiArgs, externalStorage) {}

    ze_result_t instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const;
    ze_result_t invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const;
};

template <>
struct Closure<CaptureApi::zetCommandListAppendMetricMemoryBarrier> {
    static constexpr bool isSupported = true;

    struct ApiArgs {
        zet_command_list_handle_t hCommandList;
    } apiArgs;

    using IndirectArgs = EmptyIndirectArgs;
    IndirectArgs indirectArgs;

    Closure(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : apiArgs(apiArgs), indirectArgs(apiArgs, externalStorage) {}

    ze_result_t instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const;
    ze_result_t invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const;
};

template <>
struct Closure<CaptureApi::zetCommandListAppendMarkerExp> {
    static constexpr bool isSupported = true;

    struct ApiArgs {
        zet_command_list_handle_t hCommandList;
        zet_metric_group_handle_t hMetricGroup;
        uint32_t value;
    } apiArgs;

    using IndirectArgs = EmptyIndirectArgs;
    IndirectArgs indirectArgs;

    Closure(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : apiArgs(apiArgs), indirectArgs(apiArgs, externalStorage) {}

    ze_result_t instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const;
    ze_result_t invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const;
};

template <>
struct Closure<CaptureApi::zeCommandListAppendMemoryCopyWithParameters> {
    static constexpr bool isSupported = true;

    struct ApiArgs {
        ze_command_list_handle_t hCommandList;
        void *dstptr;
        const void *srcptr;
        size_t size;
        const void *pNext;
        ze_event_handle_t hSignalEvent;
        uint32_t numWaitEvents;
        ze_event_handle_t *phWaitEvents;
    } apiArgs;

    struct IndirectArgs : IndirectArgsWithWaitEvents {
        IndirectArgs(const Closure::ApiArgs &apiArgs, ClosureExternalStorage &externalStorage);
        IndirectArgs(IndirectArgs &&other) noexcept
            : IndirectArgsWithWaitEvents(std::move(static_cast<IndirectArgsWithWaitEvents &>(other))),
              clonedPNext(std::exchange(other.clonedPNext, nullptr)) {
        }
        IndirectArgs &operator=(IndirectArgs &&other) noexcept;
        ~IndirectArgs();
        void *clonedPNext = nullptr;
    } indirectArgs;

    Closure(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : apiArgs(apiArgs), indirectArgs(apiArgs, externalStorage) {}

    ze_result_t instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const;
    ze_result_t invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const;
};

template <>
struct Closure<CaptureApi::zeCommandListAppendMemoryFillWithParameters> {
    static constexpr bool isSupported = true;

    struct ApiArgs {
        ze_command_list_handle_t hCommandList;
        void *ptr;
        const void *pattern;
        size_t patternSize;
        size_t size;
        const void *pNext;
        ze_event_handle_t hSignalEvent;
        uint32_t numWaitEvents;
        ze_event_handle_t *phWaitEvents;
    } apiArgs;

    struct IndirectArgs : IndirectArgsWithWaitEvents {
        IndirectArgs(const Closure::ApiArgs &apiArgs, ClosureExternalStorage &externalStorage);
        IndirectArgs(IndirectArgs &&other) noexcept
            : IndirectArgsWithWaitEvents(std::move(static_cast<IndirectArgsWithWaitEvents &>(other))),
              pattern(std::move(other.pattern)),
              clonedPNext(std::exchange(other.clonedPNext, nullptr)) {
        }
        IndirectArgs &operator=(IndirectArgs &&other) noexcept;
        ~IndirectArgs();

        StackVec<uint8_t, 16> pattern;
        void *clonedPNext = nullptr;
    } indirectArgs;

    Closure(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : apiArgs(apiArgs), indirectArgs(apiArgs, externalStorage) {}

    ze_result_t instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const;
    ze_result_t invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const;
};

template <>
struct Closure<CaptureApi::zeCommandListAppendHostFunction> {
    static constexpr bool isSupported = true;

    struct ApiArgs {
        ze_command_list_handle_t hCommandList;
        ze_host_function_callback_t pHostFunction;
        void *pUserData;
        const void *pNext;
        ze_event_handle_t hSignalEvent;
        uint32_t numWaitEvents;
        ze_event_handle_t *phWaitEvents;
    } apiArgs;

    using IndirectArgs = IndirectArgsWithWaitEvents;
    IndirectArgs indirectArgs;

    Closure(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : apiArgs(apiArgs), indirectArgs(apiArgs, externalStorage) {}

    ze_result_t instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const;
    ze_result_t invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const;
};

template <>
struct Closure<CaptureApi::zeCommandListGetNextCommandIdExp> {
    static constexpr bool isSupported = true;

    struct ApiArgs {
        ze_command_list_handle_t hCommandList;
        const ze_mutable_command_id_exp_desc_t *desc;
        uint64_t *pCommandId;
    } apiArgs;

    using IndirectArgs = GetNextCommandIdIndirectArgs;
    IndirectArgs indirectArgs;

    Closure(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : apiArgs(apiArgs), indirectArgs(apiArgs, externalStorage) {}

    ze_result_t instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const;
    ze_result_t invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const;
};

template <>
struct Closure<CaptureApi::zeCommandListGetNextCommandIdWithKernelsExp> {
    static constexpr bool isSupported = true;

    struct ApiArgs {
        ze_command_list_handle_t hCommandList;
        const ze_mutable_command_id_exp_desc_t *desc;
        uint32_t numKernels;
        ze_kernel_handle_t *phKernels;
        uint64_t *pCommandId;
    } apiArgs;

    struct IndirectArgs : GetNextCommandIdIndirectArgs {
        IndirectArgs(const Closure::ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : GetNextCommandIdIndirectArgs(apiArgs, externalStorage) {
            if ((apiArgs.numKernels > 0) && apiArgs.phKernels) {
                kernels.resize(apiArgs.numKernels);
                std::copy_n(apiArgs.phKernels, apiArgs.numKernels, kernels.begin());
            }
        }

        StackVec<ze_kernel_handle_t, 2> kernels;
    } indirectArgs;

    Closure(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : apiArgs(apiArgs), indirectArgs(apiArgs, externalStorage) {}

    ze_result_t instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const;
    ze_result_t invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const;
};

template <>
struct Closure<CaptureApi::zeCommandListGetNextCommandIdExt> {
    static constexpr bool isSupported = true;

    struct ApiArgs {
        ze_command_list_handle_t hCommandList;
        const ze_mutable_command_id_ext_desc_t *desc;
        uint64_t *pCommandId;
    } apiArgs;

    using IndirectArgs = GetNextCommandIdIndirectArgsExt;
    IndirectArgs indirectArgs;

    Closure(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : apiArgs(apiArgs), indirectArgs(apiArgs, externalStorage) {}

    ze_result_t instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const;
    ze_result_t invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const;
};

template <>
struct Closure<CaptureApi::zeCommandListGetNextCommandIdWithKernelsExt> {
    static constexpr bool isSupported = true;

    struct ApiArgs {
        ze_command_list_handle_t hCommandList;
        const ze_mutable_command_id_ext_desc_t *desc;
        uint32_t numKernels;
        ze_kernel_handle_t *phKernels;
        uint64_t *pCommandId;
    } apiArgs;

    struct IndirectArgs : GetNextCommandIdIndirectArgsExt {
        IndirectArgs(const Closure::ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : GetNextCommandIdIndirectArgsExt(apiArgs, externalStorage) {
            if ((apiArgs.numKernels > 0) && apiArgs.phKernels) {
                kernels.resize(apiArgs.numKernels);
                std::copy_n(apiArgs.phKernels, apiArgs.numKernels, kernels.begin());
            }
        }

        StackVec<ze_kernel_handle_t, 2> kernels;
    } indirectArgs;

    Closure(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : apiArgs(apiArgs), indirectArgs(apiArgs, externalStorage) {}

    ze_result_t instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const;
    ze_result_t invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const;
};

namespace GraphDumpHelper {

template <CaptureApi api>
std::vector<std::pair<std::string, std::string>> extractParameters(const Closure<api> &closure, const ClosureExternalStorage &storage) {
    return {};
}

#define RR_CAPTURED_API(X)                                                             \
    template <>                                                                        \
    std::vector<std::pair<std::string, std::string>> extractParameters<CaptureApi::X>( \
        const Closure<CaptureApi::X> &closure, const ClosureExternalStorage &storage);

RR_CAPTURED_APIS()

#undef RR_CAPTURED_API

} // namespace GraphDumpHelper
} // namespace L0
