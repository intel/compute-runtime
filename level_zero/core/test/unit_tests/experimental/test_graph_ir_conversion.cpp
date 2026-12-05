/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/api/internal/l0_graph.h"
#include "level_zero/core/source/helpers/pnext.h"
#include "level_zero/core/test/unit_tests/experimental/test_graph_fixture.h"
#include "level_zero/core/test/unit_tests/mocks/mock_kernel.h"
#include "level_zero/core/test/unit_tests/mocks/mock_module.h"
#include "level_zero/experimental/source/graph/graph.h"
#include "level_zero/experimental/source/graph/graph_ir.h"

#include "gtest/gtest.h"

#include <memory>
#include <optional>
#include <vector>

namespace L0 {
namespace ult {

using namespace L0::GraphIR;

static_assert(NodeKind::kernel == classifyNodeKind(CaptureApi::zeCommandListAppendLaunchKernelWithArguments));
static_assert(NodeKind::copy == classifyNodeKind(CaptureApi::zeCommandListAppendImageCopyToMemoryExt));
static_assert(NodeKind::fill == classifyNodeKind(CaptureApi::zeCommandListAppendMemoryFillWithParameters));
static_assert(NodeKind::failed == classifyNodeKind(CaptureApi::NoopedCommandListFailedFunction));
static_assert(std::nullopt == classifyNodeKind(CaptureApi::zeCommandListGetNextCommandIdWithKernelsExt));

namespace {

std::optional<EdgeKind> findEdgeKind(const DependencyGraph &graph, NodeId from, NodeId to) {
    for (const auto edgeId : graph.getNode(from).outEdges) {
        if (graph.getEdge(edgeId).to == to) {
            return graph.getEdge(edgeId).kind;
        }
    }
    return std::nullopt;
}

} // namespace

struct GraphIrConversionTest : Test<GraphFixture> {
    void SetUp() override {
        Test<GraphFixture>::SetUp();
        module = std::make_unique<Mock<Module>>(this->device, nullptr);
        kernel = std::make_unique<Mock<KernelImp>>(device->getNEODevice()->getGmmHelper());
        kernel->setModule(module.get());
        ze_command_queue_desc_t cmdQueueDesc = {ZE_STRUCTURE_TYPE_COMMAND_QUEUE_DESC};
        ASSERT_EQ(ZE_RESULT_SUCCESS, zeCommandListCreateImmediate(context->toHandle(), device->toHandle(), &cmdQueueDesc, &childCmdListHandle));
        forkEventHandle = createCounterBasedEvent(context, device, false);
        joinEventHandle = createCounterBasedEvent(context, device, false);
    }

    void TearDown() override {
        if (nullptr != graphHandle) {
            EXPECT_EQ(ZE_RESULT_SUCCESS, L0::zeGraphDestroyExp(graphHandle));
        }
        for (auto recordedGraph : recordedGraphs) {
            EXPECT_EQ(ZE_RESULT_SUCCESS, L0::zeGraphDestroyExp(recordedGraph));
        }
        EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventDestroy(forkEventHandle));
        EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventDestroy(joinEventHandle));
        EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListDestroy(childCmdListHandle));
        // the kernel destructor reads the descriptor of its immutable data
        kernel->sharedState->kernelImmData = &kernel->immutableData;
        if (secondKernel) {
            secondKernel->sharedState->kernelImmData = &secondKernel->immutableData;
        }
        secondKernel.reset();
        kernel.reset();
        module.reset();
        Test<GraphFixture>::TearDown();
    }

    struct ForkJoinNodes {
        NodeId copy = invalidNodeId;
        NodeId fill = invalidNodeId;
        NodeId launch = invalidNodeId;
    };

    ForkJoinNodes expectForkJoinDiamond(const DependencyGraph &dependencyGraph) {
        EXPECT_EQ(2u, dependencyGraph.getChains().size());
        if (2u != dependencyGraph.getChains().size()) {
            return {};
        }
        const auto &rootChain = dependencyGraph.getChains()[0];
        const auto &childChain = dependencyGraph.getChains()[1];
        EXPECT_EQ(0u, childChain.parent);
        EXPECT_EQ(2u, rootChain.nodes.size());
        EXPECT_EQ(1u, childChain.nodes.size());
        if ((2u != rootChain.nodes.size()) || (1u != childChain.nodes.size())) {
            return {};
        }
        ForkJoinNodes nodes{.copy = rootChain.nodes[0], .fill = rootChain.nodes[1], .launch = childChain.nodes[0]};
        EXPECT_EQ(NodeKind::copy, dependencyGraph.getNode(nodes.copy).kind);
        EXPECT_EQ(NodeKind::fill, dependencyGraph.getNode(nodes.fill).kind);
        EXPECT_EQ(NodeKind::kernel, dependencyGraph.getNode(nodes.launch).kind);
        EXPECT_EQ(3u, dependencyGraph.getNumNodes());
        EXPECT_EQ(3u, dependencyGraph.getNumEdges());
        EXPECT_EQ(EdgeKind::sequential, findEdgeKind(dependencyGraph, nodes.copy, nodes.fill));
        EXPECT_EQ(EdgeKind::fork, findEdgeKind(dependencyGraph, nodes.copy, nodes.launch));
        EXPECT_EQ(EdgeKind::join, findEdgeKind(dependencyGraph, nodes.launch, nodes.fill));
        return nodes;
    }

    // two kernels of the module, at positions 0 and 1
    Mock<KernelImp> &addSecondKernel() {
        module->kernelImmData.push_back(std::make_unique<KernelImmutableData>(device));
        module->kernelImmData.push_back(std::make_unique<KernelImmutableData>(device));
        module->kernelImmData[1]->setKernelOrdinal(1);
        kernel->sharedState->kernelImmData = module->kernelImmData[0].get();
        secondKernel = std::make_unique<Mock<KernelImp>>(device->getNEODevice()->getGmmHelper());
        secondKernel->setModule(module.get());
        secondKernel->sharedState->kernelImmData = module->kernelImmData[1].get();
        return *secondKernel;
    }

    // for tests recording several graphs, destroyed in TearDown
    const L0::Graph &endRecording() {
        ze_graph_handle_t recordedGraph = nullptr;
        EXPECT_EQ(ZE_RESULT_SUCCESS, L0::zeCommandListEndGraphCaptureExp(immCmdListHandle, &recordedGraph, nullptr));
        recordedGraphs.push_back(recordedGraph);
        return *L0::Graph::fromHandle(recordedGraph);
    }

    const L0::Graph &endCapture() {
        EXPECT_EQ(ZE_RESULT_SUCCESS, L0::zeCommandListEndGraphCaptureExp(immCmdListHandle, &graphHandle, nullptr));
        return *L0::Graph::fromHandle(graphHandle);
    }

    GraphsCleanupGuard graphCleanup;
    std::unique_ptr<Mock<Module>> module;
    std::unique_ptr<Mock<KernelImp>> kernel;
    std::unique_ptr<Mock<KernelImp>> secondKernel;
    ze_group_count_t groupCount = {1, 1, 1};
    uint64_t memA[16] = {};
    uint64_t memB[16] = {};
    ze_command_list_handle_t childCmdListHandle = nullptr;
    ze_event_handle_t forkEventHandle = nullptr;
    ze_event_handle_t joinEventHandle = nullptr;
    ze_graph_handle_t graphHandle = nullptr;
    std::vector<ze_graph_handle_t> recordedGraphs;
};

