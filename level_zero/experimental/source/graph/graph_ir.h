/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/source/utilities/stackvec.h"

#include "level_zero/experimental/source/graph/graph_captured_apis.h"

#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace L0 {
struct Graph;

// Dependency graph of a recorded graph: operations as nodes and dependencies as explicit edges,
// independent of the command lists and events that expressed them.
namespace GraphIR {

using NodeId = uint32_t;
using EdgeId = uint32_t;
using ChainId = uint32_t;
constexpr NodeId invalidNodeId = std::numeric_limits<NodeId>::max();
constexpr EdgeId invalidEdgeId = std::numeric_limits<EdgeId>::max();
constexpr ChainId invalidChainId = std::numeric_limits<ChainId>::max();

enum class NodeKind : uint8_t {
    kernel,
    copy,
    fill,
    barrier,
    hostFunction,
    memoryHint,
    timestamp,
    eventSignal,
    eventWait,
    eventReset,
    semaphoreSignal,
    semaphoreWait,
    profiling,
    failed,
};

// No default case, so that a newly captured API doesn't compile until it is classified.
// std::nullopt for MCL bookkeeping commands, which are not operations.
constexpr std::optional<NodeKind> classifyNodeKind(CaptureApi api) {
    switch (api) {
    case CaptureApi::zeCommandListAppendLaunchKernel:
    case CaptureApi::zeCommandListAppendLaunchCooperativeKernel:
    case CaptureApi::zeCommandListAppendLaunchKernelIndirect:
    case CaptureApi::zeCommandListAppendLaunchKernelWithParameters:
    case CaptureApi::zeCommandListAppendLaunchKernelWithArguments:
    case CaptureApi::zeCommandListAppendLaunchMultipleKernelsIndirect:
        return NodeKind::kernel;
    case CaptureApi::zeCommandListAppendMemoryCopy:
    case CaptureApi::zeCommandListAppendMemoryCopyRegion:
    case CaptureApi::zeCommandListAppendMemoryCopyFromContext:
    case CaptureApi::zeCommandListAppendMemoryCopyWithParameters:
    case CaptureApi::zeCommandListAppendImageCopy:
    case CaptureApi::zeCommandListAppendImageCopyRegion:
    case CaptureApi::zeCommandListAppendImageCopyToMemory:
    case CaptureApi::zeCommandListAppendImageCopyFromMemory:
    case CaptureApi::zeCommandListAppendImageCopyToMemoryExt:
    case CaptureApi::zeCommandListAppendImageCopyFromMemoryExt:
        return NodeKind::copy;
    case CaptureApi::zeCommandListAppendMemoryFill:
    case CaptureApi::zeCommandListAppendMemoryFillWithParameters:
        return NodeKind::fill;
    case CaptureApi::zeCommandListAppendBarrier:
    case CaptureApi::zeCommandListAppendMemoryRangesBarrier:
        return NodeKind::barrier;
    case CaptureApi::zeCommandListAppendHostFunction:
        return NodeKind::hostFunction;
    case CaptureApi::zeCommandListAppendMemoryPrefetch:
    case CaptureApi::zeCommandListAppendMemAdvise:
        return NodeKind::memoryHint;
    case CaptureApi::zeCommandListAppendWriteGlobalTimestamp:
    case CaptureApi::zeCommandListAppendQueryKernelTimestamps:
        return NodeKind::timestamp;
    case CaptureApi::zeCommandListAppendSignalEvent:
    case CaptureApi::zeCommandListAppendSignalEventWithParameters:
        return NodeKind::eventSignal;
    case CaptureApi::zeCommandListAppendWaitOnEvents:
    case CaptureApi::zeCommandListAppendWaitOnEventsWithParameters:
        return NodeKind::eventWait;
    case CaptureApi::zeCommandListAppendEventReset:
        return NodeKind::eventReset;
    case CaptureApi::zeCommandListAppendSignalExternalSemaphoreExt:
        return NodeKind::semaphoreSignal;
    case CaptureApi::zeCommandListAppendWaitExternalSemaphoreExt:
        return NodeKind::semaphoreWait;
    case CaptureApi::zetCommandListAppendMetricStreamerMarker:
    case CaptureApi::zetCommandListAppendMetricQueryBegin:
    case CaptureApi::zetCommandListAppendMetricQueryEnd:
    case CaptureApi::zetCommandListAppendMetricMemoryBarrier:
    case CaptureApi::zetCommandListAppendMarkerExp:
        return NodeKind::profiling;
    case CaptureApi::NoopedCommandListFailedFunction:
        return NodeKind::failed;
    case CaptureApi::zeCommandListGetNextCommandIdExp:
    case CaptureApi::zeCommandListGetNextCommandIdWithKernelsExp:
    case CaptureApi::zeCommandListGetNextCommandIdExt:
    case CaptureApi::zeCommandListGetNextCommandIdWithKernelsExt:
        return std::nullopt;
    }
    return std::nullopt;
}

enum class EdgeKind : uint8_t {
    sequential,
    fork,
    join,
    userEvent,
};

struct NodeOrigin {
    const Graph *subgraph = nullptr;
    CapturedCommandId commandId = 0;
};

// A wait on an event signaled only later in the graph depends on the previous execution of the graph,
// it is neither an edge nor an external dependency.
using ExternalDependencyFlags = uint8_t;
namespace ExternalDependency {
constexpr ExternalDependencyFlags none = 0;
constexpr ExternalDependencyFlags externalWait = 1 << 0;
constexpr ExternalDependencyFlags externalSignal = 1 << 1;
} // namespace ExternalDependency

struct DependencyNode {
    NodeKind kind = NodeKind::kernel;
    ExternalDependencyFlags externalDependencies = ExternalDependency::none;
    bool removed = false;
    CaptureApi api = CaptureApi::NoopedCommandListFailedFunction;
    ChainId chain = invalidChainId;
    // What the operation runs: launch family and kernel (or kernel group of a mutable launch), sizes of copies and fills.
    uint64_t operationKey = 0;
    NodeOrigin origin;
    StackVec<EdgeId, 3> inEdges;
    StackVec<EdgeId, 3> outEdges;
};

struct DependencyEdge {
    NodeId from = invalidNodeId;
    NodeId to = invalidNodeId;
    EdgeKind kind = EdgeKind::sequential;
    bool removed = false;
};

// Operations recorded on one (sub)graph, in recording order.
struct DependencyChain {
    const Graph *source = nullptr;
    ChainId parent = invalidChainId;
    std::vector<NodeId> nodes;
};

struct CompactRemap {
    std::vector<NodeId> nodes;
    std::vector<EdgeId> edges;
};

// Ids stay stable when nodes and edges are removed, compact() renumbers them densely.
class DependencyGraph {
  public:
    ChainId addChain(const L0::Graph *source, ChainId parent);
    NodeId addNode(const DependencyNode &node);
    // A duplicate edge is not added, the existing one keeps its kind.
    EdgeId addEdge(NodeId from, NodeId to, EdgeKind kind);
    void removeNode(NodeId id);
    void removeEdge(EdgeId id);
    CompactRemap compact();

