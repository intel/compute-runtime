/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/helpers/debug_helpers.h"
#include "shared/source/helpers/hash.h"

#include "level_zero/core/source/event/event.h"
#include "level_zero/core/source/helpers/pnext.h"
#include "level_zero/core/source/kernel/kernel.h"
#include "level_zero/experimental/source/graph/graph.h"
#include "level_zero/experimental/source/graph/graph_ir.h"

#include <algorithm>
#include <array>
#include <unordered_map>
#include <unordered_set>
#include <variant>

namespace L0::GraphIR {

namespace {

struct CommandEvents {
    std::span<const ze_event_handle_t> waitEvents;
    ze_event_handle_t signalEvent = nullptr;
    bool graphExternalWait = false;
    bool graphExternalSignal = false;
};

struct CommandEventsReader {
    template <CaptureApi api>
    CommandEvents operator()(const Closure<api> &closure) const {
        CommandEvents events;
        if constexpr (requires { closure.apiArgs; closure.indirectArgs; }) {
            events.waitEvents = getClosureWaitEventsList<api>(closure.apiArgs, closure.indirectArgs, storage);
            events.signalEvent = getClosureSignalEvent<api>(closure.apiArgs);
            if constexpr (CaptureApi::zeCommandListAppendSignalEventWithParameters == api) {
                events.graphExternalSignal = closure.indirectArgs.isGraphExternalFlagSet;
            } else if constexpr (CaptureApi::zeCommandListAppendWaitOnEventsWithParameters == api) {
                events.graphExternalWait = closure.indirectArgs.isGraphExternalFlagSet;
            } else {
                static_assert(false == requires { closure.indirectArgs.isGraphExternalFlagSet; }, "classify the graph-external flag of this API as signal or wait");
            }
        }
        return events;
    }

    CommandEvents operator()(int) const {
        return {};
    }