TEST_F(GraphIrConversionTest, GivenSingleCommandListRecordingWhenConvertingThenOneChainOfSequentialNodesIsCreated) {
    ASSERT_EQ(ZE_RESULT_SUCCESS, L0::zeCommandListBeginGraphCaptureExp(immCmdListHandle, nullptr));
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListAppendMemoryCopy(immCmdListHandle, memA, memB, sizeof(memA), nullptr, 0, nullptr));
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListAppendMemoryFill(immCmdListHandle, memA, memB, 4, sizeof(memA), nullptr, 0, nullptr));
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListAppendLaunchKernel(immCmdListHandle, kernel->toHandle(), &groupCount, nullptr, 0, nullptr));
    const auto &graph = endCapture();

    auto dependencyGraph = toDependencyGraph(graph);

    ASSERT_EQ(1u, dependencyGraph.getChains().size());
    const auto &chain = dependencyGraph.getChains()[0];
    EXPECT_EQ(&graph, chain.source);
    EXPECT_EQ(invalidChainId, chain.parent);

    ASSERT_EQ(3u, chain.nodes.size());
    EXPECT_EQ(3u, dependencyGraph.getNumNodes());
    EXPECT_EQ(2u, dependencyGraph.getNumEdges());
    const auto copy = chain.nodes[0];
    const auto fill = chain.nodes[1];
    const auto launch = chain.nodes[2];
    EXPECT_EQ(NodeKind::copy, dependencyGraph.getNode(copy).kind);
    EXPECT_EQ(NodeKind::fill, dependencyGraph.getNode(fill).kind);
    EXPECT_EQ(NodeKind::kernel, dependencyGraph.getNode(launch).kind);
    EXPECT_EQ(CaptureApi::zeCommandListAppendLaunchKernel, dependencyGraph.getNode(launch).api);
    EXPECT_EQ(&graph, dependencyGraph.getNode(launch).origin.subgraph);
    EXPECT_EQ(2u, dependencyGraph.getNode(launch).origin.commandId);
    EXPECT_EQ(EdgeKind::sequential, findEdgeKind(dependencyGraph, copy, fill));
    EXPECT_EQ(EdgeKind::sequential, findEdgeKind(dependencyGraph, fill, launch));
    for (const auto &node : dependencyGraph.getNodes()) {
        EXPECT_EQ(ExternalDependency::none, node.externalDependencies);
    }
}

