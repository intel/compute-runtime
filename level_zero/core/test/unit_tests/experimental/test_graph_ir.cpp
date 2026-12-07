/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/experimental/source/graph/graph_ir.h"

#include "gtest/gtest.h"

#include <algorithm>
#include <vector>

namespace L0 {
namespace ult {

using namespace L0::GraphIR;

namespace {

std::vector<NodeId> addNodes(DependencyGraph &graph, uint32_t count, ChainId chain = invalidChainId) {
    std::vector<NodeId> ids;
    for (uint32_t i = 0; i < count; ++i) {
        ids.push_back(graph.addNode(DependencyNode{.kind = NodeKind::kernel, .chain = chain}));
    }
    return ids;
}

bool hasEdge(const DependencyGraph &graph, NodeId from, NodeId to) {
    const auto &outEdges = graph.getNode(from).outEdges;
    return std::any_of(outEdges.begin(), outEdges.end(), [&](EdgeId e) { return graph.getEdge(e).to == to; });
}

} // namespace

TEST(GraphIrDependencyGraphTest, GivenEmptyGraphThenItHasNoNodesNoEdgesAndEmptyTopologicalOrder) {
    DependencyGraph graph;
    EXPECT_EQ(0u, graph.getNumNodes());
    EXPECT_EQ(0u, graph.getNumEdges());
    EXPECT_TRUE(graph.getSources().empty());
    EXPECT_TRUE(graph.getSinks().empty());
    auto order = graph.getTopologicalOrder();
    ASSERT_TRUE(order.has_value());
    EXPECT_TRUE(order->empty());
    EXPECT_EQ(0u, graph.reduceTransitively());
}

TEST(GraphIrDependencyGraphTest, WhenAddingNodesToChainsThenTheyAreAppendedInOrder) {
    DependencyGraph graph;
    auto root = graph.addChain(nullptr, invalidChainId);
    auto child = graph.addChain(nullptr, root);
    auto a = graph.addNode(DependencyNode{.kind = NodeKind::copy, .chain = root});
    auto b = graph.addNode(DependencyNode{.kind = NodeKind::kernel, .chain = child});
    auto c = graph.addNode(DependencyNode{.kind = NodeKind::fill, .chain = root});

    ASSERT_EQ(2u, graph.getChains().size());
    EXPECT_EQ(invalidChainId, graph.getChains()[root].parent);
    EXPECT_EQ(root, graph.getChains()[child].parent);
    EXPECT_EQ((std::vector<NodeId>{a, c}), graph.getChains()[root].nodes);
    EXPECT_EQ((std::vector<NodeId>{b}), graph.getChains()[child].nodes);
    EXPECT_EQ(3u, graph.getNumNodes());
    EXPECT_EQ(NodeKind::fill, graph.getNode(c).kind);
}

TEST(GraphIrDependencyGraphTest, WhenAddingDuplicateEdgeThenExistingEdgeIsReturnedWhicheverEndHasFewerEdges) {
    DependencyGraph graph;
    auto n = addNodes(graph, 5);
    graph.addEdge(n[0], n[1], EdgeKind::sequential);
    graph.addEdge(n[0], n[2], EdgeKind::fork);
    auto e04 = graph.addEdge(n[0], n[4], EdgeKind::fork);
    auto e34 = graph.addEdge(n[3], n[4], EdgeKind::join);
    graph.addEdge(n[1], n[4], EdgeKind::join);
    graph.addEdge(n[2], n[4], EdgeKind::join);

    EXPECT_EQ(6u, graph.getNumEdges());
    EXPECT_EQ(e04, graph.addEdge(n[0], n[4], EdgeKind::userEvent));
    EXPECT_EQ(e34, graph.addEdge(n[3], n[4], EdgeKind::userEvent));
    EXPECT_EQ(6u, graph.getNumEdges());
    EXPECT_EQ(EdgeKind::fork, graph.getEdge(e04).kind);
}

TEST(GraphIrDependencyGraphTest, WhenRemovingEdgeThenItIsRemovedFromBothNodes) {
    DependencyGraph graph;
    auto n = addNodes(graph, 3);
    auto e01 = graph.addEdge(n[0], n[1], EdgeKind::sequential);
    graph.addEdge(n[0], n[2], EdgeKind::sequential);

    graph.removeEdge(e01);
    graph.removeEdge(e01);

    EXPECT_TRUE(graph.getEdge(e01).removed);
    EXPECT_EQ(1u, graph.getNumEdges());
    EXPECT_FALSE(hasEdge(graph, n[0], n[1]));
    EXPECT_TRUE(hasEdge(graph, n[0], n[2]));
    EXPECT_TRUE(graph.getNode(n[1]).inEdges.empty());
    EXPECT_NE(e01, graph.addEdge(n[0], n[1], EdgeKind::sequential));
}

TEST(GraphIrDependencyGraphTest, WhenRemovingNodeThenItsEdgesAndChainEntryAreRemoved) {
    DependencyGraph graph;
    auto chain = graph.addChain(nullptr, invalidChainId);
    auto n = addNodes(graph, 3, chain);
    graph.addEdge(n[0], n[1], EdgeKind::sequential);
    graph.addEdge(n[1], n[2], EdgeKind::sequential);

    graph.removeNode(n[1]);
    graph.removeNode(n[1]);

    EXPECT_TRUE(graph.getNode(n[1]).removed);
    EXPECT_EQ(2u, graph.getNumNodes());
    EXPECT_EQ(0u, graph.getNumEdges());
    EXPECT_TRUE(graph.getNode(n[0]).outEdges.empty());
    EXPECT_TRUE(graph.getNode(n[2]).inEdges.empty());
    EXPECT_EQ((std::vector<NodeId>{n[0], n[2]}), graph.getChains()[chain].nodes);
    EXPECT_EQ((std::vector<NodeId>{n[0], n[2]}), graph.getSources());
    EXPECT_EQ((std::vector<NodeId>{n[0], n[2]}), graph.getSinks());
}

TEST(GraphIrDependencyGraphTest, GivenRemovedNodesAndEdgesWhenCompactingThenIdsAreDenseAndRemapIsReturned) {
    DependencyGraph graph;
    auto chain = graph.addChain(nullptr, invalidChainId);
    auto n = addNodes(graph, 4, chain);
    graph.addEdge(n[0], n[1], EdgeKind::sequential);
    graph.addEdge(n[1], n[2], EdgeKind::sequential);
    auto e23 = graph.addEdge(n[2], n[3], EdgeKind::sequential);
    auto e03 = graph.addEdge(n[0], n[3], EdgeKind::userEvent);
    graph.removeEdge(e03);
    graph.removeNode(n[1]);

    auto remap = graph.compact();

    EXPECT_EQ((std::vector<NodeId>{0u, invalidNodeId, 1u, 2u}), remap.nodes);
    EXPECT_EQ((std::vector<EdgeId>{invalidEdgeId, invalidEdgeId, 0u, invalidEdgeId}), remap.edges);
    ASSERT_EQ(3u, graph.getNodes().size());
    ASSERT_EQ(1u, graph.getEdges().size());
    EXPECT_EQ(3u, graph.getNumNodes());
    EXPECT_EQ(1u, graph.getNumEdges());
    EXPECT_EQ(remap.nodes[n[2]], graph.getEdge(remap.edges[e23]).from);
    EXPECT_EQ(remap.nodes[n[3]], graph.getEdge(remap.edges[e23]).to);
    EXPECT_EQ(1u, graph.getNode(remap.nodes[n[2]]).outEdges.size());
    ASSERT_EQ(1u, graph.getNode(remap.nodes[n[3]]).inEdges.size());
    EXPECT_EQ(remap.edges[e23], graph.getNode(remap.nodes[n[3]]).inEdges[0]);
    EXPECT_EQ((std::vector<NodeId>{0u, 1u, 2u}), graph.getChains()[chain].nodes);
}

TEST(GraphIrDependencyGraphTest, GivenDagWhenGettingTopologicalOrderThenEveryEdgeGoesForward) {
    DependencyGraph graph;
    auto n = addNodes(graph, 6);
    graph.addEdge(n[5], n[0], EdgeKind::userEvent);
    graph.addEdge(n[0], n[1], EdgeKind::fork);
    graph.addEdge(n[0], n[2], EdgeKind::fork);
    graph.addEdge(n[1], n[3], EdgeKind::join);
    graph.addEdge(n[2], n[3], EdgeKind::join);
    graph.addEdge(n[4], n[3], EdgeKind::userEvent);

    auto order = graph.getTopologicalOrder();
    ASSERT_TRUE(order.has_value());
    ASSERT_EQ(6u, order->size());
    std::vector<size_t> position(n.size());
    for (size_t i = 0; i < order->size(); ++i) {
        position[(*order)[i]] = i;
    }
    for (const auto &edge : graph.getEdges()) {
        EXPECT_LT(position[edge.from], position[edge.to]);
    }
    EXPECT_EQ((std::vector<NodeId>{n[4], n[5]}), graph.getSources());
    EXPECT_EQ((std::vector<NodeId>{n[3]}), graph.getSinks());
}

TEST(GraphIrDependencyGraphTest, GivenCycleWhenGettingTopologicalOrderThenNulloptIsReturned) {
    DependencyGraph graph;
    auto n = addNodes(graph, 3);
    graph.addEdge(n[0], n[1], EdgeKind::sequential);
    graph.addEdge(n[1], n[2], EdgeKind::sequential);
    graph.addEdge(n[2], n[1], EdgeKind::userEvent);

    EXPECT_FALSE(graph.getTopologicalOrder().has_value());
    EXPECT_EQ(0u, graph.reduceTransitively());
    EXPECT_EQ(3u, graph.getNumEdges());
}

TEST(GraphIrDependencyGraphTest, GivenSelfLoopWhenGettingTopologicalOrderThenNulloptIsReturned) {
    DependencyGraph graph;
    auto n = addNodes(graph, 2);
    graph.addEdge(n[0], n[1], EdgeKind::sequential);
    auto loop = graph.addEdge(n[1], n[1], EdgeKind::userEvent);

    EXPECT_FALSE(graph.getTopologicalOrder().has_value());

    graph.removeNode(n[1]);
    EXPECT_TRUE(graph.getEdge(loop).removed);
    EXPECT_EQ(0u, graph.getNumEdges());
    EXPECT_TRUE(graph.getTopologicalOrder().has_value());
}

TEST(GraphIrDependencyGraphTest, GivenEdgesImpliedByOtherPathsWhenReducingTransitivelyThenOnlyImpliedEdgesAreRemoved) {
    DependencyGraph graph;
    auto n = addNodes(graph, 5);
    graph.addEdge(n[0], n[1], EdgeKind::fork);
    graph.addEdge(n[0], n[2], EdgeKind::fork);
    graph.addEdge(n[1], n[3], EdgeKind::join);
    graph.addEdge(n[2], n[3], EdgeKind::join);
    graph.addEdge(n[3], n[4], EdgeKind::sequential);
    graph.addEdge(n[0], n[3], EdgeKind::userEvent);
    graph.addEdge(n[0], n[4], EdgeKind::userEvent);
    graph.addEdge(n[1], n[4], EdgeKind::userEvent);

    EXPECT_EQ(3u, graph.reduceTransitively());

    EXPECT_EQ(5u, graph.getNumEdges());
    EXPECT_TRUE(hasEdge(graph, n[0], n[1]));
    EXPECT_TRUE(hasEdge(graph, n[0], n[2]));
    EXPECT_TRUE(hasEdge(graph, n[1], n[3]));
    EXPECT_TRUE(hasEdge(graph, n[2], n[3]));
    EXPECT_TRUE(hasEdge(graph, n[3], n[4]));
    EXPECT_EQ(0u, graph.reduceTransitively());
}

TEST(GraphIrDependencyGraphTest, GivenMoreThan64NodesWhenReducingTransitivelyThenShortcutAcrossWordBoundaryIsRemoved) {
    DependencyGraph graph;
    auto n = addNodes(graph, 130);
    for (size_t i = 1; i < n.size(); ++i) {
        graph.addEdge(n[i - 1], n[i], EdgeKind::sequential);
    }
    graph.addEdge(n[0], n[129], EdgeKind::userEvent);
    graph.addEdge(n[63], n[65], EdgeKind::userEvent);
    graph.removeNode(n[64]);

    EXPECT_EQ(1u, graph.reduceTransitively());

    EXPECT_FALSE(hasEdge(graph, n[0], n[129]));
    EXPECT_TRUE(hasEdge(graph, n[63], n[65]));
}

} // namespace ult
} // namespace L0