    std::span<const DependencyNode> getNodes() const { return nodes; }
    std::span<const DependencyEdge> getEdges() const { return edges; }
    std::span<const DependencyChain> getChains() const { return chains; }
    const DependencyNode &getNode(NodeId id) const { return nodes[id]; }
    const DependencyEdge &getEdge(EdgeId id) const { return edges[id]; }
    EdgeId findEdge(NodeId from, NodeId to) const;
    uint32_t getNumNodes() const { return numNodes; }
    uint32_t getNumEdges() const { return numEdges; }

    std::vector<NodeId> getSources() const;
    std::vector<NodeId> getSinks() const;
    std::optional<std::vector<NodeId>> getTopologicalOrder() const;

    // Removes edges implied by longer paths (e.g. extra event waits), so the same order of execution expressed
    // differently compares as equal. Nodes are kept, barriers included. Does nothing on a graph with a cycle.
    uint32_t reduceTransitively();

  protected:
    std::vector<DependencyNode> nodes;
    std::vector<DependencyEdge> edges;
    std::vector<DependencyChain> chains;
    uint32_t numNodes = 0;
    uint32_t numEdges = 0;
};

// Edges come from in-order execution and from every wait matched with the latest signal of its event
// recorded before it; fork/join bookkeeping only labels them, as it doesn't keep repeated joins.
// Event signals and waits that only fork or join chains are removed with their dependencies kept.
// Operation keys are filled only when requested.
DependencyGraph toDependencyGraph(const L0::Graph &root, bool withOperationKeys = false);

enum class NodeEquivalence : uint8_t {
    byKind,
    byApi,
    byOperation,
};

struct TopologyCompareOptions {
    NodeEquivalence nodeEquivalence = NodeEquivalence::byKind;
    bool compareEdgeKinds = false;
    bool compareExternalDependencies = true;

    bool operator==(const TopologyCompareOptions &) const = default;
};

// Computed once per graph and reused for comparisons. Different hashes prove different topologies,
// equal canonical forms prove identical ones; anything else needs the search on reducedGraph.
struct TopologySignature {
    TopologyCompareOptions options;
    uint32_t numNodes = 0;
    uint32_t numEdges = 0;
    uint64_t labelsHash = 0;
    uint64_t hash = 0;
    std::vector<uint64_t> canonicalForm;
    std::vector<NodeId> canonicalOrder;
    std::vector<uint64_t> stableColors;
    DependencyGraph reducedGraph;
};

TopologySignature computeTopologySignature(DependencyGraph graph, const TopologyCompareOptions &options);

enum class TopologyMismatch : uint8_t {
    none,
    options,
    nodeCount,
    edgeCount,
    nodeLabels,
    structure,
    undecided, // search limit reached or graph with a cycle, treat as not identical
};

struct TopologyMatch {
    TopologyMismatch reason = TopologyMismatch::none;

    bool identical() const { return TopologyMismatch::none == reason; }

    std::vector<NodeId> mapping; // node id of the reduced graph A -> node id of the reduced graph B
    std::string details;
};

TopologyMatch areTopologicallyIdentical(const TopologySignature &a, const TopologySignature &b);
TopologyMatch areTopologicallyIdentical(const DependencyGraph &a, const DependencyGraph &b, const TopologyCompareOptions &options);
// Uses the signatures stored in the graphs.
TopologyMatch areTopologicallyIdentical(const L0::Graph &a, const L0::Graph &b, const TopologyCompareOptions &options);

} // namespace GraphIR
} // namespace L0