TEST_F(GraphIrConversionTest, GivenMclCommandIdBetweenCommandsWhenConvertingThenItIsRemovedAndCommandsStayConnected) {
    ASSERT_EQ(ZE_RESULT_SUCCESS, L0::zeCommandListBeginGraphCaptureExp(immCmdListHandle, nullptr));
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListAppendMemoryCopy(immCmdListHandle, memA, memB, sizeof(memA), nullptr, 0, nullptr));
    ze_mutable_command_id_exp_desc_t commandIdDesc{};
    uint64_t commandId = 0U;
    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->getGraphCaptureTarget()->capture<CaptureApi::zeCommandListGetNextCommandIdExp>(immCmdListHandle, &commandIdDesc, &commandId));
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListAppendLaunchKernel(immCmdListHandle, kernel->toHandle(), &groupCount, nullptr, 0, nullptr));
    const auto &graph = endCapture();
    ASSERT_EQ(3u, graph.getCapturedCommands().size());

    auto dependencyGraph = toDependencyGraph(graph);

    const auto &nodes = dependencyGraph.getChains()[0].nodes;
    ASSERT_EQ(2u, nodes.size());
    EXPECT_EQ(2u, dependencyGraph.getNumNodes());
    EXPECT_EQ(NodeKind::copy, dependencyGraph.getNode(nodes[0]).kind);
    EXPECT_EQ(NodeKind::kernel, dependencyGraph.getNode(nodes[1]).kind);
    EXPECT_EQ(1u, dependencyGraph.getNumEdges());
    EXPECT_EQ(EdgeKind::sequential, findEdgeKind(dependencyGraph, nodes[0], nodes[1]));

    ASSERT_EQ(ZE_RESULT_SUCCESS, L0::zeCommandListBeginGraphCaptureExp(immCmdListHandle, nullptr));
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListAppendMemoryCopy(immCmdListHandle, memA, memB, sizeof(memA), nullptr, 0, nullptr));
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListAppendLaunchKernel(immCmdListHandle, kernel->toHandle(), &groupCount, nullptr, 0, nullptr));
    EXPECT_TRUE(areTopologicallyIdentical(graph, endRecording(), {.nodeEquivalence = NodeEquivalence::byApi}).identical());
}

TEST_F(GraphIrConversionTest, GivenForkAndJoinThroughOperationsWhenConvertingThenForkAndJoinEdgesConnectChains) {
    ASSERT_EQ(ZE_RESULT_SUCCESS, L0::zeCommandListBeginGraphCaptureExp(immCmdListHandle, nullptr));
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListAppendMemoryCopy(immCmdListHandle, memA, memB, sizeof(memA), forkEventHandle, 0, nullptr));
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListAppendLaunchKernel(childCmdListHandle, kernel->toHandle(), &groupCount, joinEventHandle, 1, &forkEventHandle));
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListAppendMemoryFill(immCmdListHandle, memA, memB, 4, sizeof(memA), nullptr, 1, &joinEventHandle));
    const auto &graph = endCapture();

    auto dependencyGraph = toDependencyGraph(graph);

    const auto nodes = expectForkJoinDiamond(dependencyGraph);
    ASSERT_NE(invalidNodeId, nodes.copy);
    EXPECT_EQ(graph.getSubgraphs()[0], dependencyGraph.getChains()[1].source);

    EXPECT_EQ(1u, dependencyGraph.reduceTransitively());
    EXPECT_FALSE(findEdgeKind(dependencyGraph, nodes.copy, nodes.fill).has_value());
}

TEST_F(GraphIrConversionTest, GivenForkAndJoinThroughEventSignalsAndWaitsWhenConvertingThenTheyAreRemovedAndDependenciesKept) {
    ASSERT_EQ(ZE_RESULT_SUCCESS, L0::zeCommandListBeginGraphCaptureExp(immCmdListHandle, nullptr));
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListAppendMemoryCopy(immCmdListHandle, memA, memB, sizeof(memA), nullptr, 0, nullptr));
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListAppendSignalEvent(immCmdListHandle, forkEventHandle));
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListAppendWaitOnEvents(childCmdListHandle, 1, &forkEventHandle));
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListAppendLaunchKernel(childCmdListHandle, kernel->toHandle(), &groupCount, nullptr, 0, nullptr));
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListAppendSignalEvent(childCmdListHandle, joinEventHandle));
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListAppendWaitOnEvents(immCmdListHandle, 1, &joinEventHandle));
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListAppendMemoryFill(immCmdListHandle, memA, memB, 4, sizeof(memA), nullptr, 0, nullptr));
    const auto &graph = endCapture();

    expectForkJoinDiamond(toDependencyGraph(graph));
}

