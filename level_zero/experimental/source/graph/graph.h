/*
 * Copyright (C) 2025-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/source/command_stream/task_count_helper.h"
#include "shared/source/utilities/mem_lifetime.h"
#include "shared/source/utilities/mockable_virtual_defaults.h"
#include "shared/source/utilities/stackvec.h"

#include "level_zero/core/source/cmdqueue/counters_cross_sync_definitions.h"
#include "level_zero/driver_experimental/zex_graph.h"
#include "level_zero/driver_experimental/zex_visit.h"
#include "level_zero/experimental/source/graph/graph_captured_apis.h"
#include "level_zero/experimental/source/graph/graph_ir.h"
#include "level_zero/ze_api.h"

#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

typedef struct _ze_graph_handle_t *ze_graph_handle_t;
typedef struct _ze_executable_graph_handle_t *ze_executable_graph_handle_t;

struct _ze_graph_handle_t : BaseHandle {};
static_assert(IsCompliantWithDdiHandlesExt<_ze_graph_handle_t>);

struct _ze_executable_graph_handle_t : BaseHandle {};
static_assert(IsCompliantWithDdiHandlesExt<_ze_executable_graph_handle_t>);

struct _ze_graph_node_handle_t : BaseHandle {};
static_assert(IsCompliantWithDdiHandlesExt<_ze_graph_node_handle_t>);

typedef void(ZE_CALLBACK *zex_mem_graph_free_callback_fn_t)(void *pUserData);

namespace NEO {
class CommandStreamReceiver;
class TagNodeBase;
} // namespace NEO

namespace L0 {
struct Device;

enum class GraphExportStyle : std::uint8_t {
    detailed,
    simple
};

enum class GraphExportEventNodes : std::uint8_t {
    hideInternal, // event operations used only for tracking dependencies between graph nodes are not dumped
    show          // all captured event operations are dumped as graph nodes
};

inline std::atomic<bool> processUsesGraphs{false};
inline void enabledGraphs() {
    bool graphsEnabled = false;
    processUsesGraphs.compare_exchange_weak(graphsEnabled, true, std::memory_order_relaxed);
}

inline bool areGraphsEnabled() {
    return processUsesGraphs.load();
}

inline std::atomic<uint64_t> graphIdCounter{1};
inline uint64_t getNextGraphId() {
    return graphIdCounter.fetch_add(1, std::memory_order_relaxed);
}

using ClosureVariants = std::variant<
#define RR_CAPTURED_API(X) Closure<CaptureApi::X>,
    RR_CAPTURED_APIS()
#undef RR_CAPTURED_API
        int>;
using CapturedCommand = ClosureVariants;

using SubgraphCommandId = CapturedCommandId;
using GraphCommandId = CapturedCommandId;
using MclCommandId = uint64_t;

struct Graph;
struct VisitContext;

struct ForkInfo {
    CapturedCommandId forkSignalCommandId = 0;
    ze_event_handle_t forkEvent = nullptr;
    bool forkEventExternal = false;
};

struct ForkJoinInfo {
    CapturedCommandId forkSignalCommandId = 0; // parent (fork owner)
    CapturedCommandId joinWaitCommandId = 0;   // command in the joining graph (== fork owner for direct joins)
    CapturedCommandId joinSignalCommandId = 0; // child
    ze_event_handle_t forkEvent = nullptr;
    ze_event_handle_t joinEvent = nullptr;
    bool forkEventExternal = false;
    bool joinEventExternal = false;
    Graph *forkDestiny = nullptr;  // child
    Graph *joiningGraph = nullptr; // graph that owns joinWaitCommandId (the command list that joined the fork)
};

// Contigous commands in the order of recording (i.e. in the order of host API invocations)
struct OrderedCommandsSegment {
    Graph *subgraph = nullptr;      // subgraph that recorded this segmnet
    GraphCommandId begin = 0;       // id of the segment's first command within the whole graph
    SubgraphCommandId subBegin = 0; // id of the segment within the subgraph
    uint32_t numCommands = 0;       // number of commands in this segment

    bool empty() const {
        return 0 == numCommands;
    }
};

// Thread-safe registry of all ordered segments of a graph
struct OrderedCommandsRegistry final {
    GraphCommandId acquireNextGraphCommandId() {
        return commandsCounter.fetch_add(1);
    }

    void registerSegment(const OrderedCommandsSegment &segment) {
        std::lock_guard lock{rangeLock};
        UNRECOVERABLE_IF(0 == segment.numCommands);
        UNRECOVERABLE_IF(segment.begin + segment.numCommands > commandsCounter.load());
        auto pos = std::lower_bound(registeredSegments.begin(), registeredSegments.end(), segment,
                                    [](const auto &a, const auto &b) { return a.begin < b.begin; });
        registeredSegments.insert(pos, segment);
    }

    void close() {
        this->closed = true;
    }

    auto begin() const {
        UNRECOVERABLE_IF(false == this->closed);
        return registeredSegments.begin();
    }

    auto end() const {
        UNRECOVERABLE_IF(false == this->closed);
        return registeredSegments.end();
    }

    bool empty() const {
        return begin() == end();
    }

  protected:
    std::atomic<GraphCommandId> commandsCounter;

    std::mutex rangeLock;
    std::vector<OrderedCommandsSegment> registeredSegments;
    bool closed = false;
};

struct RecordedApiCommands {
    static constexpr size_t initialCommandsCapacity = 16u;

    MOCKABLE_VIRTUAL ~RecordedApiCommands() = default;

    RecordedApiCommands() {
        commands.reserve(initialCommandsCapacity);
    }

    bool empty() const {
        return commands.empty();
    }

    size_t size() const {
        return commands.size();
    }

    void reset() {
        commands.clear();
        mclMap.clear();
        externalStorage.reset();
        brokenCapture = false;
    }

    CapturedCommand *getCommandByMclId(MclCommandId mclCommandId) {
        auto it = mclMap.find(mclCommandId);
        if (it == mclMap.end()) {
            return nullptr;
        }
        CapturedCommandId cmdId = it->second; // this the getNextCommandID call
        ++cmdId;                              // this is the actual command referred by the MCL command id
        if (cmdId >= commands.size()) {
            return nullptr;
        }
        return &commands[cmdId];
    }

    void updateKernelArgument(MclCommandId commandId, uint32_t argIndex, size_t argSize, const void *argValue);
    void updateKernelGroupCount(MclCommandId commandId, const ze_group_count_t *pGroupCount);
    void updateKernelGroupSize(MclCommandId commandId, const uint32_t *groupSize);
    void updateKernelGlobalOffset(MclCommandId commandId, const uint32_t *globalOffset);
    void updateSignalEvent(MclCommandId commandId, ze_event_handle_t signalEvent);
    void updateWaitEvents(MclCommandId commandId, uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents);
    void updateKernel(MclCommandId commandId, ze_kernel_handle_t kernelHandle);

    MOCKABLE_VIRTUAL ze_result_t visit(const ze_command_visit_ext_desc_t *desc);
    ze_result_t visit(CapturedCommandId id, VisitContext &visitCtx);

    template <CaptureApi api, typename... TArgs>
    ze_result_t capture(TArgs... apiArgs) {
        using ApiArgsT = typename Closure<api>::ApiArgs;
        if (false == Closure<api>::isSupported) {
            brokenCapture = true;
            return ZE_RESULT_ERROR_UNSUPPORTED_ENUMERATION;
        }
        auto capturedArgs = ApiArgsT{apiArgs...};
        commands.emplace_back(Closure<api>{capturedArgs, externalStorage});
        if (externalStorage.lastResult != ZE_RESULT_SUCCESS) {
            Closure<CaptureApi::NoopedCommandListFailedFunction>::ApiArgs noopedArgs{capturedArgs.hCommandList, CaptureApiStrings::names[static_cast<size_t>(api)]};
            *commands.rbegin() = CapturedCommand{Closure<CaptureApi::NoopedCommandListFailedFunction>(noopedArgs, externalStorage)};
            brokenCapture = true;
            return externalStorage.lastResult;
        }
        if constexpr ((api == CaptureApi::zeCommandListGetNextCommandIdExp) || (api == CaptureApi::zeCommandListGetNextCommandIdWithKernelsExp) ||
                      (api == CaptureApi::zeCommandListGetNextCommandIdExt) || (api == CaptureApi::zeCommandListGetNextCommandIdWithKernelsExt)) {
            mclMap[*capturedArgs.pCommandId] = static_cast<CapturedCommandId>(commands.size() - 1);
        }
        return ZE_RESULT_SUCCESS;
    }

    std::vector<CapturedCommand> commands;
    std::unordered_map<MclCommandId, CapturedCommandId> mclMap;
    ClosureExternalStorage externalStorage;
    bool brokenCapture = false;
};

struct GraphNode : _ze_graph_node_handle_t {
    using CurrentKernelArguments = StackVec<KernelArgumentValue, decltype(NEO::KernelDescriptor::PayloadMappings::explicitArgs)::onStackCaps>;

    GraphNode(ze_graph_node_exp_type_t type, ze_mutable_graph_node_exp_flags_t flags)
        : flags(flags),
          type(type) {
        this->kernelEntries.emplace_back();
    }

    static GraphNode *fromHandle(ze_graph_node_handle_t handle) {
        return static_cast<GraphNode *>(handle);
    }
    inline ze_graph_node_handle_t toHandle() { return this; }

    auto setIndex(uint32_t index) -> void {
        this->index = index;
    }

    auto getIndex() const -> uint32_t {
        return this->index;
    }

    auto getProperties(ze_graph_node_exp_properties_t *pProperties) const -> ze_result_t {
        pProperties->type = this->type;
        pProperties->flags = this->flags;
        return ZE_RESULT_SUCCESS;
    }

    auto getType() const -> ze_graph_node_exp_type_t {
        return this->type;
    }

    auto getFlags() const -> ze_mutable_graph_node_exp_flags_t {
        return this->flags;
    }

    auto getEffectiveFlags() const -> ze_mutable_graph_node_exp_flags_t {
        return resolveGraphNodeFlags(this->flags);
    }

    auto setGroupCounts(ze_group_count_t *groupCounts) -> void {
        this->getCurrentKernelEntry().groupCounts = groupCounts;
    }

    auto getGroupCounts() const -> ze_group_count_t * {
        return this->getCurrentKernelEntry().groupCounts;
    }

    auto updateGroupCount(const ze_group_count_t &groupCount) -> void {
        *this->getCurrentGroupCountStorage() = groupCount;
    }

    auto getCurrentGroupCount() const -> ze_group_count_t {
        return *this->getCurrentGroupCountStorage();
    }

    auto updateGroupSize(const ze_group_size_t &groupSize) -> ze_result_t {
        auto &entry = this->getCurrentKernelEntry();
        // WithArguments, appended kernel: the closure keeps the group size.
        if (nullptr != entry.groupSizes) {
            *entry.groupSizes = groupSize;
            return ZE_RESULT_SUCCESS;
        }
        // WithArguments, other kernel of the group: the node keeps the group size.
        if (entry.groupSize.has_value()) {
            entry.groupSize = groupSize;
            return ZE_RESULT_SUCCESS;
        }
        // Kernel entry without group size storage: the append takes the group size from the kernel clone.
        UNRECOVERABLE_IF(nullptr == entry.kernel);
        return entry.kernel->setGroupSize(groupSize.groupSizeX, groupSize.groupSizeY, groupSize.groupSizeZ);
    }

    auto getCurrentGroupSize() const -> ze_group_size_t {
        const auto &entry = this->getCurrentKernelEntry();
        // WithArguments, appended kernel: the closure keeps the group size.
        if (nullptr != entry.groupSizes) {
            return *entry.groupSizes;
        }
        // WithArguments, other kernel of the group: the node keeps the group size.
        if (entry.groupSize.has_value()) {
            return *entry.groupSize;
        }
        // Kernel entry without group size storage: the append takes the group size from the kernel clone.
        UNRECOVERABLE_IF(nullptr == entry.kernel);
        const auto kernelGroupSize = entry.kernel->getGroupSize();
        return {kernelGroupSize[0], kernelGroupSize[1], kernelGroupSize[2]};
    }

    auto setGroupSizes(ze_group_size_t *groupSizes) -> void {
        this->getCurrentKernelEntry().groupSizes = groupSizes;
    }

    auto getGroupSizes() const -> ze_group_size_t * {
        return this->getCurrentKernelEntry().groupSizes;
    }

    auto setKernel(KernelImp *kernel) -> void {
        this->getCurrentKernelEntry().kernel = kernel;
    }

    auto setUserKernel(ze_kernel_handle_t userKernel) -> void {
        this->getCurrentKernelEntry().userKernel = userKernel;
    }

    auto getKernel() const -> KernelImp * {
        return this->getCurrentKernelEntry().kernel;
    }

    auto reserveKernelEntries(size_t count) -> void {
        this->kernelEntries.reserve(count);
    }

    auto addKernelEntry(ze_kernel_handle_t userKernel, const ze_group_count_t &groupCount) -> void;

    auto getMutableKernelGroupNumKernels() const -> uint32_t {
        if (0u == (this->getEffectiveFlags() & ZE_MUTABLE_GRAPH_NODE_EXP_FLAG_KERNEL_INSTRUCTION)) {
            return 0u;
        }
        return static_cast<uint32_t>(this->kernelEntries.size());
    }

    auto getMutableKernelGroupKernel(uint32_t entryIndex) const -> ze_kernel_handle_t {
        return this->getKernelEntry(entryIndex).userKernel;
    }

    auto getKernelEntryClones() const -> std::vector<ze_kernel_handle_t>;

    auto findKernelEntryIndex(ze_kernel_handle_t userKernel) const -> std::optional<uint32_t>;

    auto getKernelEntryKernel(uint32_t entryIndex) const -> KernelImp * {
        return this->getKernelEntry(entryIndex).kernel;
    }

    auto selectKernelEntry(uint32_t entryIndex) -> void {
        UNRECOVERABLE_IF(entryIndex >= this->kernelEntries.size());
        this->currentKernelEntryIndex = entryIndex;
    }

    auto setArgumentsId(ClosureExternalStorage::KernelArgumentsId argumentsId) -> void {
        this->getCurrentKernelEntry().argumentsId = argumentsId;
    }

    auto setExternalStorage(ClosureExternalStorage *externalStorage) -> void {
        this->externalStorage = externalStorage;
    }

    auto initializeGroupKernelEntriesWithArguments() -> void;

    auto updateKernelArgument(const ClosureExternalStorage::KernelArguments &storedKernelArguments, const void *argValue, size_t argSize, uint32_t argIndex) -> ze_result_t;

    auto getStoredKernelArguments() const -> ClosureExternalStorage::KernelArguments {
        const auto &entry = this->getCurrentKernelEntry();
        if (ClosureExternalStorage::invalidKernelArgumentsId == entry.argumentsId) {
            return {};
        }
        UNRECOVERABLE_IF(nullptr == entry.kernel);
        UNRECOVERABLE_IF(nullptr == this->externalStorage);
        const auto &explicitArgs = entry.kernel->getKernelDescriptor().payloadMappings.explicitArgs;
        return this->externalStorage->getKernelArguments(std::span(explicitArgs.begin(), explicitArgs.end()), entry.argumentsId);
    }

    auto getCurrentKernelArguments() -> CurrentKernelArguments;

    auto updateGlobalOffset(uint32_t offsetX, uint32_t offsetY, uint32_t offsetZ) -> ze_result_t {
        const auto &entry = this->getCurrentKernelEntry();
        UNRECOVERABLE_IF(nullptr == entry.kernel);
        return entry.kernel->setGlobalOffsetExp(offsetX, offsetY, offsetZ);
    }

    auto getCurrentGlobalOffset() const -> std::span<const uint32_t, 3> {
        const auto &entry = this->getCurrentKernelEntry();
        UNRECOVERABLE_IF(nullptr == entry.kernel);
        return std::span<const uint32_t, 3>{entry.kernel->getGlobalOffsets(), 3U};
    }

  protected:
    static constexpr uint32_t appendedKernelEntryIndex = 0u;

    struct KernelEntry {
        ze_kernel_handle_t userKernel = nullptr;
        KernelImp *kernel = nullptr;
        std::unique_ptr<KernelImp> ownedKernel;
        ClosureExternalStorage::KernelArgumentsId argumentsId = ClosureExternalStorage::invalidKernelArgumentsId;
        ze_group_count_t *groupCounts = nullptr;
        ze_group_count_t groupCount = {};
        // Appended kernel of a WithArguments node: points to the group size that the closure passes to the append.
        ze_group_size_t *groupSizes = nullptr;
        // Other kernel of the group of a WithArguments node: the node keeps the group size until this kernel is appended.
        std::optional<ze_group_size_t> groupSize;
        std::vector<std::vector<uint8_t>> immediateValueBuffers;
    };

    auto getCurrentKernelEntry() -> KernelEntry & {
        return this->kernelEntries[this->currentKernelEntryIndex];
    }

    auto getCurrentKernelEntry() const -> const KernelEntry & {
        return this->kernelEntries[this->currentKernelEntryIndex];
    }

    auto getKernelEntry(uint32_t entryIndex) const -> const KernelEntry & {
        UNRECOVERABLE_IF(entryIndex >= this->kernelEntries.size());
        return this->kernelEntries[entryIndex];
    }

    auto getCurrentGroupCountStorage() -> ze_group_count_t * {
        return const_cast<ze_group_count_t *>(std::as_const(*this).getCurrentGroupCountStorage());
    }

    auto getCurrentGroupCountStorage() const -> const ze_group_count_t * {
        const auto &entry = this->getCurrentKernelEntry();
        if (appendedKernelEntryIndex == this->currentKernelEntryIndex) {
            UNRECOVERABLE_IF(nullptr == entry.groupCounts);
            return entry.groupCounts;
        }
        return &entry.groupCount;
    }

    ze_mutable_graph_node_exp_flags_t flags;
    ze_graph_node_exp_type_t type;
    uint32_t index = 0u;
    ClosureExternalStorage *externalStorage = nullptr;
    std::vector<KernelEntry> kernelEntries;
    uint32_t currentKernelEntryIndex = 0u;
};

using GraphNodesContainer = std::vector<std::unique_ptr<GraphNode>>;

struct GraphNodeUpdatePlan {
    std::optional<uint32_t> kernelEntryIndex;
};

struct GraphCreationParams {
    bool preallocated = false;
    bool mutableGraph = false;
    bool launchKernelImplicitNodes = false;
};

struct Graph : _ze_graph_handle_t {
    Graph(L0::Context *ctx, const GraphCreationParams &creationParams, WeaklyShared<OrderedCommandsRegistry> &&orderedCommandsRegistry, WeaklyShared<GraphNodesContainer> &&graphNodesContainer)
        : ctx(ctx),
          orderedCommands(std::move(orderedCommandsRegistry)),
          graphNodes(std::move(graphNodesContainer)),
          preallocated(creationParams.preallocated),
          mutableGraph(creationParams.mutableGraph),
          launchKernelImplicitNodes(creationParams.launchKernelImplicitNodes) {
        if (orderedCommands.empty()) {
            orderedCommands = WeaklyShared<OrderedCommandsRegistry>(new OrderedCommandsRegistry);
            graphNodes = WeaklyShared<GraphNodesContainer>(new GraphNodesContainer);
            internalEvents = std::make_shared<GraphInternalEvents>();
        }
        this->recordedApiCommands.externalStorage.graphNodeCreationEnabled = this->mutableGraph;
        if (this->mutableGraph) {
            enableMutableCommandList();
        }
        enabledGraphs();
    }

    Graph(L0::Context *ctx, const GraphCreationParams &creationParams) : Graph(ctx, creationParams, {}, {}) {
    }

    MOCKABLE_VIRTUAL ~Graph();
    Graph(const Graph &) = delete;
    Graph &operator=(const Graph &) = delete;
    Graph(Graph &&) = delete;
    Graph &operator=(Graph &&) = delete;

    static Graph *fromHandle(ze_graph_handle_t handle) {
        return static_cast<Graph *>(handle);
    }
    inline ze_graph_handle_t toHandle() { return this; }

    bool wasPreallocated() const {
        return preallocated;
    }

    bool isMutableGraph() const {
        return mutableGraph;
    }

    bool isLaunchKernelImplicitNodeCreationEnabled() const {
        return this->launchKernelImplicitNodes;
    }

    void startCapturingFrom(L0::CommandList &captureSrc, bool isSubGraph);
    void stopCapturing();

    template <CaptureApi api, typename... TArgs>
    ze_result_t capture(TArgs... apiArgs) {
        if (false == Closure<api>::isSupported) {
            return ZE_RESULT_ERROR_GRAPH_CAPTURE_UNSUPPORTED;
        }

        auto graphCommandId = orderedCommands->acquireNextGraphCommandId();
        if (segments.empty() || (graphCommandId != segments.rbegin()->begin + segments.rbegin()->numCommands)) { // new segment
            segments.push_back(OrderedCommandsSegment{.subgraph = this, .begin = graphCommandId, .subBegin = static_cast<uint32_t>(recordedApiCommands.size()), .numCommands = 1});
        } else {
            ++segments.rbegin()->numCommands;
        }

        return recordedApiCommands.capture<api>(apiArgs...);
    }

    auto storeCreatedGraphNode() -> void {
        auto &createdGraphNode = this->recordedApiCommands.externalStorage.graphNode;
        if (createdGraphNode) {
            createdGraphNode->setIndex(static_cast<uint32_t>(this->graphNodes->size()));
            this->graphNodes->push_back(std::move(createdGraphNode));
        }
    }

    auto getNodes(uint32_t *pGraphNodesCount, ze_graph_node_handle_t *phGraphNodes) -> ze_result_t;
    auto updateNodes(uint32_t numNodes, ze_graph_node_handle_t *phNodes, const void **ppUpdateDescs) -> ze_result_t;

    const std::vector<CapturedCommand> &getCapturedCommands() const {
        return recordedApiCommands.commands;
    }

    const StackVec<Graph *, 16> &getSubgraphs() const {
        return subGraphs;
    }

    auto getGraphNodes() const -> const GraphNodesContainer & {
        return *this->graphNodes;
    }

    const std::unordered_map<L0::CommandList *, ForkJoinInfo> &getJoinedForks() const {
        return potentialJoins;
    }

    const std::unordered_map<Graph *, ForkJoinInfo> &getResolvedJoins() const {
        return resolvedJoins;
    }

    const std::unordered_map<L0::CommandList *, ForkInfo> &getUnjoinedForks() const {
        return unjoinedForks;
    }

    const StackVec<Graph *, 16> &getSubgraphs() {
        return subGraphs;
    }

    L0::Context *getContext() const {
        return ctx;
    }

    Graph *getRootGraph() {
        return findRootGraph(this);
    }

    const Graph *getRootGraph() const {
        return findRootGraph(this);
    }

    uint64_t getId() const {
        return getRootGraph()->id;
    }

    GraphInternalEvents &getInternalEvents() {
        return *getRootGraph()->internalEvents;
    }

    const GraphInternalEvents &getInternalEvents() const {
        return *getRootGraph()->internalEvents;
    }

    struct CaptureTargetDesc {
        ze_device_handle_t hDevice = nullptr;
        ze_command_list_desc_t desc{ZE_STRUCTURE_TYPE_COMMAND_LIST_DESC};
        ze_mutable_command_list_ext_desc_t mutableExtDesc{ZE_STRUCTURE_TYPE_MUTABLE_COMMAND_LIST_EXT_DESC};
        ze_command_queue_priority_t priority = ZE_COMMAND_QUEUE_PRIORITY_NORMAL;
    };

    const CaptureTargetDesc &getCaptureTargetDesc() const {
        return captureTargetDesc;
    }

    void enableMutableCommandList() {
        captureTargetDesc.desc.pNext = &captureTargetDesc.mutableExtDesc;
        mutableCmdlist = true;
    }

    bool isMutableCommandList() const {
        return mutableCmdlist;
    }

    bool empty() const {
        return recordedApiCommands.empty();
    }

    bool validForInstantiation() const {
        return closed() && unjoinedForks.empty() && std::all_of(subGraphs.begin(), subGraphs.end(), [](auto it) { return it->validForInstantiation(); });
    }

    bool valid() const {
        return unjoinedForks.empty() && std::all_of(subGraphs.begin(), subGraphs.end(), [](auto it) { return it->valid(); });
    }

    bool closed() const {
        return wasCapturingStopped;
    }

    L0::CommandList *getExecutionTarget() const {
        return executionTarget;
    }

    bool isSubGraph() const {
        return (nullptr != executionTarget);
    }

    bool hasUnjoinedForks() const {
        // Reports unjoined forks in this graph and, recursively, in the whole capture subtree below
        // it. Transitive joins let any command list in the session join a fork (even a sibling's),
        // so a wait is a potential join whenever any fork anywhere in the session is still unjoined.
        return (false == unjoinedForks.empty()) ||
               std::any_of(subGraphs.begin(), subGraphs.end(), [](const auto *subGraph) { return subGraph->hasUnjoinedForks(); });
    }

    ze_result_t pauseCapturing();
    ze_result_t resumeCapturing();

    void tryJoinOnNextCommand(L0::CommandList &childCmdList, L0::Event &joinEvent);
    void forkTo(L0::CommandList &childCmdList, Graph *&child, L0::Event &forkEvent);
    ze_result_t addInternalEventForNextCommand(L0::Event &event);
    void registerSignallingEventFromPreviousCommand(L0::Event &ev);
    ClosureExternalStorage &getExternalStorage() {
        return recordedApiCommands.externalStorage;
    }

    const ClosureExternalStorage &getExternalStorage() const {
        return recordedApiCommands.externalStorage;
    }

    bool isValidJoinCommand(CapturedCommandId commandId) const {
        if (commandId + 1 == recordedApiCommands.size()) {
            return true; // last command
        }
        ++commandId;
        while (commandId < recordedApiCommands.size()) {
            const auto &cmd = recordedApiCommands.commands[commandId];
            if (false == isAllowedPostJoin(static_cast<CaptureApi>(cmd.index()))) {
                return false;
            }
            ++commandId;
        }
        return true;
    }

    bool isLastCommand(CapturedCommandId commandId) const {
        return (commandId + 1 == recordedApiCommands.size());
    }

    const OrderedCommandsRegistry &getOrderedCommands() const {
        return *orderedCommands;
    }

    bool isMultiEngineGraph() const {
        return multiEngineGraph;
    }

    MOCKABLE_VIRTUAL ze_result_t visit(const ze_command_visit_ext_desc_t *desc);

    ze_result_t addDestructorCallback(zex_mem_graph_free_callback_fn_t pfnCallback, void *pUserData, void *pNext) {
        if (pNext) {
            return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
        }
        std::lock_guard lock(destructorCallbacksMutex);
        destructorCallbacks.push_back({pfnCallback, pUserData});
        return ZE_RESULT_SUCCESS;
    }

    Graph *getParentGraph() const {
        return parentGraph;
    }

    L0::CommandList *getCaptureSource() const {
        return captureSrc;
    }

    L0::CommandList *getPrimaryCaptureSource() const {
        return primaryCaptureSrc;
    }

    static ze_result_t obtainGraphDumpSettings(const ze_base_desc_t *desc,
                                               GraphExportStyle &exportStyle,
                                               GraphExportEventNodes &exportEventNodes);

    bool isInOrderGraph() const {
        return inOrderGraph;
    }

    void enableInOrderGraph() {
        inOrderGraph = true;
        if (getParentGraph()) {
            getParentGraph()->enableInOrderGraph();
        }
    }

    // Computed on first use, cleared when capturing into the graph starts again.
    const GraphIR::TopologySignature &getTopologySignature(const GraphIR::TopologyCompareOptions &options) const;

    bool getPatchPreambleCrossSync() const {
        return patchPreambleCrossSync;
    }

    void enablePatchPreambleCrossSync() {
        patchPreambleCrossSync = true;
    }

  protected:
    template <typename GraphT>
    static GraphT *findRootGraph(GraphT *graph) {
        while (nullptr != graph->parentGraph) {
            graph = graph->parentGraph;
        }
        return graph;
    }

    void setCaptureTargetRecursively(bool attach);
    void setRecordedSignalsRecursively(bool attach);
    void unregisterSignallingEvents();

    RecordedApiCommands recordedApiCommands;
    CaptureTargetDesc captureTargetDesc;

    std::vector<OrderedCommandsSegment> segments;
    StackVec<Graph *, 16> subGraphs;

    std::unordered_map<ze_event_handle_t, CapturedCommandId> recordedSignals;
    std::unordered_map<L0::CommandList *, ForkInfo> unjoinedForks;
    std::unordered_map<L0::CommandList *, ForkJoinInfo> potentialJoins; // keyed by forked command list, a single fork event can be awaited by many command lists
    std::unordered_map<Graph *, ForkJoinInfo> resolvedJoins;

    L0::CommandList *captureSrc = nullptr;
    L0::CommandList *primaryCaptureSrc = nullptr;
    L0::CommandList *executionTarget = nullptr;
    L0::Context *ctx = nullptr;
    Graph *parentGraph = nullptr;

    const uint64_t id = getNextGraphId();

    WeaklyShared<OrderedCommandsRegistry> orderedCommands; // shared between graph and subgraphs
    WeaklyShared<GraphNodesContainer> graphNodes;
    std::vector<GraphNodeUpdatePlan> nodeUpdatePlans;
    std::shared_ptr<GraphInternalEvents> internalEvents;

    struct DestructorCallbackEntry {
        zex_mem_graph_free_callback_fn_t pfnCallback;
        void *pUserData;
    };
    mutable std::vector<std::unique_ptr<GraphIR::TopologySignature>> topologySignatures;

    std::mutex destructorCallbacksMutex;
    std::vector<DestructorCallbackEntry> destructorCallbacks;

    bool preallocated = false;
    bool mutableGraph = false;
    bool launchKernelImplicitNodes = false;
    bool wasCapturingStopped = false;
    bool multiEngineGraph = false;
    bool mutableCmdlist = false;
    bool inOrderGraph = false;
    bool patchPreambleCrossSync = false;
};

void recordHandleWaitEventsFromNextCommand(L0::CommandList &srcCmdList, Graph *&captureTarget, std::span<ze_event_handle_t> events);
void recordHandleSignalEventFromPreviousCommand(L0::CommandList &srcCmdList, Graph &captureTarget, ze_event_handle_t event);
void releaseRecordedSignalForEagerCommand(ze_event_handle_t event);
const Graph *getCaptureSessionGraph(const Graph *captureTarget, std::span<ze_event_handle_t> waitEvents);

bool isGraphCapturingAllowed(const L0::CommandList &srcCmdList);
bool isGraphInstantiationTarget(const L0::CommandList &srcCmdList);
bool usesForkEvents(std::span<ze_event_handle_t> events);
bool usesForkEventsFromOtherSession(const Graph *session, std::span<ze_event_handle_t> events);
bool waitsOnGraphInternalEvents(std::span<ze_event_handle_t> waitEvents);
bool waitsOnCbEventSignalledOutsideGraph(std::span<ze_event_handle_t> waitEvents, bool apiRequiredCurrentFlag);

template <CaptureApi api, typename... TArgs>
ze_result_t captureCommand(L0::CommandList &srcCmdList, Graph *&graphCaptureTarget, RecordedApiCommands *flatCaptureTarget, TArgs... apiArgs) {
    if (flatCaptureTarget) [[unlikely]] {
        flatCaptureTarget->capture<api>(apiArgs...);
    }

    if (false == areGraphsEnabled()) [[likely]] {
        return ZE_RESULT_ERROR_NOT_AVAILABLE;
    }

    if (isGraphInstantiationTarget(srcCmdList)) {
        return ZE_RESULT_ERROR_NOT_AVAILABLE;
    }

    auto eventsWaitList = getCommandsWaitEventsList<api>(apiArgs...);
    const auto signalEvent = getCommandsSignalEvent<api>(apiArgs...);
    const bool apiExternalGraphFlag = (false == eventsWaitList.empty()) && getCommandsGraphExternalWaitFlag<api>(apiArgs...);
    if (false == isGraphCapturingAllowed(srcCmdList)) {
        if (usesForkEvents(eventsWaitList)) {
            // it's an error to try and fork to a cmdlist that doesn't support capturing
            return ZE_RESULT_ERROR_INVALID_COMMAND_LIST_TYPE;
        }
        if (waitsOnGraphInternalEvents(eventsWaitList)) {
            return ZE_RESULT_ERROR_GRAPH_INTERNAL_EVENT;
        }
        releaseRecordedSignalForEagerCommand(signalEvent);
        return ZE_RESULT_ERROR_NOT_AVAILABLE;
    } else if ((false == eventsWaitList.empty()) && (nullptr != graphCaptureTarget)) {
        // it's an error to merge two capture sessions by waiting on an event recorded by a different one
        if (usesForkEventsFromOtherSession(graphCaptureTarget->getRootGraph(), eventsWaitList)) {
            return ZE_RESULT_ERROR_GRAPH_CAPTURE_MERGE_ATTEMPT;
        }
        // a non-external counter-based event bound outside the graph cannot be re-resolved per replay
        if (waitsOnCbEventSignalledOutsideGraph(eventsWaitList, apiExternalGraphFlag)) {
            return ZE_RESULT_ERROR_GRAPH_INTERNAL_EVENT;
        }
    }
    if (isCommandsGraphNodeDescriptorPresent<api>(apiArgs...)) {
        if (const auto *captureSessionGraph = getCaptureSessionGraph(graphCaptureTarget, eventsWaitList); nullptr != captureSessionGraph) {
            if (false == captureSessionGraph->isMutableGraph()) {
                return ZE_RESULT_ERROR_INVALID_OPERATION_EXP;
            }
            if (false == areCommandsGraphNodeDescriptorFlagsSupported<api>(apiArgs...)) {
                return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
            }
        }
    }
    if ((false == eventsWaitList.empty()) && ((nullptr == graphCaptureTarget) || (graphCaptureTarget->getRootGraph()->hasUnjoinedForks()))) { // either is not capturing and is potential fork or this can be a join operation (against any unjoined fork in the whole capture session)
        recordHandleWaitEventsFromNextCommand(srcCmdList, graphCaptureTarget, eventsWaitList);
    }

    if (nullptr == graphCaptureTarget) {
        if (waitsOnGraphInternalEvents(eventsWaitList)) {
            return ZE_RESULT_ERROR_GRAPH_INTERNAL_EVENT;
        }
        releaseRecordedSignalForEagerCommand(signalEvent);
        return ZE_RESULT_ERROR_NOT_AVAILABLE;
    }

    const bool apiExternalSignalFlag = getCommandsGraphExternalSignalFlag<api>(apiArgs...);
    if (signalEvent) {
        if (apiExternalSignalFlag) {
            L0::Event::fromHandle(signalEvent)->setApiRequiredGraphExternalEvent(true);
        }
        if (auto ret = graphCaptureTarget->addInternalEventForNextCommand(*L0::Event::fromHandle(signalEvent)); ZE_RESULT_SUCCESS != ret) {
            return ret;
        }
    }

    auto ret = graphCaptureTarget->capture<api>(apiArgs...);
    if (ZE_RESULT_SUCCESS != ret) {
        return ret;
    }
    if constexpr (IsGraphNodeCreatingApi<api>) {
        graphCaptureTarget->storeCreatedGraphNode();
    }

    if (apiExternalGraphFlag) {
        graphCaptureTarget->enableMutableCommandList();
    } else {
        for (const auto &event : eventsWaitList) {
            if (L0::Event::fromHandle(event)->isExternalEvent()) {
                graphCaptureTarget->enableMutableCommandList();
            }
        }
    }

    if (signalEvent) {
        if (apiExternalSignalFlag) {
            L0::Event::fromHandle(signalEvent)->setGraphExternalSignalRecorded();
        }
        recordHandleSignalEventFromPreviousCommand(srcCmdList, *graphCaptureTarget, signalEvent);
    }
    return ZE_RESULT_SUCCESS;
}

struct ExecutableGraph;
using GraphSubmissionSegment = std::variant<L0::CommandList *, ExecutableGraph *>;
using GraphSubmissionChain = std::vector<GraphSubmissionSegment>;

void handleExternalCbSignalEvent(L0::Event *event, ClosureInstantiateContext &instantiateContext);
bool isExternalWaitEventPresent(uint32_t numWaitEvents,
                                ze_event_handle_t *phWaitEvents,
                                const ClosureInstantiateContext &instantiateContext,
                                bool apiRequiredExternalFlag);
void registerExternalCbWaitEvents(uint32_t numWaitEvents,
                                  ze_event_handle_t *phWaitEvents,
                                  ClosureInstantiateContext &instantiateContext,
                                  L0::CommandList *executionTarget,
                                  bool externalWaitEventPresent,
                                  uint64_t commandId);
void handleExternalCbWaitEvents(uint32_t numWaitEvents,
                                ze_event_handle_t *phWaitEvents,
                                ClosureInstantiateContext &instantiateContext,
                                L0::CommandList *executionTarget,
                                bool apiRequiredExternalFlag);
ze_result_t handleGraphNodeCommandWithExternalCbWaitEvents(ze_graph_node_handle_t graphNodeHandle,
                                                           uint32_t numWaitEvents,
                                                           ze_event_handle_t *phWaitEvents,
                                                           ClosureInstantiateContext &instantiateContext,
                                                           L0::CommandList *executionTarget);

struct GraphInstatiateSettings {
    GraphInstatiateSettings() = default;
    GraphInstatiateSettings(void *pNext, bool multiEngineGraph);

    enum ForkPolicy {
        ForkPolicyMonolythicLevels, // build and submit monolythic commandlists for each level
        ForkPolicySplitLevels,      // split commandlists on forks and interleave submission with child graphs (prevents deadlocks when submitting to single HW queue)
        ForkPolicyFlat              // commands are interleaved like with ForkPolicySplitLevels, but the resulting command sequence (graph) is flattened to a single cmdlist
    };

    ForkPolicy forkPolicy = ForkPolicyFlat;
};

struct ExecutableGraph;
struct ExecSubGraphBuilder final {
    ExecutableGraph *dst = nullptr;
    L0::CommandList *currCmdList = nullptr;
};

// Contigous commands in the order of recording (i.e. in the order of host API invocations)
struct OrderedCommandsExecutableSegment final {
    ExecutableGraph *dst = nullptr;
    GraphCommandId segmentStart = 0;
};

// List of all ordered segments of a graph
using OrderedExecutableSegmentsList = std::vector<OrderedCommandsExecutableSegment>;

struct ExecGraphBuilder final {
    ExecGraphBuilder(Graph &rootSrc, ExecutableGraph &rootDst);
    ~ExecGraphBuilder();
    ExecGraphBuilder(const ExecGraphBuilder &) = delete;
    ExecGraphBuilder &operator=(const ExecGraphBuilder &) = delete;
    ExecGraphBuilder(ExecGraphBuilder &&) = delete;
    ExecGraphBuilder &operator=(ExecGraphBuilder &&) = delete;
    void finalize(const GraphInstatiateSettings &settings);

    L0::CommandList *getFlatCommandList() const {
        return flatCommandList;
    }

    void setFlatCommandList(L0::CommandList *newFlatCommandList) {
        flatCommandList = newFlatCommandList;
    }

    Graph &getRootSrc() {
        return rootSrc;
    }

    ExecSubGraphBuilder &getSubGraphBuilder(const Graph *src) {
        auto it = subgraphs.find(src);
        UNRECOVERABLE_IF(it == subgraphs.end());
        return it->second;
    }

    L0::EventPool *releaseTrailingEventsPool() {
        auto ret = this->trailingEventsPool;
        this->trailingEventsPool = nullptr;
        return ret;
    }

    std::vector<ze_event_handle_t> releaseTrailingEvents() {
        return {std::move(this->trailingEvents)};
    }

  protected:
    void createEventPoolForTrailingEvents(size_t numEvents);
    L0::Event *createTrailingEvent();

    Graph &rootSrc;
    ExecutableGraph &rootDst;
    L0::CommandList *flatCommandList = nullptr;
    std::unordered_map<const Graph *, ExecSubGraphBuilder> subgraphs;
    L0::EventPool *trailingEventsPool = nullptr;
    std::vector<ze_event_handle_t> trailingEvents;
};

struct GraphPatchPreambleBarrierCounter {
    GraphPatchPreambleBarrierCounter() = default;
    GraphPatchPreambleBarrierCounter(const GraphPatchPreambleBarrierCounter &) = delete;
    GraphPatchPreambleBarrierCounter &operator=(const GraphPatchPreambleBarrierCounter &) = delete;
    ~GraphPatchPreambleBarrierCounter();

    void prepareExecution(L0::Device &device, uint32_t participantsWeight, PatchPreambleBarrier &outBarrier);
    void commitExecution(const PatchPreambleBarrier &barrier);

    NEO::TagNodeBase *counterNode = nullptr;
    NEO::GraphicsAllocation *counterAllocation = nullptr;
    uint64_t counterGpuAddress = 0;
    uint64_t counterValue = 0;
};

// Synchronization data of a single execution, shared by all segments of an executable graph
struct GraphSegmentsCrossSync {
    PatchPreambleDataContainer *patchPreambleCounters = nullptr;                   // patch preamble counters of all executors, used when barrier is not used
    ExecutionSegmentImmediateCountersCrossSyncList *previousCompletions = nullptr; // previous execution completions of all segments, used when barrier is not used
    PatchPreambleBarrier barrier;
    bool useBarrier = false;
};

struct ExecutableGraph : _ze_executable_graph_handle_t {
    ExecutableGraph(WeaklyShared<OrderedExecutableSegmentsList> &&orderedSegments,
                    WeaklyShared<ExternalCbEventInfoContainer> &&externalCbEvent,
                    WeaklyShared<ExecutableGraphNodeCommands> &&nodeCommands);
    ExecutableGraph() : ExecutableGraph(WeaklyShared(new OrderedExecutableSegmentsList),
                                        WeaklyShared(new ExternalCbEventInfoContainer),
                                        WeaklyShared(new ExecutableGraphNodeCommands)) {}
    ExecutableGraph(const ExecutableGraph &) = delete;
    ExecutableGraph &operator=(const ExecutableGraph &) = delete;
    ExecutableGraph(ExecutableGraph &&) = delete;
    ExecutableGraph &operator=(ExecutableGraph &&) = delete;

    ze_result_t instantiateFrom(Graph &rootSrc, const GraphInstatiateSettings &settings);
    ze_result_t instantiateFrom(Graph &rootSrc) {
        GraphInstatiateSettings settings{nullptr, rootSrc.isMultiEngineGraph()};
        return this->instantiateFrom(rootSrc, settings);
    }

    ~ExecutableGraph();

    static ExecutableGraph *fromHandle(ze_executable_graph_handle_t handle) {
        return static_cast<ExecutableGraph *>(handle);
    }
    inline ze_executable_graph_handle_t toHandle() { return this; }

    bool empty() const {
        return myCommandLists.empty();
    }

    bool isSubGraph() const {
        return (nullptr != executionTarget);
    }

    void addSubgraph(std::unique_ptr<ExecutableGraph> subGraph) {
        subGraphs.push_back(std::move(subGraph));
    }

    const StackVec<std::unique_ptr<ExecutableGraph>, 16> &getSubgraphs() {
        return subGraphs;
    }

    ze_result_t execute(L0::CommandList *executionTarget, const void *pNext, ze_event_handle_t hSignalEvent, uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents);
    ze_result_t executeSegment(L0::CommandList *executionTarget, GraphCommandId segmentStart, ze_event_handle_t hSignalEvent, uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents,
                               GraphSegmentsCrossSync *segmentsCrossSync);

    auto updateNodes(uint32_t numNodes, ze_graph_node_handle_t *phNodes, const void **ppUpdateDescs) -> ze_result_t;
    auto update(const Graph &sourceGraph) -> ze_result_t;

    WeaklyShared<ExternalCbEventInfoContainer> getExternalCbEventInfoContainer() {
        return externalCbEventStorage;
    }

    const GraphInternalEvents &getInternalEvents() const {
        return src->getInternalEvents();
    }

    bool segmentRequiresSeperateSubmission(GraphCommandId segmentStart) const {
        return this->myOrderedSegments.contains(segmentStart);
    }

    WeaklyShared<OrderedExecutableSegmentsList> getOrderedCommands() {
        return orderedCommands;
    }

    WeaklyShared<ExecutableGraphNodeCommands> getNodeCommands() {
        return nodeCommands;
    }

    Graph *getSourceGraph() const {
        return src;
    }

    L0::CommandList *getExecutionTarget() const {
        return executionTarget;
    }

  protected:
    ze_result_t instantiateFrom(const OrderedCommandsSegment &segment, ExecGraphBuilder &builder, const GraphInstatiateSettings &settings);
    void prepareSegmentsCrossSync(L0::CommandList *executionTarget);
    void collectPatchPreambleCounters(L0::CommandList *executionTarget);
    static L0::CommandList *getSegmentExecutor(const OrderedCommandsExecutableSegment &segment, L0::CommandList *executionTarget);

    L0::CommandList *allocateAndAddCommandListSubmissionNode(uint32_t estimatedNumberOfCommands);

    auto executeOnTarget(L0::CommandList *executionTarget, ze_event_handle_t hSignalEvent, uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents) -> ze_result_t;
    auto waitForLastExecution() -> ze_result_t;
    auto commitUpdatedNodeCommandLists() -> void;
    auto applyCurrentNodeState(GraphNode &graphNode) -> ze_result_t;
    auto addUpdatedNodeCommandList(L0::CommandList *commandList) -> void;

    Graph *src = nullptr;
    L0::CommandList *executionTarget = nullptr;
    std::vector<std::unique_ptr<L0::CommandList>> myCommandLists;
    std::unordered_map<GraphCommandId, L0::CommandList *> myOrderedSegments;

    StackVec<std::unique_ptr<ExecutableGraph>, 16> subGraphs;

    WeaklyShared<OrderedExecutableSegmentsList> orderedCommands; // shared between graph and subgraphs
    WeaklyShared<ExternalCbEventInfoContainer> externalCbEventStorage;
    WeaklyShared<ExecutableGraphNodeCommands> nodeCommands;
    std::vector<L0::CommandList *> updatedNodeCommandLists;
    std::vector<GraphNodeUpdatePlan> nodeUpdatePlans;

    L0::EventPool *trailingEventsPool = nullptr;
    std::vector<ze_event_handle_t> trailingEvents;
    CountersCrossSyncContainer internalCountersCrossSyncs;
    PatchPreambleDataContainer graphWidePatchPreambleCrossSync;
    ExecutionSegmentImmediateCountersCrossSyncList graphWideImmediateCountersCrossSyncs;
    GraphPatchPreambleBarrierCounter patchPreambleBarrierCounter;
    GraphSegmentsCrossSync segmentsCrossSync;

    NEO::CommandStreamReceiver *lastExecutionCsr = nullptr;
    TaskCountType lastExecutionTaskCount = 0;

    bool usePatchingPreamble = true;
    bool implicitSyncMutation = true;
    bool patchPreambleBarrierSupported = false;
    bool mutableExecGraph = false;
};

constexpr size_t maxVariantSize = 2 * 64;
#define RR_CAPTURED_API(X) \
    static_assert(sizeof(Closure<CaptureApi::X>) <= maxVariantSize, #X " is too big for common variant. Please export some of its state to ClosureExternalStorage");
RR_CAPTURED_APIS()
#undef RR_CAPTURED_API
} // namespace L0
