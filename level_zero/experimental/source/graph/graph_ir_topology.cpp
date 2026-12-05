/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/experimental/source/graph/graph_ir.h"

#include <algorithm>
#include <map>
#include <unordered_map>

namespace L0::GraphIR {

namespace {

constexpr uint64_t searchStepLimit = 1'000'000;
constexpr uint64_t individualizationSalt = 0x5bd1e995u;
constexpr uint64_t twinSalt = 0x165667b1u;
constexpr uint64_t outEdgesSalt = 0x27d4eb2fu;

constexpr uint64_t mix(uint64_t seed, uint64_t value) {
    uint64_t x = seed ^ (value + 0x9e3779b97f4a7c15ull + (seed << 6) + (seed >> 2));
    x ^= x >> 30;
    x *= 0xbf58476d1ce4e5b9ull;
    x ^= x >> 27;
    x *= 0x94d049bb133111ebull;
    x ^= x >> 31;
    return x;
}

uint64_t hashMultiset(std::vector<uint64_t> &&values) {
    std::sort(values.begin(), values.end());
    uint64_t hash = values.size();
    for (const auto value : values) {
        hash = mix(hash, value);
    }
    return hash;
}

uint64_t getNodeLabel(const DependencyNode &node, const TopologyCompareOptions &options) {
    uint64_t label = 0;
    switch (options.nodeEquivalence) {
    case NodeEquivalence::byKind:
        label = static_cast<uint64_t>(node.kind);
        break;
    case NodeEquivalence::byApi:
        label = 0x100u + static_cast<uint64_t>(node.api);
        break;
    case NodeEquivalence::byOperation:
        label = mix(static_cast<uint64_t>(node.kind), node.operationKey);
        break;
    }
    if (options.compareExternalDependencies) {
        label = mix(label, node.externalDependencies);
    }
    return label;
}

uint64_t getEdgeLabel(const DependencyEdge &edge, const TopologyCompareOptions &options) {
    return options.compareEdgeKinds ? (1u + static_cast<uint64_t>(edge.kind)) : 0u;
}

std::vector<NodeId> getLiveNodes(const DependencyGraph &graph) {
    std::vector<NodeId> liveNodes;
    liveNodes.reserve(graph.getNumNodes());
    for (NodeId id = 0; id < graph.getNodes().size(); ++id) {
        if (false == graph.getNode(id).removed) {
            liveNodes.push_back(id);
        }
    }
    return liveNodes;
}

std::vector<uint64_t> getLiveValues(const std::vector<NodeId> &liveNodes, const std::vector<uint64_t> &values) {
    std::vector<uint64_t> liveValues;
    liveValues.reserve(liveNodes.size());
    for (const auto id : liveNodes) {
        liveValues.push_back(values[id]);
    }
    return liveValues;
}

size_t countClasses(const std::vector<NodeId> &liveNodes, const std::vector<uint64_t> &colors, std::vector<uint64_t> &scratch) {
    scratch.clear();
    for (const auto id : liveNodes) {
        scratch.push_back(colors[id]);
    }
    std::sort(scratch.begin(), scratch.end());
    return static_cast<size_t>(std::unique(scratch.begin(), scratch.end()) - scratch.begin());
}

// Longest paths from a source and to a sink separate nodes of long chains without one refinement round per node.
std::vector<uint64_t> getInitialColors(const DependencyGraph &graph, const std::vector<NodeId> &liveNodes, const TopologyCompareOptions &options) {
    std::vector<uint32_t> depth(graph.getNodes().size(), 0);
    std::vector<uint32_t> height(graph.getNodes().size(), 0);
    if (const auto order = graph.getTopologicalOrder(); order.has_value()) {
        for (const auto id : *order) {
            for (const auto edgeId : graph.getNode(id).outEdges) {
                const auto to = graph.getEdge(edgeId).to;
                depth[to] = std::max(depth[to], depth[id] + 1);
            }
        }
        for (auto it = order->rbegin(); it != order->rend(); ++it) {
            for (const auto edgeId : graph.getNode(*it).inEdges) {
                const auto from = graph.getEdge(edgeId).from;
                height[from] = std::max(height[from], height[*it] + 1);
            }
        }
    }
    std::vector<uint64_t> colors(graph.getNodes().size(), 0);
    for (const auto id : liveNodes) {
        colors[id] = mix(mix(getNodeLabel(graph.getNode(id), options), depth[id]), height[id]);
    }
    return colors;
}

// Color refinement (1-dimensional Weisfeiler-Leman) over predecessors and successors.
void refine(const DependencyGraph &graph, const std::vector<NodeId> &liveNodes, const TopologyCompareOptions &options, std::vector<uint64_t> &colors) {
    std::vector<uint64_t> scratch;
    auto numClasses = countClasses(liveNodes, colors, scratch);
    std::vector<uint64_t> refined = colors;
    std::vector<uint64_t> neighbors;
    while (true) {
        for (const auto id : liveNodes) {
            const auto &node = graph.getNode(id);
            neighbors.clear();
            for (const auto edgeId : node.inEdges) {
                const auto &edge = graph.getEdge(edgeId);
                neighbors.push_back(mix(colors[edge.from], getEdgeLabel(edge, options)));
            }
            const auto inHash = hashMultiset(std::move(neighbors));
            neighbors.clear();
            for (const auto edgeId : node.outEdges) {
                const auto &edge = graph.getEdge(edgeId);
                neighbors.push_back(mix(colors[edge.to], getEdgeLabel(edge, options)));
            }
            refined[id] = mix(mix(colors[id], inHash), mix(outEdgesSalt, hashMultiset(std::move(neighbors))));
        }
        const auto refinedNumClasses = countClasses(liveNodes, refined, scratch);
        if (refinedNumClasses == numClasses) {
            return; // stable, keep the previous colors
        }
        numClasses = refinedNumClasses;
        colors.swap(refined);
    }
}

// Twins (same label, predecessors and successors) can be swapped without changing the graph,
// so they can be told apart in any order without individualizing them one by one.
void separateTwins(const DependencyGraph &graph, const std::vector<NodeId> &liveNodes, const TopologyCompareOptions &options, std::vector<uint64_t> &colors) {
    std::map<std::vector<uint64_t>, std::vector<NodeId>> twins;
    for (const auto id : liveNodes) {
        const auto &node = graph.getNode(id);
        std::vector<uint64_t> key{colors[id]};
        std::vector<uint64_t> neighbors;
        for (const auto edgeId : node.inEdges) {
            const auto &edge = graph.getEdge(edgeId);
            neighbors.push_back((static_cast<uint64_t>(edge.from) << 8) | getEdgeLabel(edge, options));
        }
        std::sort(neighbors.begin(), neighbors.end());
        key.insert(key.end(), neighbors.begin(), neighbors.end());
        key.push_back(outEdgesSalt);
        neighbors.clear();
        for (const auto edgeId : node.outEdges) {
            const auto &edge = graph.getEdge(edgeId);
            neighbors.push_back((static_cast<uint64_t>(edge.to) << 8) | getEdgeLabel(edge, options));
        }
        std::sort(neighbors.begin(), neighbors.end());
        key.insert(key.end(), neighbors.begin(), neighbors.end());
        twins[std::move(key)].push_back(id);
    }
    for (const auto &[_, group] : twins) {
        for (uint64_t rank = 1; rank < group.size(); ++rank) {
            colors[group[rank]] = mix(colors[group[rank]], mix(twinSalt, rank));
        }
    }
}

TopologyMatch makeMismatch(TopologyMismatch reason, std::string details) {
    return TopologyMatch{.reason = reason, .details = std::move(details)};
}

// Nodes of A are mapped in topological order, so checking in-edges checks every edge once.
TopologyMatch searchIsomorphism(const TopologySignature &a, const TopologySignature &b) {
    const auto &graphA = a.reducedGraph;
    const auto &graphB = b.reducedGraph;
    const auto order = graphA.getTopologicalOrder();
    if (false == order.has_value()) {
        return makeMismatch(TopologyMismatch::undecided, "graph has a cycle");
    }

    std::unordered_map<uint64_t, std::vector<NodeId>> candidatesByColor;
    for (const auto id : getLiveNodes(graphB)) {
        candidatesByColor[b.stableColors[id]].push_back(id);
    }

    std::vector<NodeId> mapping(graphA.getNodes().size(), invalidNodeId);
    std::vector<bool> usedB(graphB.getNodes().size(), false);
    std::vector<size_t> nextCandidate(order->size(), 0);

    auto isCompatible = [&](NodeId nodeA, NodeId nodeB) {
        const auto &nodeDataA = graphA.getNode(nodeA);
        const auto &nodeDataB = graphB.getNode(nodeB);
        if (usedB[nodeB] || (getNodeLabel(nodeDataA, a.options) != getNodeLabel(nodeDataB, b.options)) ||
            (nodeDataA.inEdges.size() != nodeDataB.inEdges.size()) || (nodeDataA.outEdges.size() != nodeDataB.outEdges.size())) {
            return false;
        }
        return std::all_of(nodeDataA.inEdges.begin(), nodeDataA.inEdges.end(), [&](EdgeId edgeIdA) {
            const auto &edgeA = graphA.getEdge(edgeIdA);
            const auto edgeIdB = graphB.findEdge(mapping[edgeA.from], nodeB);
            return (invalidEdgeId != edgeIdB) && (getEdgeLabel(edgeA, a.options) == getEdgeLabel(graphB.getEdge(edgeIdB), b.options));
        });
    };
    auto mapNextCandidate = [&](size_t position) {
        const auto nodeA = (*order)[position];
        const auto candidates = candidatesByColor.find(a.stableColors[nodeA]);
        if (candidatesByColor.end() == candidates) {
            return false;
        }
        while (nextCandidate[position] < candidates->second.size()) {
            const auto nodeB = candidates->second[nextCandidate[position]++];
            if (isCompatible(nodeA, nodeB)) {
                mapping[nodeA] = nodeB;
                usedB[nodeB] = true;
                return true;
            }
        }
        return false;
    };

    uint64_t steps = 0;
    size_t position = 0;
    while (position < order->size()) {
        if (++steps > searchStepLimit) {
            return makeMismatch(TopologyMismatch::undecided, "search limit reached");
        }
        if (mapNextCandidate(position)) {
            ++position;
            continue;
        }
        nextCandidate[position] = 0;
        if (0 == position) {
            return makeMismatch(TopologyMismatch::structure, "no node correspondence preserves the edges");
        }
        --position;
        const auto previousA = (*order)[position];
        usedB[mapping[previousA]] = false;
        mapping[previousA] = invalidNodeId;
    }
    return TopologyMatch{.mapping = std::move(mapping)};
}

} // namespace

TopologySignature computeTopologySignature(DependencyGraph graph, const TopologyCompareOptions &options) {
    TopologySignature signature{.options = options, .reducedGraph = std::move(graph)};
    auto &reducedGraph = signature.reducedGraph;
    reducedGraph.reduceTransitively();
    signature.numNodes = reducedGraph.getNumNodes();
    signature.numEdges = reducedGraph.getNumEdges();

    const auto liveNodes = getLiveNodes(reducedGraph);
    std::vector<uint64_t> labels(reducedGraph.getNodes().size(), 0);
    for (const auto id : liveNodes) {
        labels[id] = getNodeLabel(reducedGraph.getNode(id), options);
    }
    signature.labelsHash = hashMultiset(getLiveValues(liveNodes, labels));

    auto colors = getInitialColors(reducedGraph, liveNodes, options);
    refine(reducedGraph, liveNodes, options, colors);
    signature.stableColors = colors;
    signature.hash = hashMultiset(getLiveValues(liveNodes, colors));

    // canonical order needs a distinct color per node; ties left by refinement are broken by individualization
    separateTwins(reducedGraph, liveNodes, options, colors);
    refine(reducedGraph, liveNodes, options, colors);
    for (uint64_t individualization = 0;; ++individualization) {
        auto sorted = liveNodes;
        std::sort(sorted.begin(), sorted.end(), [&colors](NodeId a, NodeId b) { return (colors[a] != colors[b]) ? (colors[a] < colors[b]) : (a < b); });
        const auto tie = std::adjacent_find(sorted.begin(), sorted.end(), [&colors](NodeId a, NodeId b) { return colors[a] == colors[b]; });
        if (sorted.end() == tie) {
            signature.canonicalOrder = std::move(sorted);
            break;
        }
        colors[*tie] = mix(colors[*tie], mix(individualizationSalt, individualization));
        refine(reducedGraph, liveNodes, options, colors);
    }

    std::vector<uint32_t> canonicalIndex(reducedGraph.getNodes().size(), 0);
    for (uint32_t i = 0; i < signature.canonicalOrder.size(); ++i) {
        canonicalIndex[signature.canonicalOrder[i]] = i;
    }
    std::vector<uint64_t> successors;
    for (const auto id : signature.canonicalOrder) {
        const auto &node = reducedGraph.getNode(id);
        successors.clear();
        for (const auto edgeId : node.outEdges) {
            const auto &edge = reducedGraph.getEdge(edgeId);
            successors.push_back((static_cast<uint64_t>(canonicalIndex[edge.to]) << 8) | getEdgeLabel(edge, options));
        }
        std::sort(successors.begin(), successors.end());
        signature.canonicalForm.push_back(labels[id]);
        signature.canonicalForm.push_back(successors.size());
        signature.canonicalForm.insert(signature.canonicalForm.end(), successors.begin(), successors.end());
    }
    return signature;
}

TopologyMatch areTopologicallyIdentical(const TopologySignature &a, const TopologySignature &b) {
    if (a.options != b.options) {
        return makeMismatch(TopologyMismatch::options, "signatures computed with different options");
    }
    if (a.numNodes != b.numNodes) {
        return makeMismatch(TopologyMismatch::nodeCount, "node count: " + std::to_string(a.numNodes) + " vs " + std::to_string(b.numNodes));
    }
    if (a.numEdges != b.numEdges) {
        return makeMismatch(TopologyMismatch::edgeCount, "edge count: " + std::to_string(a.numEdges) + " vs " + std::to_string(b.numEdges));
    }
    if (a.labelsHash != b.labelsHash) {
        return makeMismatch(TopologyMismatch::nodeLabels, "nodes of different kinds");
    }
    if (a.hash != b.hash) {
        return makeMismatch(TopologyMismatch::structure, "same nodes, connected differently");
    }
    if (a.canonicalForm == b.canonicalForm) {
        std::vector<NodeId> mapping(a.reducedGraph.getNodes().size(), invalidNodeId);
        for (size_t i = 0; i < a.canonicalOrder.size(); ++i) {
            mapping[a.canonicalOrder[i]] = b.canonicalOrder[i];
        }
        return TopologyMatch{.mapping = std::move(mapping)};
    }
    return searchIsomorphism(a, b);
}

TopologyMatch areTopologicallyIdentical(const DependencyGraph &a, const DependencyGraph &b, const TopologyCompareOptions &options) {
    return areTopologicallyIdentical(computeTopologySignature(a, options), computeTopologySignature(b, options));
}

} // namespace L0::GraphIR