TEST_F(GraphIrConversionTest, GivenForkAndJoinThroughBarriersWhenConvertingThenBarriersAreKept) {
    ASSERT_EQ(ZE_RESULT_SUCCESS, L0::zeCommandListBeginGraphCaptureExp(immCmdListHandle, nullptr));
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListAppendMemoryCopy(immCmdListHandle, memA, memB, sizeof(memA), nullptr, 0, nullptr));
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListAppendBarrier(immCmdListHandle, forkEventHandle, 0, nullptr));
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListAppendBarrier(childCmdListHandle, nullptr, 1, &forkEventHandle));
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListAppendLaunchKernel(childCmdListHandle, kernel->toHandle(), &groupCount, nullptr, 0, nullptr));
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListAppendBarrier(childCmdListHandle, joinEventHandle, 0, nullptr));
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListAppendBarrier(immCmdListHandle, nullptr, 1, &joinEventHandle));
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListAppendMemoryFill(immCmdListHandle, memA, memB, 4, sizeof(memA), nullptr, 0, nullptr));
    const auto &graph = endCapture();

    auto dependencyGraph = toDependencyGraph(graph);

    ASSERT_EQ(2u, dependencyGraph.getChains().size());
    const auto &rootNodes = dependencyGraph.getChains()[0].nodes;
    const auto &childNodes = dependencyGraph.getChains()[1].nodes;
    ASSERT_EQ(4u, rootNodes.size());
    ASSERT_EQ(3u, childNodes.size());
    for (const auto id : {rootNodes[1], rootNodes[2], childNodes[0], childNodes[2]}) {
        EXPECT_EQ(NodeKind::barrier, dependencyGraph.getNode(id).kind);
    }
    EXPECT_EQ(7u, dependencyGraph.getNumEdges());
    EXPECT_EQ(EdgeKind::fork, findEdgeKind(dependencyGraph, rootNodes[1], childNodes[0]));
    EXPECT_EQ(EdgeKind::join, findEdgeKind(dependencyGraph, childNodes[2], rootNodes[2]));
}

TEST_F(GraphIrConversionTest, GivenEventsSignaledAndWaitedOutsideGraphWhenConvertingThenExternalDependenciesAreSet) {
    auto externalEventHandle = createCounterBasedEvent(context, device, true);
    auto signaledEventHandle = createCounterBasedEvent(context, device, true);

    ASSERT_EQ(ZE_RESULT_SUCCESS, L0::zeCommandListBeginGraphCaptureExp(immCmdListHandle, nullptr));
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListAppendMemoryCopy(immCmdListHandle, memA, memB, sizeof(memA), nullptr, 1, &externalEventHandle));
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListAppendMemoryFill(immCmdListHandle, memA, memB, 4, sizeof(memA), signaledEventHandle, 0, nullptr));
    const auto &graph = endCapture();

    auto dependencyGraph = toDependencyGraph(graph);

    const auto &chain = dependencyGraph.getChains()[0];
    ASSERT_EQ(2u, chain.nodes.size());
    EXPECT_EQ(ExternalDependency::externalWait, dependencyGraph.getNode(chain.nodes[0]).externalDependencies);
    EXPECT_EQ(ExternalDependency::externalSignal, dependencyGraph.getNode(chain.nodes[1]).externalDependencies);

    EXPECT_EQ(ZE_RESULT_SUCCESS, L0::zeGraphDestroyExp(graphHandle));
    graphHandle = nullptr;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventDestroy(externalEventHandle));
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventDestroy(signaledEventHandle));
}

TEST_F(GraphIrConversionTest, GivenWaitOnEventSignaledLaterInGraphWhenConvertingThenNoEdgeAndNoExternalWaitIsAdded) {
    auto eventHandle = createCounterBasedEvent(context, device, true);

    ASSERT_EQ(ZE_RESULT_SUCCESS, L0::zeCommandListBeginGraphCaptureExp(immCmdListHandle, nullptr));
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListAppendMemoryCopy(immCmdListHandle, memA, memB, sizeof(memA), nullptr, 1, &eventHandle));
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListAppendMemoryFill(immCmdListHandle, memA, memB, 4, sizeof(memA), eventHandle, 0, nullptr));
    const auto &graph = endCapture();

    auto dependencyGraph = toDependencyGraph(graph);

    const auto &chain = dependencyGraph.getChains()[0];
    ASSERT_EQ(2u, chain.nodes.size());
    EXPECT_EQ(ExternalDependency::none, dependencyGraph.getNode(chain.nodes[0]).externalDependencies);
    EXPECT_EQ(1u, dependencyGraph.getNumEdges());
    EXPECT_EQ(EdgeKind::sequential, findEdgeKind(dependencyGraph, chain.nodes[0], chain.nodes[1]));

    EXPECT_EQ(ZE_RESULT_SUCCESS, L0::zeGraphDestroyExp(graphHandle));
    graphHandle = nullptr;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventDestroy(eventHandle));
}