    const ClosureExternalStorage &storage;
};

// Hashed as 32-bit words, the way NEO::Hash reads them, so no value is read through a pointer of another type.
template <typename... ValuesT>
uint64_t hashValues(const ValuesT &...values) {
    const std::array<uint64_t, sizeof...(ValuesT)> wideValues{static_cast<uint64_t>(values)...};
    std::array<uint32_t, 2 * sizeof...(ValuesT)> words{};
    for (size_t i = 0; i < wideValues.size(); ++i) {
        words[2 * i] = static_cast<uint32_t>(wideValues[i]);
        words[2 * i + 1] = static_cast<uint32_t>(wideValues[i] >> 32);
    }
    return NEO::Hash::hash(reinterpret_cast<const char *>(words.data()), sizeof(words));
}

uint64_t getKernelKey(const Kernel *kernel) {
    if (nullptr == kernel) {
        return 0;
    }
    const auto kernelId = getKernelId(*kernel);
    return hashValues(kernelId.moduleId, kernelId.kernelOrdinal);
}

template <typename DescT>
const DescT *findExtension(const void *pNext, ze_structure_type_ext_t stype) {
    return L0::PNextRange{pNext}.get<DescT>(static_cast<ze_structure_type_t>(stype));
}

template <typename RegionT>
uint64_t getRegionKey(const RegionT *region) {
    return (nullptr == region) ? 0 : hashValues(region->width, region->height, region->depth);
}

enum class LaunchFamily : uint8_t {
    regular,
    cooperative,
    indirect,
    multipleIndirect,
};

// No default case, a newly captured API doesn't compile until it is keyed or listed here.
constexpr bool hasNoOperationKey(CaptureApi api) {
    switch (api) {
    case CaptureApi::zeCommandListAppendLaunchKernel:
    case CaptureApi::zeCommandListAppendLaunchCooperativeKernel:
    case CaptureApi::zeCommandListAppendLaunchKernelIndirect:
    case CaptureApi::zeCommandListAppendLaunchKernelWithParameters:
    case CaptureApi::zeCommandListAppendLaunchKernelWithArguments:
    case CaptureApi::zeCommandListAppendLaunchMultipleKernelsIndirect:
    case CaptureApi::zeCommandListAppendMemoryCopy:
    case CaptureApi::zeCommandListAppendMemoryCopyWithParameters:
    case CaptureApi::zeCommandListAppendMemoryCopyFromContext:
    case CaptureApi::zeCommandListAppendMemoryCopyRegion:
    case CaptureApi::zeCommandListAppendImageCopyRegion:
    case CaptureApi::zeCommandListAppendImageCopyToMemory:
    case CaptureApi::zeCommandListAppendImageCopyFromMemory:
    case CaptureApi::zeCommandListAppendImageCopyToMemoryExt:
    case CaptureApi::zeCommandListAppendImageCopyFromMemoryExt:
    case CaptureApi::zeCommandListAppendMemoryFill:
    case CaptureApi::zeCommandListAppendMemoryFillWithParameters:
        return false;
    case CaptureApi::NoopedCommandListFailedFunction:
    case CaptureApi::zeCommandListGetNextCommandIdExp:
    case CaptureApi::zeCommandListGetNextCommandIdWithKernelsExp:
    case CaptureApi::zeCommandListGetNextCommandIdExt:
    case CaptureApi::zeCommandListGetNextCommandIdWithKernelsExt:
    case CaptureApi::zeCommandListAppendWriteGlobalTimestamp:
    case CaptureApi::zeCommandListAppendBarrier:
    case CaptureApi::zeCommandListAppendMemoryRangesBarrier:
    case CaptureApi::zeCommandListAppendImageCopy:
    case CaptureApi::zeCommandListAppendMemoryPrefetch:
    case CaptureApi::zeCommandListAppendMemAdvise:
    case CaptureApi::zeCommandListAppendSignalEvent:
    case CaptureApi::zeCommandListAppendWaitOnEvents:
    case CaptureApi::zeCommandListAppendEventReset:
    case CaptureApi::zeCommandListAppendQueryKernelTimestamps:
    case CaptureApi::zeCommandListAppendSignalExternalSemaphoreExt:
    case CaptureApi::zeCommandListAppendWaitExternalSemaphoreExt:
    case CaptureApi::zeCommandListAppendHostFunction:
    case CaptureApi::zetCommandListAppendMetricStreamerMarker:
    case CaptureApi::zetCommandListAppendMetricQueryBegin:
    case CaptureApi::zetCommandListAppendMetricQueryEnd:
    case CaptureApi::zetCommandListAppendMetricMemoryBarrier:
    case CaptureApi::zetCommandListAppendMarkerExp:
    case CaptureApi::zeCommandListAppendSignalEventWithParameters:
    case CaptureApi::zeCommandListAppendWaitOnEventsWithParameters:
        return true;
    }
    return true;
}

// Launches are keyed by launch family and kernel, or by the kernel group a mutable launch can switch between;
// copies and fills by their sizes only.
struct OperationKeyReader {
    template <CaptureApi api>
    uint64_t operator()(const Closure<api> &closure) const {
        if constexpr (requires { closure.indirectArgs.capturedLaunchKernelState; }) {
            const void *pNext = closure.indirectArgs.capturedLaunchKernelState ? closure.indirectArgs.capturedLaunchKernelState->clonedPNext : nullptr;
            const auto *cooperativeDesc = findExtension<ze_command_list_append_launch_kernel_param_cooperative_desc_t>(pNext, ZE_STRUCTURE_TYPE_COMMAND_LIST_APPEND_PARAM_COOPERATIVE_DESC);
            const auto family = ((nullptr != cooperativeDesc) && cooperativeDesc->isCooperative) ? LaunchFamily::cooperative : LaunchFamily::regular;
            return hashValues(family, getLaunchedKernelsKey(closure.indirectArgs.capturedKernel.get(), pNext));
        } else if constexpr (requires { closure.indirectArgs.capturedKernel; }) {
            constexpr auto family = (CaptureApi::zeCommandListAppendLaunchCooperativeKernel == api) ? LaunchFamily::cooperative
                                    : (CaptureApi::zeCommandListAppendLaunchKernelIndirect == api)  ? LaunchFamily::indirect
                                                                                                    : LaunchFamily::regular;
            return hashValues(family, getKernelKey(closure.indirectArgs.capturedKernel.get()));
        } else if constexpr (requires { closure.indirectArgs.capturedKernels; }) {
            uint64_t key = hashValues(LaunchFamily::multipleIndirect);
            for (const auto &capturedKernel : closure.indirectArgs.capturedKernels) {
                key = hashValues(key, getKernelKey(capturedKernel.get()));
            }
            return key;
        } else if constexpr ((CaptureApi::zeCommandListAppendMemoryCopy == api) || (CaptureApi::zeCommandListAppendMemoryCopyWithParameters == api) ||
                             (CaptureApi::zeCommandListAppendMemoryCopyFromContext == api)) {
            return hashValues(closure.apiArgs.size);
        } else if constexpr ((CaptureApi::zeCommandListAppendMemoryFill == api) || (CaptureApi::zeCommandListAppendMemoryFillWithParameters == api)) {
            return hashValues(closure.apiArgs.patternSize, closure.apiArgs.size);
        } else if constexpr ((CaptureApi::zeCommandListAppendMemoryCopyRegion == api)) {
            return hashValues(getRegionKey(storage.getCopyRegion(closure.indirectArgs.dstRegion)), getRegionKey(storage.getCopyRegion(closure.indirectArgs.srcRegion)));
        } else if constexpr ((CaptureApi::zeCommandListAppendImageCopyRegion == api)) {
            return hashValues(getRegionKey(storage.getImageRegion(closure.indirectArgs.dstRegion)), getRegionKey(storage.getImageRegion(closure.indirectArgs.srcRegion)));
        } else if constexpr ((CaptureApi::zeCommandListAppendImageCopyToMemory == api) || (CaptureApi::zeCommandListAppendImageCopyToMemoryExt == api)) {
            return getRegionKey(storage.getImageRegion(closure.indirectArgs.srcRegion));
        } else if constexpr ((CaptureApi::zeCommandListAppendImageCopyFromMemory == api) || (CaptureApi::zeCommandListAppendImageCopyFromMemoryExt == api)) {
            return getRegionKey(storage.getImageRegion(closure.indirectArgs.dstRegion));
        } else {
            static_assert(hasNoOperationKey(api));
            return 0;
        }
    }

