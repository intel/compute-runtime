/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/experimental/source/graph/graph_ir.h"

#include "gtest/gtest.h"

#include <algorithm>
#include <utility>
#include <vector>

namespace L0 {
namespace ult {

using namespace L0::GraphIR;

namespace {

struct GraphBuilder {
    NodeId node(NodeKind kind, ExternalDependencyFlags externalDependencies = ExternalDependency::none) {
        return graph.addNode(DependencyNode{.kind = kind, .externalDependencies = externalDependencies});
    }
    GraphBuilder &edges(std::initializer_list<std::pair<NodeId, NodeId>> pairs, EdgeKind kind = EdgeKind::sequential) {
        for (const auto &[from, to] : pairs) {
            graph.addEdge(from, to, kind);
        }
        return *this;
    }
    DependencyGraph graph;
};

void expectValidMapping(const TopologySignature &a, const TopologySignature &b, const TopologyMatch &match) {
    ASSERT_TRUE(match.identical()) << match.details;
    const auto &graphA = a.reducedGraph;
    const auto &graphB = b.reducedGraph;
    ASSERT_EQ(graphA.getNodes().size(), match.mapping.size());
    std::vector<bool> used(graphB.getNodes().size(), false);
    for (NodeId id = 0; id < graphA.getNodes().size(); ++id) {
        if (graphA.getNode(id).removed) {
            continue;
        }
        const auto mapped = match.mapping[id];
        ASSERT_LT(mapped, graphB.getNodes().size());
        EXPECT_FALSE(used[mapped]);
        used[mapped] = true;
        EXPECT_EQ(graphA.getNode(id).kind, graphB.getNode(mapped).kind);
    }
    for (const auto &edge : graphA.getEdges()) {
        if (false == edge.removed) {
            EXPECT_NE(invalidEdgeId, graphB.findEdge(match.mapping[edge.from], match.mapping[edge.to]));
        }
    }
}

DependencyGraph makeDiamond(bool reversedCreation) {
    GraphBuilder builder;
    std::vector<NodeKind> kinds = {NodeKind::copy, NodeKind::kernel, NodeKind::kernel, NodeKind::fill};
    std::vector<NodeId> ids(kinds.size());
    for (size_t i = 0; i < kinds.size(); ++i) {
        const auto index = reversedCreation ? (kinds.size() - 1 - i) : i;
        ids[index] = builder.node(kinds[index]);
    }
    const auto copy = ids[0], kernelA = ids[1], kernelB = ids[2], fill = ids[3];
    builder.edges({{copy, kernelA}, {copy, kernelB}}, EdgeKind::fork).edges({{kernelA, fill}, {kernelB, fill}}, EdgeKind::join);
    return std::move(builder.graph);
}

} // namespace

TEST(GraphIrTopologyTest, GivenSameTopologyWithDifferentNodeIdsWhenComparingThenIdenticalWithValidMapping) {
    const auto a = computeTopologySignature(makeDiamond(false), {});
    const auto b = computeTopologySignature(makeDiamond(true), {});

    EXPECT_EQ(a.hash, b.hash);
    EXPECT_EQ(a.canonicalForm, b.canonicalForm);
    const auto match = areTopologicallyIdentical(a, b);
    expectValidMapping(a, b, match);
    EXPECT_TRUE(match.details.empty());
}

TEST(GraphIrTopologyTest, GivenEmptyGraphsWhenComparingThenIdentical) {
    EXPECT_TRUE(areTopologicallyIdentical(DependencyGraph{}, DependencyGraph{}, {}).identical());
}

TEST(GraphIrTopologyTest, GivenSameNodesConnectedDifferentlyWhenComparingThenStructureMismatch) {
    GraphBuilder a;
    auto a0 = a.node(NodeKind::kernel), a1 = a.node(NodeKind::copy), a2 = a.node(NodeKind::kernel), a3 = a.node(NodeKind::copy);
    a.edges({{a0, a1}, {a2, a3}});
    GraphBuilder b;
    auto b0 = b.node(NodeKind::kernel), b1 = b.node(NodeKind::copy), b2 = b.node(NodeKind::kernel);
    b.node(NodeKind::copy);
    b.edges({{b0, b1}, {b2, b1}});

    const auto match = areTopologicallyIdentical(a.graph, b.graph, {});
    EXPECT_EQ(TopologyMismatch::structure, match.reason);
    EXPECT_FALSE(match.details.empty());
    EXPECT_TRUE(match.mapping.empty());
}

TEST(GraphIrTopologyTest, GivenDifferentNodeKindsWhenComparingThenNodeLabelsMismatch) {
    GraphBuilder a;
    a.edges({{a.node(NodeKind::copy), a.node(NodeKind::kernel)}});
    GraphBuilder b;
    b.edges({{b.node(NodeKind::kernel), b.node(NodeKind::kernel)}});

    EXPECT_EQ(TopologyMismatch::nodeLabels, areTopologicallyIdentical(a.graph, b.graph, {}).reason);
}

TEST(GraphIrTopologyTest, GivenDifferentNodeOrEdgeCountsWhenComparingThenCountMismatchWithDetails) {
    GraphBuilder a;
    auto a0 = a.node(NodeKind::kernel), a1 = a.node(NodeKind::kernel), a2 = a.node(NodeKind::kernel);
    a.edges({{a0, a1}});
    GraphBuilder b;
    b.node(NodeKind::kernel);
    b.node(NodeKind::kernel);

    auto match = areTopologicallyIdentical(a.graph, b.graph, {});
    EXPECT_EQ(TopologyMismatch::nodeCount, match.reason);
    EXPECT_EQ("node count: 3 vs 2", match.details);

    b.node(NodeKind::kernel);
    a.edges({{a1, a2}});
    match = areTopologicallyIdentical(a.graph, b.graph, {});
    EXPECT_EQ(TopologyMismatch::edgeCount, match.reason);
    EXPECT_EQ("edge count: 2 vs 0", match.details);
}

TEST(GraphIrTopologyTest, GivenEdgeImpliedByOtherPathWhenComparingThenIdentical) {
    GraphBuilder a;
    auto a0 = a.node(NodeKind::copy), a1 = a.node(NodeKind::kernel), a2 = a.node(NodeKind::fill);
    a.edges({{a0, a1}, {a1, a2}}).edges({{a0, a2}}, EdgeKind::userEvent);
    GraphBuilder b;
    auto b0 = b.node(NodeKind::copy), b1 = b.node(NodeKind::kernel), b2 = b.node(NodeKind::fill);
    b.edges({{b0, b1}, {b1, b2}});

    const auto signatureA = computeTopologySignature(a.graph, {});
    const auto signatureB = computeTopologySignature(b.graph, {});
    EXPECT_EQ(2u, signatureA.numEdges);
    EXPECT_EQ(3u, a.graph.getNumEdges());
    expectValidMapping(signatureA, signatureB, areTopologicallyIdentical(signatureA, signatureB));
}

TEST(GraphIrTopologyTest, GivenSymmetricBranchesWhenComparingThenIdenticalWithValidMapping) {
    GraphBuilder a;
    auto fork = a.node(NodeKind::barrier);
    auto join = a.node(NodeKind::barrier);
    for (int i = 0; i < 5; ++i) {
        auto first = a.node(NodeKind::copy);
        auto second = a.node(NodeKind::kernel);
        a.edges({{fork, first}, {first, second}, {second, join}});
    }
    GraphBuilder b;
    std::vector<std::pair<NodeId, NodeId>> branches;
    for (int i = 0; i < 5; ++i) {
        auto second = b.node(NodeKind::kernel);
        auto first = b.node(NodeKind::copy);
        branches.push_back({first, second});
    }
    auto joinB = b.node(NodeKind::barrier);
    auto forkB = b.node(NodeKind::barrier);
    for (const auto &[first, second] : branches) {
        b.edges({{forkB, first}, {first, second}, {second, joinB}});
    }

    const auto signatureA = computeTopologySignature(a.graph, {});
    const auto signatureB = computeTopologySignature(b.graph, {});
    EXPECT_EQ(signatureA.canonicalForm, signatureB.canonicalForm);
    expectValidMapping(signatureA, signatureB, areTopologicallyIdentical(signatureA, signatureB));
}

TEST(GraphIrTopologyTest, GivenStagesOfManyParallelKernelsAndLongChainWhenComparingThenCanonicalFormsMatch) {
    auto makeStages = [](bool reversedKernels) {
        GraphBuilder builder;
        auto barrier = builder.node(NodeKind::barrier);
        for (int stage = 0; stage < 4; ++stage) {
            std::vector<NodeId> kernels;
            for (int i = 0; i < 200; ++i) {
                kernels.push_back(builder.node(NodeKind::kernel));
            }
            if (reversedKernels) {
                std::reverse(kernels.begin(), kernels.end());
            }
            auto next = builder.node(NodeKind::barrier);
            for (const auto kernel : kernels) {
                builder.edges({{barrier, kernel}, {kernel, next}});
            }
            barrier = next;
        }
        NodeId previous = barrier;
        for (int i = 0; i < 2000; ++i) {
            const auto node = builder.node((0 == i % 3) ? NodeKind::copy : NodeKind::kernel);
            builder.edges({{previous, node}});
            previous = node;
        }
        return std::move(builder.graph);
    };

    const auto a = computeTopologySignature(makeStages(false), {});
    const auto b = computeTopologySignature(makeStages(true), {});
    EXPECT_EQ(a.canonicalForm, b.canonicalForm);
    expectValidMapping(a, b, areTopologicallyIdentical(a, b));
}

TEST(GraphIrTopologyTest, GivenNodesWithDifferentApiOfSameKindWhenComparingThenOnlyByApiReportsMismatch) {
    GraphBuilder a;
    a.graph.addNode(DependencyNode{.kind = NodeKind::kernel, .api = CaptureApi::zeCommandListAppendLaunchKernel});
    GraphBuilder b;
    b.graph.addNode(DependencyNode{.kind = NodeKind::kernel, .api = CaptureApi::zeCommandListAppendLaunchKernelWithArguments});

    EXPECT_TRUE(areTopologicallyIdentical(a.graph, b.graph, {}).identical());
    EXPECT_EQ(TopologyMismatch::nodeLabels, areTopologicallyIdentical(a.graph, b.graph, {.nodeEquivalence = NodeEquivalence::byApi}).reason);
}

TEST(GraphIrTopologyTest, GivenDifferentExternalDependenciesWhenComparingThenMismatchOnlyIfCompared) {
    GraphBuilder a;
    a.node(NodeKind::kernel, ExternalDependency::externalWait);
    GraphBuilder b;
    b.node(NodeKind::kernel);

    EXPECT_EQ(TopologyMismatch::nodeLabels, areTopologicallyIdentical(a.graph, b.graph, {}).reason);
    EXPECT_TRUE(areTopologicallyIdentical(a.graph, b.graph, {.compareExternalDependencies = false}).identical());
}

TEST(GraphIrTopologyTest, GivenDifferentEdgeKindsWhenComparingThenMismatchOnlyIfCompared) {
    GraphBuilder a;
    a.edges({{a.node(NodeKind::copy), a.node(NodeKind::kernel)}}, EdgeKind::fork);
    GraphBuilder b;
    b.edges({{b.node(NodeKind::copy), b.node(NodeKind::kernel)}}, EdgeKind::sequential);

    EXPECT_TRUE(areTopologicallyIdentical(a.graph, b.graph, {}).identical());
    EXPECT_EQ(TopologyMismatch::structure, areTopologicallyIdentical(a.graph, b.graph, {.compareEdgeKinds = true}).reason);
}

TEST(GraphIrTopologyTest, GivenSignaturesWithDifferentOptionsWhenComparingThenOptionsMismatch) {
    const auto graph = makeDiamond(false);
    const auto match = areTopologicallyIdentical(computeTopologySignature(graph, {}), computeTopologySignature(graph, {.compareEdgeKinds = true}));
    EXPECT_EQ(TopologyMismatch::options, match.reason);
}

TEST(GraphIrTopologyTest, GivenEqualHashesButDifferentCanonicalFormsWhenComparingThenExactSearchDecides) {
    const auto a = computeTopologySignature(makeDiamond(false), {});
    auto b = computeTopologySignature(makeDiamond(true), {});
    b.canonicalForm.clear();
    expectValidMapping(a, b, areTopologicallyIdentical(a, b));

    GraphBuilder different;
    auto d0 = different.node(NodeKind::copy), d1 = different.node(NodeKind::kernel), d2 = different.node(NodeKind::kernel), d3 = different.node(NodeKind::fill);
    different.edges({{d1, d0}, {d2, d0}, {d1, d3}, {d2, d3}});
    auto signatureDifferent = computeTopologySignature(different.graph, {});
    signatureDifferent.hash = a.hash;
    signatureDifferent.canonicalForm.clear();
    EXPECT_EQ(TopologyMismatch::structure, areTopologicallyIdentical(a, signatureDifferent).reason);
}

TEST(GraphIrTopologyTest, GivenCyclicGraphsThatRefinementCannotTellApartWhenComparingThenUndecided) {
    GraphBuilder twoTriangles;
    for (int i = 0; i < 2; ++i) {
        auto n0 = twoTriangles.node(NodeKind::kernel), n1 = twoTriangles.node(NodeKind::kernel), n2 = twoTriangles.node(NodeKind::kernel);
        twoTriangles.edges({{n0, n1}, {n1, n2}, {n2, n0}});
    }
    GraphBuilder hexagon;
    std::vector<NodeId> n;
    for (int i = 0; i < 6; ++i) {
        n.push_back(hexagon.node(NodeKind::kernel));
    }
    for (int i = 0; i < 6; ++i) {
        hexagon.edges({{n[i], n[(i + 1) % 6]}});
    }

    const auto a = computeTopologySignature(twoTriangles.graph, {});
    const auto b = computeTopologySignature(hexagon.graph, {});
    EXPECT_EQ(a.hash, b.hash);
    EXPECT_EQ(TopologyMismatch::undecided, areTopologicallyIdentical(a, b).reason);
}

} // namespace ult
} // namespace L0