TEST_F(GraphIrConversionTest, GivenGraphExternalFlagOnAppendWhenConvertingThenExternalDependencyIsSetOnThatNodeOnly) {
    auto waitedEventHandle = createCounterBasedEvent(context, device, false);
    auto signaledEventHandle = createCounterBasedEvent(context, device, false);
    ze_event_exp_flags_desc_t eventFlagsDesc = {ZE_STRUCTURE_TYPE_EVENT_EXP_FLAGS_DESC, nullptr, ZE_EVENT_EXP_FLAG_APPEND_GRAPH_EXTERNAL};

    ASSERT_EQ(ZE_RESULT_SUCCESS, L0::zeCommandListBeginGraphCaptureExp(immCmdListHandle, nullptr));
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListAppendMemoryCopy(immCmdListHandle, memA, memB, sizeof(memA), waitedEventHandle, 0, nullptr));
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListAppendWaitOnEventsWithParameters(immCmdListHandle, &eventFlagsDesc, 1, &waitedEventHandle));
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListAppendSignalEventWithParameters(immCmdListHandle, &eventFlagsDesc, signaledEventHandle));
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListAppendMemoryFill(immCmdListHandle, memA, memB, 4, sizeof(memA), signaledEventHandle, 0, nullptr));
    const auto &graph = endCapture();

    auto dependencyGraph = toDependencyGraph(graph);

    const auto &chain = dependencyGraph.getChains()[0];
    ASSERT_EQ(4u, chain.nodes.size());
    const auto copy = chain.nodes[0];
    const auto wait = chain.nodes[1];
    const auto signal = chain.nodes[2];
    const auto fill = chain.nodes[3];
    EXPECT_EQ(ExternalDependency::none, dependencyGraph.getNode(copy).externalDependencies);
    EXPECT_EQ(NodeKind::eventWait, dependencyGraph.getNode(wait).kind);
    EXPECT_EQ(ExternalDependency::externalWait, dependencyGraph.getNode(wait).externalDependencies);
    EXPECT_EQ(NodeKind::eventSignal, dependencyGraph.getNode(signal).kind);
    EXPECT_EQ(ExternalDependency::externalSignal, dependencyGraph.getNode(signal).externalDependencies);
    EXPECT_EQ(ExternalDependency::none, dependencyGraph.getNode(fill).externalDependencies);
    EXPECT_EQ(EdgeKind::sequential, findEdgeKind(dependencyGraph, copy, wait));

    EXPECT_EQ(ZE_RESULT_SUCCESS, L0::zeGraphDestroyExp(graphHandle));
    graphHandle = nullptr;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventDestroy(waitedEventHandle));
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventDestroy(signaledEventHandle));
}

TEST_F(GraphIrConversionTest, GivenGraphsRecordedBySameCodeWhenComparingThenIdenticalAndSignaturesAreStored) {
    auto record = [this](bool forkKernel) -> const L0::Graph & {
        EXPECT_EQ(ZE_RESULT_SUCCESS, L0::zeCommandListBeginGraphCaptureExp(immCmdListHandle, nullptr));
        EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListAppendMemoryCopy(immCmdListHandle, memA, memB, sizeof(memA), forkEventHandle, 0, nullptr));
        auto kernelCmdList = forkKernel ? childCmdListHandle : immCmdListHandle;
        EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListAppendLaunchKernel(kernelCmdList, kernel->toHandle(), &groupCount, joinEventHandle, 1, &forkEventHandle));
        EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListAppendMemoryFill(immCmdListHandle, memA, memB, 4, sizeof(memA), nullptr, 1, &joinEventHandle));
        return endRecording();
    };
    const auto &graphA = record(true);
    const auto &graphB = record(true);
    const auto &graphWithoutFork = record(false);

    const auto match = areTopologicallyIdentical(graphA, graphB, {});
    EXPECT_TRUE(match.identical()) << match.details;
    const auto &signatureA = graphA.getTopologySignature({});
    EXPECT_EQ(&signatureA, &graphA.getTopologySignature({}));
    EXPECT_NE(&signatureA, &graphA.getTopologySignature({.compareEdgeKinds = true}));
    const auto &signatureB = graphB.getTopologySignature({});
    ASSERT_EQ(signatureA.reducedGraph.getNodes().size(), match.mapping.size());
    for (NodeId id = 0; id < match.mapping.size(); ++id) {
        if (false == signatureA.reducedGraph.getNode(id).removed) {
            const auto &mappedOrigin = signatureB.reducedGraph.getNode(match.mapping[id]).origin;
            EXPECT_EQ(signatureA.reducedGraph.getNode(id).origin.commandId, mappedOrigin.commandId);
        }
    }
    EXPECT_TRUE(areTopologicallyIdentical(graphA, graphWithoutFork, {}).identical());
    EXPECT_FALSE(areTopologicallyIdentical(graphA, graphWithoutFork, {.compareEdgeKinds = true}).identical());
}

TEST_F(GraphIrConversionTest, GivenEmptyClosedGraphWhenCapturingIntoItAgainThenStoredSignaturesAreCleared) {
    ASSERT_EQ(ZE_RESULT_SUCCESS, L0::zeGraphCreateExp(context->toHandle(), &graphHandle, nullptr));
    ASSERT_EQ(ZE_RESULT_SUCCESS, L0::zeCommandListBeginCaptureIntoGraphExp(immCmdListHandle, graphHandle, nullptr));
    ASSERT_EQ(ZE_RESULT_SUCCESS, L0::zeCommandListEndGraphCaptureExp(immCmdListHandle, nullptr, nullptr));
    const auto &graph = *L0::Graph::fromHandle(graphHandle);
    EXPECT_EQ(0u, graph.getTopologySignature({}).numNodes);

    ASSERT_EQ(ZE_RESULT_SUCCESS, L0::zeCommandListBeginCaptureIntoGraphExp(immCmdListHandle, graphHandle, nullptr));
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListAppendMemoryCopy(immCmdListHandle, memA, memB, sizeof(memA), nullptr, 0, nullptr));
    ASSERT_EQ(ZE_RESULT_SUCCESS, L0::zeCommandListEndGraphCaptureExp(immCmdListHandle, nullptr, nullptr));
    EXPECT_EQ(1u, graph.getTopologySignature({}).numNodes);
}

