/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/experimental/source/graph/graph_ir.h"

#include "shared/source/helpers/debug_helpers.h"

#include <algorithm>

namespace L0::GraphIR {

namespace {

template <typename ContainerT>
void eraseValue(ContainerT &container, typename ContainerT::value_type value) {
    auto it = std::find(container.begin(), container.end(), value);
    UNRECOVERABLE_IF(it == container.end());
    std::copy(it + 1, container.end(), it);
    container.pop_back();
}

} // namespace

ChainId DependencyGraph::addChain(const L0::Graph *source, ChainId parent) {
    UNRECOVERABLE_IF((invalidChainId != parent) && (parent >= chains.size()));
    chains.push_back(DependencyChain{.source = source, .parent = parent, .nodes = {}});
    return static_cast<ChainId>(chains.size() - 1);
}

NodeId DependencyGraph::addNode(const DependencyNode &node) {
    UNRECOVERABLE_IF((invalidChainId != node.chain) && (node.chain >= chains.size()));
    const auto id = static_cast<NodeId>(nodes.size());
    nodes.push_back(node);
    auto &added = nodes.back();
    added.removed = false;
    added.inEdges.clear();
    added.outEdges.clear();
    if (invalidChainId != added.chain) {
        chains[added.chain].nodes.push_back(id);
    }
    ++numNodes;
    return id;
}

EdgeId DependencyGraph::findEdge(NodeId from, NodeId to) const {
    const auto &outEdges = nodes[from].outEdges;
    const auto &inEdges = nodes[to].inEdges;
    const auto &shorterEdges = (outEdges.size() <= inEdges.size()) ? outEdges : inEdges;
    auto it = std::find_if(shorterEdges.begin(), shorterEdges.end(), [&](EdgeId e) { return (edges[e].from == from) && (edges[e].to == to); });
    return (it == shorterEdges.end()) ? invalidEdgeId : *it;
}

EdgeId DependencyGraph::addEdge(NodeId from, NodeId to, EdgeKind kind) {
    UNRECOVERABLE_IF((from >= nodes.size()) || (to >= nodes.size()));
    UNRECOVERABLE_IF(nodes[from].removed || nodes[to].removed);
    if (const auto existing = findEdge(from, to); invalidEdgeId != existing) {
        return existing;
    }
    const auto id = static_cast<EdgeId>(edges.size());
    edges.push_back(DependencyEdge{.from = from, .to = to, .kind = kind, .removed = false});
    nodes[from].outEdges.push_back(id);
    nodes[to].inEdges.push_back(id);
    ++numEdges;
    return id;
}

void DependencyGraph::removeEdge(EdgeId id) {
    UNRECOVERABLE_IF(id >= edges.size());
    auto &edge = edges[id];
    if (edge.removed) {
        return;
    }
    edge.removed = true;
    eraseValue(nodes[edge.from].outEdges, id);
    eraseValue(nodes[edge.to].inEdges, id);
    --numEdges;
}

void DependencyGraph::removeNode(NodeId id) {
    UNRECOVERABLE_IF(id >= nodes.size());
    auto &node = nodes[id];
    if (node.removed) {
        return;
    }
    for (const auto edgeId : node.inEdges) {
        auto &edge = edges[edgeId];
        edge.removed = true;
        --numEdges;
        if (edge.from != id) {
            eraseValue(nodes[edge.from].outEdges, edgeId);
        }
    }
    for (const auto edgeId : node.outEdges) {
        auto &edge = edges[edgeId];
        if (edge.removed) {
            continue; // self-loop, already removed with the in-edges
        }
        edge.removed = true;
        --numEdges;
        eraseValue(nodes[edge.to].inEdges, edgeId);
    }
    node.inEdges.clear();
    node.outEdges.clear();
    if (invalidChainId != node.chain) {
        eraseValue(chains[node.chain].nodes, id);
    }
    node.removed = true;
    --numNodes;
}

CompactRemap DependencyGraph::compact() {
    CompactRemap remap;
    remap.nodes.resize(nodes.size(), invalidNodeId);
    remap.edges.resize(edges.size(), invalidEdgeId);

    std::vector<DependencyNode> compactedNodes;
    compactedNodes.reserve(numNodes);
    for (NodeId oldId = 0; oldId < nodes.size(); ++oldId) {
        if (nodes[oldId].removed) {
            continue;
        }
        remap.nodes[oldId] = static_cast<NodeId>(compactedNodes.size());
        compactedNodes.push_back(std::move(nodes[oldId]));
    }

    std::vector<DependencyEdge> compactedEdges;
    compactedEdges.reserve(numEdges);
    for (EdgeId oldId = 0; oldId < edges.size(); ++oldId) {
        if (edges[oldId].removed) {
            continue;
        }
        remap.edges[oldId] = static_cast<EdgeId>(compactedEdges.size());
        const auto &edge = edges[oldId];
        compactedEdges.push_back(DependencyEdge{.from = remap.nodes[edge.from], .to = remap.nodes[edge.to], .kind = edge.kind, .removed = false});
    }

    for (auto &node : compactedNodes) {
        for (auto &edgeId : node.inEdges) {
            edgeId = remap.edges[edgeId];
        }
        for (auto &edgeId : node.outEdges) {
            edgeId = remap.edges[edgeId];
        }
    }
    for (auto &chain : chains) {
        for (auto &nodeId : chain.nodes) {
            nodeId = remap.nodes[nodeId];
        }
    }

    nodes = std::move(compactedNodes);
    edges = std::move(compactedEdges);
    return remap;
}

std::vector<NodeId> DependencyGraph::getSources() const {
    std::vector<NodeId> sources;
    for (NodeId id = 0; id < nodes.size(); ++id) {
        if ((false == nodes[id].removed) && nodes[id].inEdges.empty()) {
            sources.push_back(id);
        }
    }
    return sources;
}

std::vector<NodeId> DependencyGraph::getSinks() const {
    std::vector<NodeId> sinks;
    for (NodeId id = 0; id < nodes.size(); ++id) {
        if ((false == nodes[id].removed) && nodes[id].outEdges.empty()) {
            sinks.push_back(id);
        }
    }
    return sinks;
}

std::optional<std::vector<NodeId>> DependencyGraph::getTopologicalOrder() const {
    // order doubles as the queue of ready nodes
    std::vector<NodeId> order;
    order.reserve(numNodes);
    std::vector<uint32_t> pendingInEdges(nodes.size(), 0);
    for (NodeId id = 0; id < nodes.size(); ++id) {
        if (nodes[id].removed) {
            continue;
        }
        pendingInEdges[id] = static_cast<uint32_t>(nodes[id].inEdges.size());
        if (0 == pendingInEdges[id]) {
            order.push_back(id);
        }
    }

    for (size_t i = 0; i < order.size(); ++i) {
        for (const auto edgeId : nodes[order[i]].outEdges) {
            const auto to = edges[edgeId].to;
            if (0 == --pendingInEdges[to]) {
                order.push_back(to);
            }
        }
    }

    if (order.size() != numNodes) {
        return std::nullopt; // cycle
    }
    return order;
}

uint32_t DependencyGraph::reduceTransitively() {
    const auto order = getTopologicalOrder();
    if (false == order.has_value()) {
        return 0;
    }

    std::vector<uint32_t> position(nodes.size(), 0);
    for (uint32_t i = 0; i < order->size(); ++i) {
        position[(*order)[i]] = i;
    }

    // reachable[u] = nodes reachable from u, indexed by position in the topological order
    const size_t wordsPerNode = (order->size() + 63) / 64;
    std::vector<uint64_t> reachable(order->size() * wordsPerNode, 0);
    auto reachableFrom = [&](NodeId id) { return reachable.data() + position[id] * wordsPerNode; };

    std::vector<EdgeId> redundantEdges;
    for (auto it = order->rbegin(); it != order->rend(); ++it) {
        const auto id = *it;
        auto *reachableFromId = reachableFrom(id);
        for (const auto edgeId : nodes[id].outEdges) {
            const auto *reachableFromTo = reachableFrom(edges[edgeId].to);
            for (size_t word = 0; word < wordsPerNode; ++word) {
                reachableFromId[word] |= reachableFromTo[word];
            }
        }
        // an edge is redundant when its target is reachable through another successor
        for (const auto edgeId : nodes[id].outEdges) {
            const auto to = position[edges[edgeId].to];
            const auto mask = 1ull << (to % 64);
            if (0 != (reachableFromId[to / 64] & mask)) {
                redundantEdges.push_back(edgeId);
            }
            reachableFromId[to / 64] |= mask;
        }
    }

    for (const auto edgeId : redundantEdges) {
        removeEdge(edgeId);
    }
    return static_cast<uint32_t>(redundantEdges.size());
}

} // namespace L0::GraphIR