    uint64_t operator()(int) const {
        return 0;
    }

    static uint64_t getLaunchedKernelsKey(const Kernel *kernel, const void *pNext) {
        const auto *kernelGroupDesc = findExtension<ze_mutable_kernel_data_exp_desc_t>(pNext, ZE_STRUCTURE_TYPE_MUTABLE_KERNEL_DATA_EXP_DESC);
        if ((nullptr == kernelGroupDesc) || (0 == kernelGroupDesc->numKernels)) {
            return getKernelKey(kernel);
        }
        StackVec<uint64_t, 8> kernelKeys;
        for (uint32_t i = 0; i < kernelGroupDesc->numKernels; ++i) {
            kernelKeys.push_back(getKernelKey(Kernel::fromHandle(kernelGroupDesc->phKernelGroup[i])));
        }
        std::sort(kernelKeys.begin(), kernelKeys.end()); // the group is a set of kernels
        uint64_t key = 0;
        for (const auto kernelKey : kernelKeys) {
            key = hashValues(key, kernelKey);
        }
        return key;
    }

    const ClosureExternalStorage &storage;
};

struct ConversionContext {
    DependencyGraph dependencyGraph;
    std::unordered_map<const L0::Graph *, ChainId> chains;
    std::unordered_map<ze_event_handle_t, EdgeKind> forkJoinEdgeKinds;
};

void addChains(ConversionContext &context, const L0::Graph &graph, ChainId parent) {
    const auto chain = context.dependencyGraph.addChain(&graph, parent);
    context.chains[&graph] = chain;
    for (const auto &[_, forkJoinInfo] : graph.getJoinedForks()) {
        context.forkJoinEdgeKinds.insert_or_assign(forkJoinInfo.forkEvent, EdgeKind::fork);
        context.forkJoinEdgeKinds.try_emplace(forkJoinInfo.joinEvent, EdgeKind::join);
    }
    for (const auto &[_, forkInfo] : graph.getUnjoinedForks()) {
        context.forkJoinEdgeKinds.insert_or_assign(forkInfo.forkEvent, EdgeKind::fork);
    }
    for (const auto *subgraph : graph.getSubgraphs()) {
        addChains(context, *subgraph, chain);
    }
}

template <typename FunctionT>
void forEachCommandInRecordingOrder(const L0::Graph &root, FunctionT &&function) {
    for (const auto &segment : root.getOrderedCommands()) {
        const auto &commands = segment.subgraph->getCapturedCommands();
        const CommandEventsReader reader{segment.subgraph->getExternalStorage()};
        for (uint32_t i = 0; i < segment.numCommands; ++i) {
            const auto commandId = segment.subBegin + i;
            function(*segment.subgraph, commandId, commands[commandId], std::visit(reader, commands[commandId]));
        }
    }
}

bool isForkJoinOnlyNode(const DependencyGraph &dependencyGraph, NodeId id) {
    const auto &node = dependencyGraph.getNode(id);
    // barriers are kept, they order and flush beyond the events they carry
    if (((NodeKind::eventSignal != node.kind) && (NodeKind::eventWait != node.kind)) ||
        (ExternalDependency::none != node.externalDependencies)) {
        return false;
    }
    bool hasForkOrJoinEdge = false;
    for (const auto *edgeIds : {&node.inEdges, &node.outEdges}) {
        for (const auto edgeId : *edgeIds) {
            const auto kind = dependencyGraph.getEdge(edgeId).kind;
            if (EdgeKind::userEvent == kind) {
                return false;
            }
            hasForkOrJoinEdge |= (EdgeKind::sequential != kind);
        }
    }
    return hasForkOrJoinEdge;
}

void contractNode(DependencyGraph &dependencyGraph, NodeId id) {
    const auto &node = dependencyGraph.getNode(id);
    for (const auto inEdgeId : node.inEdges) {
        const auto inEdge = dependencyGraph.getEdge(inEdgeId);
        for (const auto outEdgeId : node.outEdges) {
            const auto outEdge = dependencyGraph.getEdge(outEdgeId);
            const auto kind = (EdgeKind::sequential != inEdge.kind) ? inEdge.kind : outEdge.kind;
            dependencyGraph.addEdge(inEdge.from, outEdge.to, kind);
        }
    }
    dependencyGraph.removeNode(id);
}

} // namespace

DependencyGraph toDependencyGraph(const L0::Graph &root, bool withOperationKeys) {
    UNRECOVERABLE_IF((false == root.closed()) || (nullptr != root.getParentGraph()));
    ConversionContext context;
    addChains(context, root, invalidChainId);
    auto &dependencyGraph = context.dependencyGraph;

    std::unordered_set<ze_event_handle_t> signaledInGraph;
    forEachCommandInRecordingOrder(root, [&](const L0::Graph &, CapturedCommandId, const CapturedCommand &, const CommandEvents &events) {
        if (nullptr != events.signalEvent) {
            signaledInGraph.insert(events.signalEvent);
        }
    });

    std::unordered_map<ze_event_handle_t, NodeId> lastSignal;
    std::vector<NodeId> elidedNodes;
    forEachCommandInRecordingOrder(root, [&](const L0::Graph &subgraph, CapturedCommandId commandId, const CapturedCommand &command, const CommandEvents &events) {
        ExternalDependencyFlags externalDependencies = events.graphExternalWait ? ExternalDependency::externalWait : ExternalDependency::none;
        for (const auto waitEvent : events.waitEvents) {
            if ((nullptr != waitEvent) && (false == signaledInGraph.contains(waitEvent))) {
                externalDependencies |= ExternalDependency::externalWait;
            }
        }
        if ((nullptr != events.signalEvent) && (events.graphExternalSignal || L0::Event::fromHandle(events.signalEvent)->isExternalEvent())) {
            externalDependencies |= ExternalDependency::externalSignal;
        }

        const auto api = static_cast<CaptureApi>(command.index());
        const auto kind = classifyNodeKind(api);
        const auto chainId = context.chains.at(&subgraph);
        const auto node = dependencyGraph.addNode(DependencyNode{.kind = kind.value_or(NodeKind::failed),
                                                                 .externalDependencies = externalDependencies,
                                                                 .api = api,
                                                                 .chain = chainId,
                                                                 .operationKey = withOperationKeys ? std::visit(OperationKeyReader{subgraph.getExternalStorage()}, command) : 0u,
                                                                 .origin = NodeOrigin{.subgraph = &subgraph, .commandId = commandId}});
        const auto &chainNodes = dependencyGraph.getChains()[chainId].nodes;
        if (chainNodes.size() > 1) {
            dependencyGraph.addEdge(chainNodes[chainNodes.size() - 2], node, EdgeKind::sequential);
        }
        for (const auto waitEvent : events.waitEvents) {
            auto signal = lastSignal.find(waitEvent);
            if (lastSignal.end() == signal) {
                continue;
            }
            auto forkJoinKind = context.forkJoinEdgeKinds.find(waitEvent);
            dependencyGraph.addEdge(signal->second, node, (context.forkJoinEdgeKinds.end() != forkJoinKind) ? forkJoinKind->second : EdgeKind::userEvent);
        }
        if (nullptr != events.signalEvent) {
            lastSignal[events.signalEvent] = node;
        }
        if (false == kind.has_value()) {
            elidedNodes.push_back(node);
        }
    });

    for (NodeId id = 0; id < dependencyGraph.getNodes().size(); ++id) {
        if (isForkJoinOnlyNode(dependencyGraph, id)) {
            elidedNodes.push_back(id);
        }
    }
    for (const auto id : elidedNodes) {
        contractNode(dependencyGraph, id);
    }
    return std::move(context.dependencyGraph);
}

TopologyMatch areTopologicallyIdentical(const L0::Graph &a, const L0::Graph &b, const TopologyCompareOptions &options) {
    return areTopologicallyIdentical(a.getTopologySignature(options), b.getTopologySignature(options));
}

} // namespace L0::GraphIR

namespace L0 {

const GraphIR::TopologySignature &Graph::getTopologySignature(const GraphIR::TopologyCompareOptions &options) const {
    for (const auto &signature : topologySignatures) {
        if (signature->options == options) {
            return *signature;
        }
    }
    topologySignatures.push_back(std::make_unique<GraphIR::TopologySignature>(GraphIR::computeTopologySignature(GraphIR::toDependencyGraph(*this, GraphIR::NodeEquivalence::byOperation == options.nodeEquivalence), options)));
    return *topologySignatures.back();
}

} // namespace L0