TEST_F(GraphIrConversionTest, GivenDifferentCopySizesOrKernelsWhenComparingByOperationThenOnlyByOperationReportsMismatch) {
    auto &otherKernel = addSecondKernel();

    auto record = [this](size_t copySize, ze_kernel_handle_t kernelHandle) -> const L0::Graph & {
        EXPECT_EQ(ZE_RESULT_SUCCESS, L0::zeCommandListBeginGraphCaptureExp(immCmdListHandle, nullptr));
        EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListAppendMemoryCopy(immCmdListHandle, memA, memB, copySize, nullptr, 0, nullptr));
        EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListAppendLaunchKernel(immCmdListHandle, kernelHandle, &groupCount, nullptr, 0, nullptr));
        return endRecording();
    };
    const auto &graph = record(8, kernel->toHandle());
    const TopologyCompareOptions byOperation{.nodeEquivalence = NodeEquivalence::byOperation};

    EXPECT_TRUE(areTopologicallyIdentical(graph, record(8, kernel->toHandle()), byOperation).identical());
    for (const auto *different : {&record(16, kernel->toHandle()), &record(8, otherKernel.toHandle())}) {
        EXPECT_TRUE(areTopologicallyIdentical(graph, *different, {}).identical());
        EXPECT_EQ(TopologyMismatch::nodeLabels, areTopologicallyIdentical(graph, *different, byOperation).reason);
    }
}

TEST_F(GraphIrConversionTest, GivenCopiesAndFillsWhenComparingByOperationThenOnlySizesAreCompared) {
    uint64_t memC[16] = {};
    auto record = [this](void *dst, size_t size, uint32_t pattern, size_t patternSize) -> const L0::Graph & {
        EXPECT_EQ(ZE_RESULT_SUCCESS, L0::zeCommandListBeginGraphCaptureExp(immCmdListHandle, nullptr));
        EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListAppendMemoryCopy(immCmdListHandle, dst, memB, size, nullptr, 0, nullptr));
        EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListAppendMemoryFill(immCmdListHandle, dst, &pattern, patternSize, size, nullptr, 0, nullptr));
        return endRecording();
    };
    const auto &graph = record(memA, 8, 1u, 4);
    const TopologyCompareOptions byOperation{.nodeEquivalence = NodeEquivalence::byOperation};

    EXPECT_TRUE(areTopologicallyIdentical(graph, record(memC, 8, 2u, 4), byOperation).identical());
    EXPECT_EQ(TopologyMismatch::nodeLabels, areTopologicallyIdentical(graph, record(memA, 16, 1u, 4), byOperation).reason);
    EXPECT_EQ(TopologyMismatch::nodeLabels, areTopologicallyIdentical(graph, record(memA, 8, 1u, 2), byOperation).reason);
}

TEST_F(GraphIrConversionTest, GivenCooperativeOrIndirectLaunchesWhenComparingByOperationThenTheyDifferFromRegularLaunches) {
    ze_command_list_append_launch_kernel_param_cooperative_desc_t cooperativeDesc = {ZE_STRUCTURE_TYPE_COMMAND_LIST_APPEND_PARAM_COOPERATIVE_DESC, nullptr, static_cast<ze_bool_t>(true)};
    auto record = [this](auto appendLaunch) -> const L0::Graph & {
        EXPECT_EQ(ZE_RESULT_SUCCESS, L0::zeCommandListBeginGraphCaptureExp(immCmdListHandle, nullptr));
        EXPECT_EQ(ZE_RESULT_SUCCESS, appendLaunch());
        return endRecording();
    };
    const auto &regular = record([&] { return zeCommandListAppendLaunchKernel(immCmdListHandle, kernel->toHandle(), &groupCount, nullptr, 0, nullptr); });
    const auto &regularWithParameters = record([&] { return zeCommandListAppendLaunchKernelWithParameters(immCmdListHandle, kernel->toHandle(), &groupCount, nullptr, nullptr, 0, nullptr); });
    const auto &cooperative = record([&] { return zeCommandListAppendLaunchCooperativeKernel(immCmdListHandle, kernel->toHandle(), &groupCount, nullptr, 0, nullptr); });
    const auto &cooperativeWithParameters = record([&] { return zeCommandListAppendLaunchKernelWithParameters(immCmdListHandle, kernel->toHandle(), &groupCount, &cooperativeDesc, nullptr, 0, nullptr); });
    const auto &indirect = record([&] { return zeCommandListAppendLaunchKernelIndirect(immCmdListHandle, kernel->toHandle(), &groupCount, nullptr, 0, nullptr); });
    const TopologyCompareOptions byOperation{.nodeEquivalence = NodeEquivalence::byOperation};

    EXPECT_TRUE(areTopologicallyIdentical(regular, regularWithParameters, byOperation).identical());
    EXPECT_TRUE(areTopologicallyIdentical(cooperative, cooperativeWithParameters, byOperation).identical());
    EXPECT_EQ(TopologyMismatch::nodeLabels, areTopologicallyIdentical(regular, cooperative, byOperation).reason);
    EXPECT_EQ(TopologyMismatch::nodeLabels, areTopologicallyIdentical(regular, indirect, byOperation).reason);
    EXPECT_EQ(TopologyMismatch::nodeLabels, areTopologicallyIdentical(cooperative, indirect, byOperation).reason);
    EXPECT_TRUE(areTopologicallyIdentical(regular, indirect, {}).identical());
}

TEST_F(GraphIrConversionTest, GivenMutableLaunchesWithKernelGroupsWhenComparingByOperationThenKernelGroupsAreCompared) {
    constexpr ze_mutable_graph_node_exp_flags_t kernelInstructionFlags = ZE_MUTABLE_GRAPH_NODE_EXP_FLAG_KERNEL_INSTRUCTION | ZE_MUTABLE_GRAPH_NODE_EXP_FLAG_KERNEL_ARGUMENT |
                                                                         ZE_MUTABLE_GRAPH_NODE_EXP_FLAG_GROUP_COUNT | ZE_MUTABLE_GRAPH_NODE_EXP_FLAG_GROUP_SIZE;
    debugManager.flags.OverrideRecordReplayGraphCapability.set(static_cast<int32_t>(ZE_RECORD_REPLAY_GRAPH_EXT_FLAG_MUTABLE_GRAPH));
    debugManager.flags.OverrideMutableGraphCapability.set(static_cast<int32_t>(kernelInstructionFlags));
    auto &otherKernel = addSecondKernel();

    auto record = [&](ze_kernel_handle_t launchedKernel, std::vector<ze_kernel_handle_t> kernelGroup) -> const L0::Graph & {
        ze_mutable_kernel_data_exp_desc_t kernelGroupDesc = {ZE_STRUCTURE_TYPE_MUTABLE_KERNEL_DATA_EXP_DESC, nullptr, static_cast<uint32_t>(kernelGroup.size()), kernelGroup.data()};
        ze_graph_node_handle_t graphNode = nullptr;
        ze_graph_node_exp_desc_t graphNodeDesc = {ZE_STRUCTURE_TYPE_GRAPH_NODE_EXP_DESC, &kernelGroupDesc, kernelInstructionFlags, &graphNode};
        ze_mutable_graph_exp_desc_t mutableGraphDesc = {ZE_STRUCTURE_TYPE_MUTABLE_GRAPH_EXP_DESC};
        EXPECT_EQ(ZE_RESULT_SUCCESS, L0::zeCommandListBeginGraphCaptureExp(immCmdListHandle, &mutableGraphDesc));
        EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListAppendLaunchKernelWithParameters(immCmdListHandle, launchedKernel, &groupCount, &graphNodeDesc, nullptr, 0, nullptr));
        return endRecording();
    };
    const auto &graph = record(kernel->toHandle(), {kernel->toHandle(), otherKernel.toHandle()});
    const TopologyCompareOptions byOperation{.nodeEquivalence = NodeEquivalence::byOperation};

    EXPECT_TRUE(areTopologicallyIdentical(graph, record(otherKernel.toHandle(), {otherKernel.toHandle(), kernel->toHandle()}), byOperation).identical());
    EXPECT_EQ(TopologyMismatch::nodeLabels, areTopologicallyIdentical(graph, record(kernel->toHandle(), {kernel->toHandle()}), byOperation).reason);
}

TEST_F(GraphIrConversionTest, GivenNodeSwitchedToOtherKernelOfItsGroupWhenComparingByOperationThenGraphIsStillIdenticalToUnswitchedOne) {
    debugManager.flags.OverrideRecordReplayGraphCapability.set(static_cast<int32_t>(ZE_RECORD_REPLAY_GRAPH_EXT_FLAG_MUTABLE_GRAPH));
    debugManager.flags.OverrideMutableGraphCapability.set(static_cast<int32_t>(ZE_MUTABLE_GRAPH_NODE_EXP_FLAG_KERNEL_INSTRUCTION));
    auto &otherKernel = addSecondKernel();

    std::vector<ze_kernel_handle_t> kernelGroup{kernel->toHandle(), otherKernel.toHandle()};
    ze_mutable_kernel_data_exp_desc_t kernelGroupDesc = {ZE_STRUCTURE_TYPE_MUTABLE_KERNEL_DATA_EXP_DESC, nullptr, static_cast<uint32_t>(kernelGroup.size()), kernelGroup.data()};
    ze_graph_node_handle_t graphNode = nullptr;
    ze_graph_node_exp_desc_t graphNodeDesc = {ZE_STRUCTURE_TYPE_GRAPH_NODE_EXP_DESC, &kernelGroupDesc, ZE_MUTABLE_GRAPH_NODE_EXP_FLAG_KERNEL_INSTRUCTION, &graphNode};
    ze_mutable_graph_exp_desc_t mutableGraphDesc = {ZE_STRUCTURE_TYPE_MUTABLE_GRAPH_EXP_DESC};
    auto record = [&]() -> const L0::Graph & {
        EXPECT_EQ(ZE_RESULT_SUCCESS, L0::zeCommandListBeginGraphCaptureExp(immCmdListHandle, &mutableGraphDesc));
        EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListAppendLaunchKernelWithParameters(immCmdListHandle, kernel->toHandle(), &groupCount, &graphNodeDesc, nullptr, 0, nullptr));
        return endRecording();
    };
    const auto &graph = record();
    const auto &switchedGraph = record();
    const TopologyCompareOptions byOperation{.nodeEquivalence = NodeEquivalence::byOperation};
    const auto signatureHash = switchedGraph.getTopologySignature(byOperation).hash;

    ze_graph_node_update_launch_kernel_exp_desc_t launchKernelDesc = {ZE_STRUCTURE_TYPE_GRAPH_NODE_UPDATE_LAUNCH_KERNEL_EXP_DESC};
    launchKernelDesc.hKernel = otherKernel.toHandle();
    const void *updateDesc = &launchKernelDesc;
    ASSERT_EQ(ZE_RESULT_SUCCESS, L0::zeGraphNodesUpdateExp(recordedGraphs.back(), 1, &graphNode, &updateDesc, nullptr));

    EXPECT_TRUE(areTopologicallyIdentical(graph, switchedGraph, byOperation).identical());
    EXPECT_EQ(signatureHash, computeTopologySignature(toDependencyGraph(switchedGraph, true), byOperation).hash);
}

TEST_F(GraphIrConversionTest, GivenMutableLaunchWithKernelGroupWhenCapturingThenGraphKeepsItsOwnCopyOfKernelGroup) {
    constexpr ze_mutable_graph_node_exp_flags_t kernelInstructionFlags = ZE_MUTABLE_GRAPH_NODE_EXP_FLAG_KERNEL_INSTRUCTION | ZE_MUTABLE_GRAPH_NODE_EXP_FLAG_KERNEL_ARGUMENT |
                                                                         ZE_MUTABLE_GRAPH_NODE_EXP_FLAG_GROUP_COUNT | ZE_MUTABLE_GRAPH_NODE_EXP_FLAG_GROUP_SIZE;
    debugManager.flags.OverrideRecordReplayGraphCapability.set(static_cast<int32_t>(ZE_RECORD_REPLAY_GRAPH_EXT_FLAG_MUTABLE_GRAPH));
    debugManager.flags.OverrideMutableGraphCapability.set(static_cast<int32_t>(kernelInstructionFlags));
    auto &otherKernel = addSecondKernel();

    std::vector<ze_kernel_handle_t> kernelGroup{kernel->toHandle(), otherKernel.toHandle()};
    ze_mutable_kernel_data_exp_desc_t kernelGroupDesc = {ZE_STRUCTURE_TYPE_MUTABLE_KERNEL_DATA_EXP_DESC, nullptr, static_cast<uint32_t>(kernelGroup.size()), kernelGroup.data()};
    ze_graph_node_handle_t graphNode = nullptr;
    ze_graph_node_exp_desc_t graphNodeDesc = {ZE_STRUCTURE_TYPE_GRAPH_NODE_EXP_DESC, &kernelGroupDesc, kernelInstructionFlags, &graphNode};
    ze_mutable_graph_exp_desc_t mutableGraphDesc = {ZE_STRUCTURE_TYPE_MUTABLE_GRAPH_EXP_DESC};
    ASSERT_EQ(ZE_RESULT_SUCCESS, L0::zeCommandListBeginGraphCaptureExp(immCmdListHandle, &mutableGraphDesc));
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListAppendLaunchKernelWithParameters(immCmdListHandle, kernel->toHandle(), &groupCount, &graphNodeDesc, nullptr, 0, nullptr));
    const auto &graph = endRecording();
    kernelGroup.assign(kernelGroup.size(), nullptr);
    const auto &closure = std::get<Closure<CaptureApi::zeCommandListAppendLaunchKernelWithParameters>>(graph.getCapturedCommands()[0]);
    const auto &state = *closure.indirectArgs.capturedLaunchKernelState;
    const auto *capturedKernelGroupDesc = L0::PNextRange{state.clonedPNext}.get<ze_mutable_kernel_data_exp_desc_t>(static_cast<ze_structure_type_t>(ZE_STRUCTURE_TYPE_MUTABLE_KERNEL_DATA_EXP_DESC));
    ASSERT_NE(nullptr, capturedKernelGroupDesc);
    EXPECT_EQ(state.kernelGroup.data(), capturedKernelGroupDesc->phKernelGroup);
    EXPECT_EQ((std::vector<ze_kernel_handle_t>{kernel->toHandle(), otherKernel.toHandle()}), state.kernelGroup);
}

TEST_F(GraphIrConversionTest, GivenComparisonByKindWhenConvertingThenOperationKeysAreNotComputed) {
    ASSERT_EQ(ZE_RESULT_SUCCESS, L0::zeCommandListBeginGraphCaptureExp(immCmdListHandle, nullptr));
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListAppendMemoryCopy(immCmdListHandle, memA, memB, sizeof(memA), nullptr, 0, nullptr));
    const auto &graph = endCapture();

    EXPECT_EQ(0u, toDependencyGraph(graph).getNodes()[0].operationKey);
    EXPECT_NE(0u, toDependencyGraph(graph, true).getNodes()[0].operationKey);
}

} // namespace ult
} // namespace L0
