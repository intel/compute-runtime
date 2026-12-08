/*
 * Copyright (C) 2025-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/core/test/unit_tests/experimental/test_graph_export.h"

#include "shared/source/os_interface/sys_calls_common.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/helpers/stream_capture.h"
#include "shared/test/common/mocks/mock_io_functions.h"

#include "level_zero/api/core/ze_graph_api_entrypoints.h"
#include "level_zero/api/internal/l0_graph.h"
#include "level_zero/core/test/unit_tests/fixtures/module_fixture.h"
#include "level_zero/core/test/unit_tests/mocks/mock_event.h"
#include "level_zero/core/test/unit_tests/mocks/mock_module.h"
#include "level_zero/experimental/source/graph/graph_captured_apis.h"
#include "level_zero/experimental/source/graph/graph_export.h"
#include "level_zero/include/level_zero/driver_experimental/zex_graph.h"

#include "gtest/gtest.h"

#include <cstdint>

using namespace NEO;

namespace NEO {
namespace SysCalls {
extern std::string getProcessNameResult; // backing value of the ULT getProcessName() stub
} // namespace SysCalls
} // namespace NEO

namespace L0 {
namespace ult {

TEST_F(GraphDotExporterTest, GivenNullFilePathWhenExportToFileThenReturnsInvalidArgument) {
    Graph testGraph{&ctx, {.preallocated = true}};
    auto result = exporter.exportToFile(testGraph, nullptr);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, result);
}

TEST_F(GraphDotExporterTest, GivenEmptyGraphWhenExportToStringThenContainsDigraphHeader) {
    Graph testGraph{&ctx, {.preallocated = true}};

    std::string dot = exporter.exportToString(testGraph);
    EXPECT_NE(dot.find("digraph \"graph\" {"), std::string::npos);
    EXPECT_NE(dot.find("rankdir=TB;"), std::string::npos);
    EXPECT_NE(dot.find("dpi=300;"), std::string::npos);
    EXPECT_NE(dot.find("nodesep=1;"), std::string::npos);
    EXPECT_NE(dot.find("ranksep=1;"), std::string::npos);
    EXPECT_NE(dot.find("node [shape=box, style=filled];"), std::string::npos);
    EXPECT_NE(dot.find("edge [color=black];"), std::string::npos);
    EXPECT_NE(dot.find('}'), std::string::npos);
}

TEST_F(GraphDotExporterTest, GivenGraphWithSingleCommandWhenExportToStringThenContainsCommandNode) {
    Graph testGraph{&ctx, {.preallocated = true}};
    Mock<Event> event;

    Mock<CommandList> cmdlist;
    auto cmdlistHandle = cmdlist.toHandle();
    cmdlist.cmdListType = L0::CommandList::CommandListType::typeImmediate;
    cmdlist.device = this->device;
    testGraph.startCapturingFrom(cmdlist, false);
    testGraph.capture<CaptureApi::zeCommandListAppendBarrier>(cmdlistHandle, &event, 0U, nullptr);
    testGraph.stopCapturing();

    std::string dot = exporter.exportToString(testGraph);
    EXPECT_NE(dot.find("zeCommandListAppendBarrier"), std::string::npos);
    EXPECT_NE(dot.find("L0_S0_C0"), std::string::npos);
}

TEST_F(GraphDotExporterTest, GivenGraphWithMultipleCommandsWhenExportToStringThenContainsSequentialEdges) {
    Graph testGraph{&ctx, {.preallocated = true}};
    Mock<Event> event;
    Mock<CommandList> cmdlist;
    auto cmdlistHandle = cmdlist.toHandle();
    cmdlist.device = this->device;
    testGraph.startCapturingFrom(cmdlist, false);
    cmdlist.cmdListType = L0::CommandList::CommandListType::typeImmediate;

    testGraph.capture<CaptureApi::zeCommandListAppendBarrier>(cmdlistHandle, &event, 0U, nullptr);
    testGraph.capture<CaptureApi::zeCommandListAppendMemoryCopy>(cmdlistHandle, nullptr, nullptr, 0U, nullptr, 0U, nullptr);
    testGraph.stopCapturing();

    std::string dot = exporter.exportToString(testGraph);
    EXPECT_NE(dot.find("L0_S0_C0 -> L0_S0_C1"), std::string::npos);
}

TEST_F(GraphDotExporterTest, WhenWriteHeaderThenGeneratesValidDotHeader) {
    Graph testGraph{&ctx, {.preallocated = true}};

    std::ostringstream dot;
    exporter.writeHeader(dot);
    std::string header = dot.str();

    EXPECT_NE(header.find("digraph \"graph\" {"), std::string::npos);
    EXPECT_NE(header.find("rankdir=TB;"), std::string::npos);
    EXPECT_NE(header.find("nodesep=1;"), std::string::npos);
    EXPECT_NE(header.find("ranksep=1;"), std::string::npos);
    EXPECT_NE(header.find("node [shape=box, style=filled];"), std::string::npos);
    EXPECT_NE(header.find("edge [color=black];"), std::string::npos);
}

TEST_F(GraphDotExporterTest, GivenGraphWithCommandWhenWriteNodesThenGeneratesNodeDefinitions) {
    Graph testGraph{&ctx, {.preallocated = true}};
    Mock<Event> event;
    auto eventHandle = event.toHandle();
    Mock<CommandList> cmdlist;
    auto cmdlistHandle = cmdlist.toHandle();
    cmdlist.cmdListType = L0::CommandList::CommandListType::typeImmediate;
    cmdlist.device = this->device;
    testGraph.startCapturingFrom(cmdlist, false);
    testGraph.capture<CaptureApi::zeCommandListAppendBarrier>(cmdlistHandle, eventHandle, 0U, nullptr);
    testGraph.stopCapturing();

    std::ostringstream dot;
    exporter.writeNodes(dot, testGraph, 0, 0);
    std::string output = dot.str();

    EXPECT_NE(output.find("L0_S0_C0"), std::string::npos);
    EXPECT_NE(output.find("zeCommandListAppendBarrier"), std::string::npos);
}

TEST_F(GraphDotExporterTest, GivenGraphWithMultipleCommandsWhenWriteEdgesThenGeneratesSequentialEdges) {
    Graph testGraph{&ctx, {.preallocated = true}};
    Mock<Event> event;
    auto eventHandle = event.toHandle();
    Mock<CommandList> cmdlist;
    auto cmdlistHandle = cmdlist.toHandle();
    cmdlist.cmdListType = L0::CommandList::CommandListType::typeImmediate;
    cmdlist.device = this->device;
    testGraph.startCapturingFrom(cmdlist, false);
    testGraph.capture<CaptureApi::zeCommandListAppendBarrier>(cmdlistHandle, eventHandle, 0U, nullptr);
    testGraph.capture<CaptureApi::zeCommandListAppendMemoryCopy>(cmdlistHandle, nullptr, nullptr, 0U, nullptr, 0U, nullptr);
    testGraph.stopCapturing();

    std::ostringstream dot;
    exporter.writeEdges(dot, testGraph, 0, 0);
    std::string output = dot.str();

    EXPECT_NE(output.find("L0_S0_C0 -> L0_S0_C1"), std::string::npos);
}

TEST_F(GraphDotExporterTest, GivenGraphWithSingleCommandWhenWriteEdgesThenDoesNotGenerateSequentialSectionComment) {
    Graph testGraph{&ctx, {.preallocated = true}};
    Mock<Event> event;
    auto eventHandle = event.toHandle();
    Mock<CommandList> cmdlist;
    auto cmdlistHandle = cmdlist.toHandle();
    cmdlist.cmdListType = L0::CommandList::CommandListType::typeImmediate;
    cmdlist.device = this->device;
    testGraph.startCapturingFrom(cmdlist, false);
    testGraph.capture<CaptureApi::zeCommandListAppendBarrier>(cmdlistHandle, eventHandle, 0U, nullptr);
    testGraph.stopCapturing();

    std::ostringstream dot;
    exporter.writeEdges(dot, testGraph, 0, 0);
    std::string output = dot.str();

    EXPECT_EQ(output.find("// Sequential edges:"), std::string::npos);
}

TEST_F(GraphDotExporterTest, GivenGraphWithCommandWhenGetCommandNodeLabelThenReturnsCorrectLabel) {
    Graph testGraph{&ctx, {.preallocated = true}};
    Mock<Event> event;
    auto eventHandle = event.toHandle();
    Mock<CommandList> cmdlist;
    auto cmdlistHandle = cmdlist.toHandle();
    cmdlist.cmdListType = L0::CommandList::CommandListType::typeImmediate;
    cmdlist.device = this->device;
    testGraph.startCapturingFrom(cmdlist, false);
    testGraph.capture<CaptureApi::zeCommandListAppendBarrier>(cmdlistHandle, eventHandle, 0U, nullptr);
    testGraph.stopCapturing();

    std::string label = exporter.getCommandNodeLabel(testGraph, 0, "");
    EXPECT_NE(label.find("zeCommandListAppendBarrier"), std::string::npos);
}

TEST_F(GraphDotExporterTest, GivenDifferentCommandTypesWhenGetCommandNodeAttributesThenReturnsCorrectColors) {
    Graph testGraph{&ctx, {.preallocated = true}};
    Mock<Event> event;
    auto eventHandle = event.toHandle();
    Mock<CommandList> cmdlist;
    auto cmdlistHandle = cmdlist.toHandle();
    cmdlist.cmdListType = L0::CommandList::CommandListType::typeImmediate;
    cmdlist.device = this->device;
    testGraph.startCapturingFrom(cmdlist, false);
    testGraph.capture<CaptureApi::zeCommandListAppendBarrier>(cmdlistHandle, eventHandle, 0U, nullptr);
    testGraph.capture<CaptureApi::zeCommandListAppendMemoryCopy>(cmdlistHandle, nullptr, nullptr, 0U, nullptr, 0U, nullptr);
    testGraph.capture<CaptureApi::zeCommandListAppendSignalEvent>(cmdlistHandle, eventHandle);
    testGraph.capture<CaptureApi::zeCommandListAppendImageCopy>(cmdlistHandle, nullptr, nullptr, nullptr, 0U, nullptr);
    testGraph.capture<CaptureApi::zeCommandListAppendWriteGlobalTimestamp>(cmdlistHandle, nullptr, nullptr, 0U, nullptr);
    testGraph.capture<CaptureApi::zeCommandListAppendSignalEventWithParameters>(cmdlistHandle, nullptr, eventHandle);
    testGraph.capture<CaptureApi::NoopedCommandListFailedFunction>(cmdlistHandle);

    testGraph.stopCapturing();

    EXPECT_EQ(exporter.getCommandNodeAttributes(testGraph, 0), ", fillcolor=orange");
    EXPECT_EQ(exporter.getCommandNodeAttributes(testGraph, 1), ", fillcolor=lightblue");
    EXPECT_EQ(exporter.getCommandNodeAttributes(testGraph, 2), ", fillcolor=yellow");
    EXPECT_EQ(exporter.getCommandNodeAttributes(testGraph, 3), ", fillcolor=lightgreen");
    EXPECT_EQ(exporter.getCommandNodeAttributes(testGraph, 4), ", fillcolor=pink");
    EXPECT_EQ(exporter.getCommandNodeAttributes(testGraph, 5), ", fillcolor=yellow");
    EXPECT_EQ(exporter.getCommandNodeAttributes(testGraph, 6), ", fillcolor=red");
}

TEST_F(GraphDotExporterTest, WhenGenerateNodeIdThenReturnsCorrectFormat) {
    EXPECT_EQ(exporter.generateNodeId(0, 0, 0), "L0_S0_C0");
    EXPECT_EQ(exporter.generateNodeId(1, 2, 3), "L1_S2_C3");
    EXPECT_EQ(exporter.generateNodeId(10, 20, 30), "L10_S20_C30");
}

TEST_F(GraphDotExporterTest, WhenGenerateSubgraphIdThenReturnsCorrectFormat) {
    EXPECT_EQ(exporter.generateSubgraphId(0, 0), "L0_S0");
    EXPECT_EQ(exporter.generateSubgraphId(1, 2), "L1_S2");
    EXPECT_EQ(exporter.generateSubgraphId(10, 20), "L10_S20");
}

TEST_F(GraphDotExporterTest, WhenGetSubgraphFillColorThenReturnsCorrectColors) {
    EXPECT_EQ(exporter.getSubgraphFillColor(1), "grey90");
    EXPECT_EQ(exporter.getSubgraphFillColor(2), "grey80");
    EXPECT_EQ(exporter.getSubgraphFillColor(3), "grey70");
    EXPECT_EQ(exporter.getSubgraphFillColor(4), "grey60");
    EXPECT_EQ(exporter.getSubgraphFillColor(5), "grey50");
}

TEST_F(GraphDotExporterTest, GivenDeepLevelWhenGetSubgraphFillColorThenReturnsDeepestColor) {
    EXPECT_EQ(exporter.getSubgraphFillColor(6), "grey50");
    EXPECT_EQ(exporter.getSubgraphFillColor(10), "grey50");
    EXPECT_EQ(exporter.getSubgraphFillColor(100), "grey50");
}

TEST_F(GraphDotExporterTest, GivenGraphWithoutSubgraphsWhenWriteSubgraphsThenGeneratesNoOutput) {
    Graph testGraph{&ctx, {.preallocated = true}};
    std::ostringstream dot;
    exporter.writeSubgraphs(dot, testGraph, 0);
    std::string output = dot.str();

    EXPECT_TRUE(output.empty());
}

TEST_F(GraphDotExporterTest, GivenGraphWithSubgraphsWhenWriteSubgraphsThenGeneratesSubgraphStructure) {
    Graph testGraph{&ctx, {.preallocated = true}};
    Mock<Event> forkEvent;
    auto forkEventHandle = forkEvent.toHandle();
    Mock<Event> joinEvent;
    auto joinEventHandle = joinEvent.toHandle();
    Mock<CommandList> mainCmdList;
    auto mainCmdListHandle = mainCmdList.toHandle();
    mainCmdList.cmdListType = L0::CommandList::CommandListType::typeImmediate;
    mainCmdList.device = this->device;
    Mock<CommandList> subCmdList;
    auto subCmdListHandle = subCmdList.toHandle();
    subCmdList.cmdListType = L0::CommandList::CommandListType::typeImmediate;
    subCmdList.device = this->device;
    testGraph.startCapturingFrom(mainCmdList, false);

    Graph *testGraphPtr = &testGraph;
    captureCommand<CaptureApi::zeCommandListAppendBarrier>(mainCmdList, testGraphPtr, nullptr, mainCmdListHandle, forkEventHandle, 0U, nullptr);

    Graph *subGraph = nullptr;
    testGraph.forkTo(subCmdList, subGraph, forkEvent);
    ASSERT_NE(subGraph, nullptr);

    captureCommand<CaptureApi::zeCommandListAppendMemoryCopy>(subCmdList, subGraph, nullptr, subCmdListHandle, nullptr, nullptr, 0U, nullptr, 0U, nullptr);
    captureCommand<CaptureApi::zeCommandListAppendBarrier>(subCmdList, subGraph, nullptr, subCmdListHandle, joinEventHandle, 0U, nullptr);

    testGraph.tryJoinOnNextCommand(subCmdList, joinEvent);
    captureCommand<CaptureApi::zeCommandListAppendBarrier>(mainCmdList, testGraphPtr, nullptr, mainCmdListHandle, nullptr, 0U, nullptr);
    testGraph.stopCapturing();

    std::ostringstream dot;
    exporter.writeSubgraphs(dot, testGraph, 0);
    std::string output = dot.str();

    EXPECT_NE(output.find("// Subgraphs:"), std::string::npos);
    EXPECT_NE(output.find("subgraph cluster_L1_S0"), std::string::npos);
    EXPECT_NE(output.find("label=\"Subgraph 1-0\""), std::string::npos);
    EXPECT_NE(output.find("style=filled"), std::string::npos);
    EXPECT_NE(output.find("fillcolor=grey90"), std::string::npos);
}

TEST_F(GraphDotExporterTest, GivenGraphWithNestedSubgraphsWhenWriteSubgraphsThenGeneratesNestedStructure) {
    Graph testGraph{&ctx, {.preallocated = true}};
    Mock<Event> forkEvent1;
    Mock<Event> forkEvent2;
    Mock<Event> joinEvent1;
    Mock<Event> joinEvent2;
    Mock<CommandList> mainCmdList;
    mainCmdList.cmdListType = L0::CommandList::CommandListType::typeImmediate;
    mainCmdList.device = this->device;
    Mock<CommandList> subCmdList1;
    subCmdList1.cmdListType = L0::CommandList::CommandListType::typeImmediate;
    subCmdList1.device = this->device;
    Mock<CommandList> subCmdList2;
    subCmdList2.cmdListType = L0::CommandList::CommandListType::typeImmediate;
    subCmdList2.device = this->device;

    auto mainCmdListHandle = mainCmdList.toHandle();
    auto subCmdList1Handle = subCmdList1.toHandle();
    auto subCmdList2Handle = subCmdList2.toHandle();
    auto forkEvent1Handle = forkEvent1.toHandle();
    auto forkEvent2Handle = forkEvent2.toHandle();
    auto joinEvent1Handle = joinEvent1.toHandle();
    auto joinEvent2Handle = joinEvent2.toHandle();

    Graph *testGraphPtr = &testGraph;
    testGraph.startCapturingFrom(mainCmdList, false);
    captureCommand<CaptureApi::zeCommandListAppendBarrier>(mainCmdList, testGraphPtr, nullptr, mainCmdListHandle, forkEvent1Handle, 0U, nullptr);

    Graph *subGraph1 = nullptr;
    testGraph.forkTo(subCmdList1, subGraph1, forkEvent1);
    ASSERT_NE(subGraph1, nullptr);

    captureCommand<CaptureApi::zeCommandListAppendMemoryCopy>(subCmdList1, subGraph1, nullptr, subCmdList1Handle, nullptr, nullptr, 0U, nullptr, 0U, nullptr);

    Graph *subGraph2 = nullptr;
    captureCommand<CaptureApi::zeCommandListAppendBarrier>(subCmdList1, subGraph1, nullptr, subCmdList1Handle, forkEvent2Handle, 0U, nullptr);
    subGraph1->forkTo(subCmdList2, subGraph2, forkEvent2);
    ASSERT_NE(subGraph2, nullptr);

    captureCommand<CaptureApi::zeCommandListAppendBarrier>(subCmdList2, subGraph2, nullptr, subCmdList2Handle, joinEvent2Handle, 0U, nullptr);
    subGraph1->tryJoinOnNextCommand(subCmdList2, joinEvent2);
    captureCommand<CaptureApi::zeCommandListAppendBarrier>(subCmdList1, subGraph1, nullptr, subCmdList1Handle, joinEvent1Handle, 0U, nullptr);

    testGraph.tryJoinOnNextCommand(subCmdList1, joinEvent1);
    testGraph.stopCapturing();

    std::ostringstream dot;
    exporter.writeSubgraphs(dot, testGraph, 0);
    std::string output = dot.str();

    EXPECT_NE(output.find("subgraph cluster_L1_S0"), std::string::npos);
    EXPECT_NE(output.find("subgraph cluster_L2_S0"), std::string::npos);
    EXPECT_NE(output.find("fillcolor=grey90"), std::string::npos);
    EXPECT_NE(output.find("fillcolor=grey80"), std::string::npos);
}

TEST_F(GraphDotExporterTest, GivenGraphWithAdjacentSubgraphsWhenWriteSubgraphsThenGeneratesMultipleSubgraphs) {
    Graph testGraph{&ctx, {.preallocated = true}};
    Mock<Event> forkEvent1;
    Mock<Event> forkEvent2;
    Mock<Event> joinEvent1;
    Mock<Event> joinEvent2;
    Mock<CommandList> mainCmdList;
    mainCmdList.cmdListType = L0::CommandList::CommandListType::typeImmediate;
    mainCmdList.device = this->device;
    Mock<CommandList> subCmdList1;
    subCmdList1.cmdListType = L0::CommandList::CommandListType::typeImmediate;
    subCmdList1.device = this->device;
    Mock<CommandList> subCmdList2;
    subCmdList2.cmdListType = L0::CommandList::CommandListType::typeImmediate;
    subCmdList2.device = this->device;

    auto mainCmdListHandle = mainCmdList.toHandle();
    auto subCmdList1Handle = subCmdList1.toHandle();
    auto subCmdList2Handle = subCmdList2.toHandle();
    auto forkEvent1Handle = forkEvent1.toHandle();
    auto forkEvent2Handle = forkEvent2.toHandle();
    auto joinEvent1Handle = joinEvent1.toHandle();
    auto joinEvent2Handle = joinEvent2.toHandle();

    Graph *testGraphPtr = &testGraph;
    testGraph.startCapturingFrom(mainCmdList, false);
    captureCommand<CaptureApi::zeCommandListAppendBarrier>(mainCmdList, testGraphPtr, nullptr, mainCmdListHandle, forkEvent1Handle, 0U, nullptr);

    Graph *subGraph1 = nullptr;
    testGraph.forkTo(subCmdList1, subGraph1, forkEvent1);
    ASSERT_NE(subGraph1, nullptr);

    captureCommand<CaptureApi::zeCommandListAppendMemoryCopy>(subCmdList1, subGraph1, nullptr, subCmdList1Handle, nullptr, nullptr, 0U, nullptr, 0U, nullptr);
    captureCommand<CaptureApi::zeCommandListAppendBarrier>(subCmdList1, subGraph1, nullptr, subCmdList1Handle, joinEvent1Handle, 0U, nullptr);

    testGraph.tryJoinOnNextCommand(subCmdList1, joinEvent1);
    captureCommand<CaptureApi::zeCommandListAppendBarrier>(mainCmdList, testGraphPtr, nullptr, mainCmdListHandle, forkEvent2Handle, 0U, nullptr);
    Graph *subGraph2 = nullptr;
    testGraph.forkTo(subCmdList2, subGraph2, forkEvent2);
    ASSERT_NE(subGraph2, nullptr);

    captureCommand<CaptureApi::zeCommandListAppendMemoryCopy>(subCmdList2, subGraph2, nullptr, subCmdList2Handle, nullptr, nullptr, 0U, nullptr, 0U, nullptr);
    captureCommand<CaptureApi::zeCommandListAppendBarrier>(subCmdList2, subGraph2, nullptr, subCmdList2Handle, joinEvent2Handle, 0U, nullptr);

    testGraph.tryJoinOnNextCommand(subCmdList2, joinEvent2);
    captureCommand<CaptureApi::zeCommandListAppendBarrier>(mainCmdList, testGraphPtr, nullptr, mainCmdListHandle, nullptr, 0U, nullptr);
    testGraph.stopCapturing();

    std::ostringstream dot;
    exporter.writeSubgraphs(dot, testGraph, 0);
    std::string output = dot.str();

    EXPECT_NE(output.find("// Subgraphs:"), std::string::npos);
    EXPECT_NE(output.find("subgraph cluster_L1_S0"), std::string::npos);
    EXPECT_NE(output.find("subgraph cluster_L1_S1"), std::string::npos);
    EXPECT_NE(output.find("label=\"Subgraph 1-0\""), std::string::npos);
    EXPECT_NE(output.find("label=\"Subgraph 1-1\""), std::string::npos);
}

TEST_F(GraphDotExporterTest, WhenFindSubgraphIndexOnEmptyGraphThenReturnsNullopt) {
    const StackVec<Graph *, 16> subGraphs;
    Graph fakeSubgraph{&ctx, {.preallocated = true}};
    auto index = exporter.findSubgraphIndex(subGraphs, &fakeSubgraph);

    EXPECT_FALSE(index.has_value());
}

TEST_F(GraphDotExporterTest, WhenFindSubgraphIndexWithInvalidSubgraphThenReturnsNullopt) {
    Graph testGraph{&ctx, {.preallocated = true}};
    Mock<Event> forkEvent;
    auto forkEventHandle = forkEvent.toHandle();
    Mock<Event> joinEvent;
    auto joinEventHandle = joinEvent.toHandle();
    Mock<CommandList> mainCmdList;
    auto mainCmdListHandle = mainCmdList.toHandle();
    mainCmdList.cmdListType = L0::CommandList::CommandListType::typeImmediate;
    mainCmdList.device = this->device;
    Mock<CommandList> subCmdList;
    auto subCmdListHandle = subCmdList.toHandle();
    subCmdList.cmdListType = L0::CommandList::CommandListType::typeImmediate;
    subCmdList.device = this->device;

    Graph *testGraphPtr = &testGraph;
    testGraph.startCapturingFrom(mainCmdList, false);
    captureCommand<CaptureApi::zeCommandListAppendBarrier>(mainCmdList, testGraphPtr, nullptr, mainCmdListHandle, forkEventHandle, 0U, nullptr);

    Graph *subGraph = nullptr;
    captureCommand<CaptureApi::zeCommandListAppendBarrier>(subCmdList, subGraph, nullptr, subCmdListHandle, joinEventHandle, 1U, &forkEventHandle);
    ASSERT_NE(subGraph, nullptr);

    captureCommand<CaptureApi::zeCommandListAppendBarrier>(mainCmdList, testGraphPtr, nullptr, mainCmdListHandle, nullptr, 1U, &joinEventHandle);
    testGraph.stopCapturing();

    const auto &subGraphs = testGraph.getSubgraphs();
    Graph fakeSubgraph{&ctx, {.preallocated = true}};
    auto index = exporter.findSubgraphIndex(subGraphs, &fakeSubgraph);

    EXPECT_FALSE(index.has_value());
}

TEST_F(GraphDotExporterTest, WhenFindSubgraphIndexWithValidGraphThenReturnsCorrectIndex) {
    Graph testGraph{&ctx, {.preallocated = true}};
    Mock<Event> forkEvent;
    auto forkEventHandle = forkEvent.toHandle();
    Mock<Event> joinEvent;
    auto joinEventHandle = joinEvent.toHandle();
    Mock<CommandList> mainCmdList;
    mainCmdList.cmdListType = L0::CommandList::CommandListType::typeImmediate;
    mainCmdList.device = this->device;
    Mock<CommandList> subCmdList;
    subCmdList.cmdListType = L0::CommandList::CommandListType::typeImmediate;
    subCmdList.device = this->device;

    auto mainCmdListHandle = mainCmdList.toHandle();
    auto subCmdListHandle = subCmdList.toHandle();

    Graph *testGraphPtr = &testGraph;
    testGraph.startCapturingFrom(mainCmdList, false);
    captureCommand<CaptureApi::zeCommandListAppendBarrier>(mainCmdList, testGraphPtr, nullptr, mainCmdListHandle, forkEventHandle, 0U, nullptr);
    Graph *subGraph = nullptr;
    captureCommand<CaptureApi::zeCommandListAppendBarrier>(subCmdList, subGraph, nullptr, subCmdListHandle, joinEventHandle, 1U, &forkEventHandle);
    ASSERT_NE(subGraph, nullptr);

    captureCommand<CaptureApi::zeCommandListAppendBarrier>(mainCmdList, testGraphPtr, nullptr, mainCmdListHandle, nullptr, 1U, &joinEventHandle);
    testGraph.stopCapturing();

    const auto &subGraphs = testGraph.getSubgraphs();
    auto index = exporter.findSubgraphIndex(subGraphs, subGraph);

    ASSERT_TRUE(index.has_value());
    EXPECT_EQ(index.value(), 0U);
}

TEST_F(GraphDotExporterTest, WhenFindSubgraphIndexByCommandListOnEmptyGraphThenReturnsNullopt) {
    const StackVec<Graph *, 16> subGraphs;
    Mock<CommandList> fakeCmdList;
    auto index = exporter.findSubgraphIndexByCommandList(subGraphs, &fakeCmdList);

    EXPECT_FALSE(index.has_value());
}

TEST_F(GraphDotExporterTest, WhenFindSubgraphIndexByCommandListWithInvalidCommandListThenReturnsNullopt) {
    Graph testGraph{&ctx, {.preallocated = true}};
    Mock<Event> forkEvent;
    auto forkEventHandle = forkEvent.toHandle();
    Mock<Event> joinEvent;
    auto joinEventHandle = joinEvent.toHandle();
    Mock<CommandList> mainCmdList;
    mainCmdList.cmdListType = L0::CommandList::CommandListType::typeImmediate;
    mainCmdList.device = this->device;
    Mock<CommandList> subCmdList;
    subCmdList.cmdListType = L0::CommandList::CommandListType::typeImmediate;
    subCmdList.device = this->device;

    auto mainCmdListHandle = mainCmdList.toHandle();
    auto subCmdListHandle = subCmdList.toHandle();

    Graph *testGraphPtr = &testGraph;
    testGraph.startCapturingFrom(mainCmdList, false);
    captureCommand<CaptureApi::zeCommandListAppendBarrier>(mainCmdList, testGraphPtr, nullptr, mainCmdListHandle, forkEventHandle, 0U, nullptr);

    Graph *subGraph = nullptr;
    captureCommand<CaptureApi::zeCommandListAppendBarrier>(subCmdList, subGraph, nullptr, subCmdListHandle, joinEventHandle, 1U, &forkEventHandle);
    ASSERT_NE(subGraph, nullptr);

    captureCommand<CaptureApi::zeCommandListAppendBarrier>(mainCmdList, testGraphPtr, nullptr, mainCmdListHandle, nullptr, 1U, &joinEventHandle);
    testGraph.stopCapturing();

    const auto &subGraphs = testGraph.getSubgraphs();
    Mock<CommandList> fakeCmdList;
    auto index = exporter.findSubgraphIndexByCommandList(subGraphs, &fakeCmdList);

    EXPECT_FALSE(index.has_value());
}

TEST_F(GraphDotExporterTest, WhenFindSubgraphIndexByCommandListWithValidCommandListThenReturnsCorrectIndex) {
    Graph testGraph{&ctx, {.preallocated = true}};
    Mock<Event> forkEvent;
    auto forkEventHandle = forkEvent.toHandle();
    Mock<Event> joinEvent;
    auto joinEventHandle = joinEvent.toHandle();
    Mock<CommandList> mainCmdList;
    mainCmdList.cmdListType = L0::CommandList::CommandListType::typeImmediate;
    mainCmdList.device = this->device;
    Mock<CommandList> subCmdList;
    subCmdList.cmdListType = L0::CommandList::CommandListType::typeImmediate;
    subCmdList.device = this->device;

    auto mainCmdListHandle = mainCmdList.toHandle();
    auto subCmdListHandle = subCmdList.toHandle();

    Graph *testGraphPtr = &testGraph;
    testGraph.startCapturingFrom(mainCmdList, false);
    captureCommand<CaptureApi::zeCommandListAppendBarrier>(mainCmdList, testGraphPtr, nullptr, mainCmdListHandle, forkEventHandle, 0U, nullptr);

    Graph *subGraph = nullptr;
    captureCommand<CaptureApi::zeCommandListAppendBarrier>(subCmdList, subGraph, nullptr, subCmdListHandle, joinEventHandle, 1U, &forkEventHandle);
    ASSERT_NE(subGraph, nullptr);

    captureCommand<CaptureApi::zeCommandListAppendBarrier>(mainCmdList, testGraphPtr, nullptr, mainCmdListHandle, nullptr, 1U, &joinEventHandle);
    testGraph.stopCapturing();

    const auto &subGraphs = testGraph.getSubgraphs();
    auto index = exporter.findSubgraphIndexByCommandList(subGraphs, &subCmdList);

    ASSERT_TRUE(index.has_value());
    EXPECT_EQ(index.value(), 0U);
}

TEST_F(GraphDotExporterTest, GivenGraphWithEmptySubgraphWhenWriteForkJoinEdgesThenNoEdges) {
    Graph testGraph{&ctx, {.preallocated = true}};
    Mock<Event> forkEvent;
    auto forkEventHandle = forkEvent.toHandle();
    Mock<Event> joinEvent;
    Mock<CommandList> mainCmdList;
    mainCmdList.cmdListType = L0::CommandList::CommandListType::typeImmediate;
    mainCmdList.device = this->device;
    Mock<CommandList> subCmdList;
    subCmdList.cmdListType = L0::CommandList::CommandListType::typeImmediate;
    subCmdList.device = this->device;

    auto mainCmdListHandle = mainCmdList.toHandle();
    auto subCmdListHandle = subCmdList.toHandle();

    Graph *testGraphPtr = &testGraph;
    testGraph.startCapturingFrom(mainCmdList, false);
    captureCommand<CaptureApi::zeCommandListAppendBarrier>(mainCmdList, testGraphPtr, nullptr, mainCmdListHandle, forkEventHandle, 0U, nullptr);

    // fork
    captureCommand<CaptureApi::zeCommandListAppendBarrier>(subCmdList, testGraphPtr, nullptr, subCmdListHandle, nullptr, 1U, &forkEventHandle);
    captureCommand<CaptureApi::zeCommandListAppendBarrier>(mainCmdList, testGraphPtr, nullptr, mainCmdListHandle, nullptr, 0U, nullptr);
    testGraph.stopCapturing();

    std::ostringstream dot;
    exporter.writeForkJoinEdges(dot, testGraph, 0, 0);
    std::string output = dot.str();

    EXPECT_EQ(output.find("->"), std::string::npos);
}

TEST_F(GraphDotExporterTest, GivenGraphWithNoJoinedForksWhenWriteForkJoinEdgesThenNoSectionComment) {
    Graph testGraph{&ctx, {.preallocated = true}};

    std::ostringstream dot;
    exporter.writeForkJoinEdges(dot, testGraph, 0, 0);
    std::string output = dot.str();

    EXPECT_EQ(output.find("// Fork/Join edges:"), std::string::npos);
}

TEST_F(GraphDotExporterTest, GivenGraphWithUnjoinedForksWhenWriteUnjoinedForkEdgesThenGeneratesUnjoinedEdges) {
    Graph testGraph{&ctx, {.preallocated = true}};
    Mock<Event> forkEvent;
    auto forkEventHandle = forkEvent.toHandle();
    Mock<CommandList> mainCmdList;
    mainCmdList.cmdListType = L0::CommandList::CommandListType::typeImmediate;
    mainCmdList.device = this->device;
    Mock<CommandList> subCmdList;
    subCmdList.cmdListType = L0::CommandList::CommandListType::typeImmediate;
    subCmdList.device = this->device;

    auto mainCmdListHandle = mainCmdList.toHandle();
    auto subCmdListHandle = subCmdList.toHandle();

    Graph *testGraphPtr = &testGraph;
    testGraph.startCapturingFrom(mainCmdList, false);
    captureCommand<CaptureApi::zeCommandListAppendMemoryCopy>(mainCmdList, testGraphPtr, nullptr, mainCmdListHandle, nullptr, nullptr, 0U, nullptr, 0U, nullptr);
    captureCommand<CaptureApi::zeCommandListAppendBarrier>(mainCmdList, testGraphPtr, nullptr, mainCmdListHandle, forkEventHandle, 0U, nullptr);

    Graph *subGraph = nullptr;
    captureCommand<CaptureApi::zeCommandListAppendMemoryCopy>(subCmdList, subGraph, nullptr, subCmdListHandle, nullptr, nullptr, 0U, nullptr, 1U, &forkEventHandle);
    ASSERT_NE(subGraph, nullptr);

    std::ostringstream dot;
    exporter.writeUnjoinedForkEdges(dot, testGraph, 0, 0);
    std::string output = dot.str();

    EXPECT_NE(output.find("// Unjoined forks:"), std::string::npos);
    EXPECT_NE(output.find("L0_S0_C0 -> L1_S0_C0 [color=red, label=\"unjoined fork\"];"), std::string::npos);

    testGraph.stopCapturing();
}

TEST_F(GraphDotExporterTest, GivenUnjoinedForkPrecededOnlyByForkSignalWhenWriteUnjoinedForkEdgesThenNoEdgeIsGenerated) {
    Graph testGraph{&ctx, {.preallocated = true}};
    Mock<Event> forkEvent;
    auto forkEventHandle = forkEvent.toHandle();
    Mock<CommandList> mainCmdList;
    mainCmdList.cmdListType = L0::CommandList::CommandListType::typeImmediate;
    mainCmdList.device = this->device;
    Mock<CommandList> subCmdList;
    subCmdList.cmdListType = L0::CommandList::CommandListType::typeImmediate;
    subCmdList.device = this->device;

    auto mainCmdListHandle = mainCmdList.toHandle();
    auto subCmdListHandle = subCmdList.toHandle();

    Graph *testGraphPtr = &testGraph;
    testGraph.startCapturingFrom(mainCmdList, false);
    captureCommand<CaptureApi::zeCommandListAppendSignalEvent>(mainCmdList, testGraphPtr, nullptr, mainCmdListHandle, forkEventHandle);

    Graph *subGraph = nullptr;
    captureCommand<CaptureApi::zeCommandListAppendMemoryCopy>(subCmdList, subGraph, nullptr, subCmdListHandle, nullptr, nullptr, 0U, nullptr, 1U, &forkEventHandle);
    ASSERT_NE(subGraph, nullptr);

    std::ostringstream dot;
    exporter.writeUnjoinedForkEdges(dot, testGraph, 0, 0);
    std::string output = dot.str();

    EXPECT_EQ(output.find("->"), std::string::npos);

    testGraph.stopCapturing();
}

TEST_F(GraphDotExporterTest, GivenGraphWithNoUnjoinedForksWhenWriteUnjoinedForkEdgesThenNoSectionComment) {
    Graph testGraph{&ctx, {.preallocated = true}};

    std::ostringstream dot;
    exporter.writeUnjoinedForkEdges(dot, testGraph, 0, 0);
    std::string output = dot.str();

    EXPECT_EQ(output.find("// Unjoined forks:"), std::string::npos);
}

// Multi queue fork/join capture, where dependencies between both queues are expressed with event record/wait operations
//   main graph (level 0) : C0 memory copy, C1 fork event record, C2 join event wait, C3 memory copy
//   subgraph (level 1)   : C0 fork event wait, C1 memory copy, C2 join event record
struct ForkJoinEventNodesScenario {
    ForkJoinEventNodesScenario(L0::Context *ctx, L0::Device *device) : testGraph(ctx, {.preallocated = true}) {
        mainCmdList.cmdListType = L0::CommandList::CommandListType::typeImmediate;
        mainCmdList.device = device;
        subCmdList.cmdListType = L0::CommandList::CommandListType::typeImmediate;
        subCmdList.device = device;
    }

    void capture() {
        auto mainCmdListHandle = mainCmdList.toHandle();
        auto subCmdListHandle = subCmdList.toHandle();
        auto forkEventHandle = forkEvent.toHandle();
        auto joinEventHandle = joinEvent.toHandle();
        Graph *mainGraph = &testGraph;

        testGraph.startCapturingFrom(mainCmdList, false);
        captureCommand<CaptureApi::zeCommandListAppendMemoryCopy>(mainCmdList, mainGraph, nullptr, mainCmdListHandle, nullptr, nullptr, 0U, nullptr, 0U, nullptr);
        captureCommand<CaptureApi::zeCommandListAppendSignalEvent>(mainCmdList, mainGraph, nullptr, mainCmdListHandle, forkEventHandle);

        captureCommand<CaptureApi::zeCommandListAppendWaitOnEvents>(subCmdList, subGraph, nullptr, subCmdListHandle, 1U, &forkEventHandle);
        captureCommand<CaptureApi::zeCommandListAppendMemoryCopy>(subCmdList, subGraph, nullptr, subCmdListHandle, nullptr, nullptr, 0U, nullptr, 0U, nullptr);
        captureCommand<CaptureApi::zeCommandListAppendSignalEvent>(subCmdList, subGraph, nullptr, subCmdListHandle, joinEventHandle);

        captureCommand<CaptureApi::zeCommandListAppendWaitOnEvents>(mainCmdList, mainGraph, nullptr, mainCmdListHandle, 1U, &joinEventHandle);
        captureCommand<CaptureApi::zeCommandListAppendMemoryCopy>(mainCmdList, mainGraph, nullptr, mainCmdListHandle, nullptr, nullptr, 0U, nullptr, 0U, nullptr);
        testGraph.stopCapturing();
    }

    Graph testGraph;
    Mock<Event> forkEvent;
    Mock<Event> joinEvent;
    Mock<CommandList> mainCmdList;
    Mock<CommandList> subCmdList;
    Graph *subGraph = nullptr;
};

struct ForkJoinEventWithParametersNodesScenario {
    ForkJoinEventWithParametersNodesScenario(L0::Context *ctx, L0::Device *device) : testGraph(ctx, {.preallocated = true}) {
        mainCmdList.cmdListType = L0::CommandList::CommandListType::typeImmediate;
        mainCmdList.device = device;
        subCmdList.cmdListType = L0::CommandList::CommandListType::typeImmediate;
        subCmdList.device = device;
    }

    void capture() {
        auto mainCmdListHandle = mainCmdList.toHandle();
        auto subCmdListHandle = subCmdList.toHandle();
        auto forkEventHandle = forkEvent.toHandle();
        auto joinEventHandle = joinEvent.toHandle();
        Graph *mainGraph = &testGraph;

        testGraph.startCapturingFrom(mainCmdList, false);
        captureCommand<CaptureApi::zeCommandListAppendMemoryCopy>(mainCmdList, mainGraph, nullptr, mainCmdListHandle, nullptr, nullptr, 0U, nullptr, 0U, nullptr);
        captureCommand<CaptureApi::zeCommandListAppendSignalEventWithParameters>(mainCmdList, mainGraph, nullptr, mainCmdListHandle, nullptr, forkEventHandle);

        captureCommand<CaptureApi::zeCommandListAppendWaitOnEventsWithParameters>(subCmdList, subGraph, nullptr, subCmdListHandle, nullptr, 1U, &forkEventHandle);
        captureCommand<CaptureApi::zeCommandListAppendMemoryCopy>(subCmdList, subGraph, nullptr, subCmdListHandle, nullptr, nullptr, 0U, nullptr, 0U, nullptr);
        captureCommand<CaptureApi::zeCommandListAppendSignalEventWithParameters>(subCmdList, subGraph, nullptr, subCmdListHandle, nullptr, joinEventHandle);

        captureCommand<CaptureApi::zeCommandListAppendWaitOnEventsWithParameters>(mainCmdList, mainGraph, nullptr, mainCmdListHandle, nullptr, 1U, &joinEventHandle);
        captureCommand<CaptureApi::zeCommandListAppendMemoryCopy>(mainCmdList, mainGraph, nullptr, mainCmdListHandle, nullptr, nullptr, 0U, nullptr, 0U, nullptr);
        testGraph.stopCapturing();
    }

    Graph testGraph;
    Mock<Event> forkEvent;
    Mock<Event> joinEvent;
    Mock<CommandList> mainCmdList;
    Mock<CommandList> subCmdList;
    Graph *subGraph = nullptr;
};

TEST_F(GraphDotExporterTest, GivenMultiQueueForkJoinGraphWhenExportToStringThenInternalEventOperationsAreNotDumped) {
    ForkJoinEventNodesScenario scenario{&ctx, this->device};
    scenario.capture();
    ASSERT_NE(scenario.subGraph, nullptr);

    std::string dot = exporter.exportToString(scenario.testGraph);

    EXPECT_EQ(dot.find("zeCommandListAppendSignalEvent"), std::string::npos);
    EXPECT_EQ(dot.find("zeCommandListAppendWaitOnEvents"), std::string::npos);

    EXPECT_NE(dot.find("L0_S0_C0 [label="), std::string::npos);
    EXPECT_NE(dot.find("L0_S0_C3 [label="), std::string::npos);
    EXPECT_NE(dot.find("L1_S0_C1 [label="), std::string::npos);
    EXPECT_EQ(dot.find("L0_S0_C1 [label="), std::string::npos);
    EXPECT_EQ(dot.find("L0_S0_C2 [label="), std::string::npos);
    EXPECT_EQ(dot.find("L1_S0_C0 [label="), std::string::npos);
    EXPECT_EQ(dot.find("L1_S0_C2 [label="), std::string::npos);

    EXPECT_NE(dot.find("L0_S0_C0 -> L0_S0_C3;"), std::string::npos); // sequential edge bypassing the fork/join operations
    EXPECT_NE(dot.find("L0_S0_C0 -> L1_S0_C1;"), std::string::npos); // fork edge
    EXPECT_NE(dot.find("L1_S0_C1 -> L0_S0_C3;"), std::string::npos); // join edge
}

TEST_F(GraphDotExporterTest, GivenMultiQueueForkJoinGraphWhenExportToStringThenInternalEventWithParametersOperationsAreNotDumped) {
    ForkJoinEventWithParametersNodesScenario scenario{&ctx, this->device};
    scenario.capture();
    ASSERT_NE(scenario.subGraph, nullptr);

    std::string dot = exporter.exportToString(scenario.testGraph);

    EXPECT_EQ(dot.find("zeCommandListAppendSignalEventWithParameters"), std::string::npos);
    EXPECT_EQ(dot.find("zeCommandListAppendWaitOnEventsWithParameters"), std::string::npos);

    EXPECT_NE(dot.find("L0_S0_C0 [label="), std::string::npos);
    EXPECT_NE(dot.find("L0_S0_C3 [label="), std::string::npos);
    EXPECT_NE(dot.find("L1_S0_C1 [label="), std::string::npos);
    EXPECT_EQ(dot.find("L0_S0_C1 [label="), std::string::npos);
    EXPECT_EQ(dot.find("L0_S0_C2 [label="), std::string::npos);
    EXPECT_EQ(dot.find("L1_S0_C0 [label="), std::string::npos);
    EXPECT_EQ(dot.find("L1_S0_C2 [label="), std::string::npos);

    EXPECT_NE(dot.find("L0_S0_C0 -> L0_S0_C3;"), std::string::npos); // sequential edge bypassing the fork/join operations
    EXPECT_NE(dot.find("L0_S0_C0 -> L1_S0_C1;"), std::string::npos); // fork edge
    EXPECT_NE(dot.find("L1_S0_C1 -> L0_S0_C3;"), std::string::npos); // join edge
}

TEST_F(GraphDotExporterTest, GivenMultiQueueForkJoinGraphWhenEventNodesAreEnabledThenInternalEventOperationsAreDumped) {
    ForkJoinEventNodesScenario scenario{&ctx, this->device};
    scenario.capture();
    ASSERT_NE(scenario.subGraph, nullptr);

    std::string dot = exporterWithEventNodes.exportToString(scenario.testGraph);

    EXPECT_NE(dot.find("zeCommandListAppendSignalEvent"), std::string::npos);
    EXPECT_NE(dot.find("zeCommandListAppendWaitOnEvents"), std::string::npos);

    EXPECT_NE(dot.find("L0_S0_C1 [label="), std::string::npos);
    EXPECT_NE(dot.find("L0_S0_C2 [label="), std::string::npos);
    EXPECT_NE(dot.find("L1_S0_C0 [label="), std::string::npos);
    EXPECT_NE(dot.find("L1_S0_C2 [label="), std::string::npos);

    EXPECT_NE(dot.find("L0_S0_C0 -> L0_S0_C1;"), std::string::npos);
    EXPECT_NE(dot.find("L0_S0_C1 -> L1_S0_C0;"), std::string::npos); // fork edge
    EXPECT_NE(dot.find("L1_S0_C2 -> L0_S0_C2;"), std::string::npos); // join edge
}

TEST_F(GraphDotExporterTest, GivenMultiQueueForkJoinGraphWhenEventNodesAreEnabledThenInternalEventWithParametersOperationsAreDumped) {
    ForkJoinEventWithParametersNodesScenario scenario{&ctx, this->device};
    scenario.capture();
    ASSERT_NE(scenario.subGraph, nullptr);

    std::string dot = exporterWithEventNodes.exportToString(scenario.testGraph);

    EXPECT_NE(dot.find("zeCommandListAppendSignalEventWithParameters"), std::string::npos);
    EXPECT_NE(dot.find("zeCommandListAppendWaitOnEventsWithParameters"), std::string::npos);

    EXPECT_NE(dot.find("L0_S0_C1 [label="), std::string::npos);
    EXPECT_NE(dot.find("L0_S0_C2 [label="), std::string::npos);
    EXPECT_NE(dot.find("L1_S0_C0 [label="), std::string::npos);
    EXPECT_NE(dot.find("L1_S0_C2 [label="), std::string::npos);

    EXPECT_NE(dot.find("L0_S0_C0 -> L0_S0_C1;"), std::string::npos);
    EXPECT_NE(dot.find("L0_S0_C1 -> L1_S0_C0;"), std::string::npos); // fork edge
    EXPECT_NE(dot.find("L1_S0_C2 -> L0_S0_C2;"), std::string::npos); // join edge
}

TEST_F(GraphDotExporterTest, GivenMultiQueueForkJoinGraphWithExternalForkEventWhenExportToStringThenItsEventOperationsAreDumped) {
    ForkJoinEventNodesScenario scenario{&ctx, this->device};
    scenario.forkEvent.externalEvent = true;
    scenario.capture();
    ASSERT_NE(scenario.subGraph, nullptr);

    std::string dot = exporter.exportToString(scenario.testGraph);

    EXPECT_NE(dot.find("L0_S0_C1 [label="), std::string::npos); // external fork event record
    EXPECT_NE(dot.find("L1_S0_C0 [label="), std::string::npos); // external fork event wait
    EXPECT_EQ(dot.find("L0_S0_C2 [label="), std::string::npos); // internal join event wait
    EXPECT_EQ(dot.find("L1_S0_C2 [label="), std::string::npos); // internal join event record

    EXPECT_NE(dot.find("L0_S0_C1 -> L1_S0_C0;"), std::string::npos); // fork edge
    EXPECT_NE(dot.find("L1_S0_C1 -> L0_S0_C3;"), std::string::npos); // join edge
}

TEST_F(GraphDotExporterTest, GivenMultiQueueForkJoinGraphWhenCollectVisibleCommandsThenInternalEventOperationsAreSkipped) {
    ForkJoinEventNodesScenario scenario{&ctx, this->device};
    scenario.capture();
    ASSERT_NE(scenario.subGraph, nullptr);

    EXPECT_EQ(std::vector<CapturedCommandId>({0, 3}), exporter.collectVisibleCommands(scenario.testGraph));
    EXPECT_EQ(std::vector<CapturedCommandId>({1}), exporter.collectVisibleCommands(*scenario.subGraph));

    EXPECT_EQ(std::vector<CapturedCommandId>({0, 1, 2, 3}), exporterWithEventNodes.collectVisibleCommands(scenario.testGraph));
    EXPECT_EQ(std::vector<CapturedCommandId>({0, 1, 2}), exporterWithEventNodes.collectVisibleCommands(*scenario.subGraph));
}

//   main graph (level 0) : C0 memory copy, C1 fork event record, C2 join event wait, C3 memory copy
//   subgraph (level 1)   : C0 fork event wait, C1 memory copy, C2 join event record
struct MixedEventForkJoinScenario {
    MixedEventForkJoinScenario(L0::Context *ctx, L0::Device *device) : testGraph(ctx, {.preallocated = true}) {
        mainCmdList.cmdListType = L0::CommandList::CommandListType::typeImmediate;
        mainCmdList.device = device;
        subCmdList.cmdListType = L0::CommandList::CommandListType::typeImmediate;
        subCmdList.device = device;
    }

    void capture() {
        auto mainCmdListHandle = mainCmdList.toHandle();
        auto subCmdListHandle = subCmdList.toHandle();
        auto forkEventHandle = forkEvent.toHandle();
        auto joinEventHandle = joinEvent.toHandle();
        Graph *mainGraph = &testGraph;

        std::vector<ze_event_handle_t> forkSignalWaitList;
        if (nullptr != forkSignalExtraWaitEvent) {
            forkSignalWaitList.push_back(forkSignalExtraWaitEvent);
        }
        std::vector<ze_event_handle_t> forkWaitList = {forkEventHandle};
        if (nullptr != forkWaitExtraWaitEvent) {
            forkWaitList.push_back(forkWaitExtraWaitEvent);
        }

        testGraph.startCapturingFrom(mainCmdList, false);
        captureCommand<CaptureApi::zeCommandListAppendMemoryCopy>(mainCmdList, mainGraph, nullptr, mainCmdListHandle, nullptr, nullptr, 0U, nullptr, 0U, nullptr);
        captureCommand<CaptureApi::zeCommandListAppendBarrier>(mainCmdList, mainGraph, nullptr, mainCmdListHandle, forkEventHandle,
                                                               static_cast<uint32_t>(forkSignalWaitList.size()), forkSignalWaitList.data());

        captureCommand<CaptureApi::zeCommandListAppendWaitOnEvents>(subCmdList, subGraph, nullptr, subCmdListHandle,
                                                                    static_cast<uint32_t>(forkWaitList.size()), forkWaitList.data());
        captureCommand<CaptureApi::zeCommandListAppendMemoryCopy>(subCmdList, subGraph, nullptr, subCmdListHandle, nullptr, nullptr, 0U, nullptr, 0U, nullptr);
        captureCommand<CaptureApi::zeCommandListAppendSignalEvent>(subCmdList, subGraph, nullptr, subCmdListHandle, joinEventHandle);

        captureCommand<CaptureApi::zeCommandListAppendBarrier>(mainCmdList, mainGraph, nullptr, mainCmdListHandle, joinWaitExtraSignalEvent, 1U, &joinEventHandle);
        captureCommand<CaptureApi::zeCommandListAppendMemoryCopy>(mainCmdList, mainGraph, nullptr, mainCmdListHandle, nullptr, nullptr, 0U, nullptr, 0U, nullptr);
        testGraph.stopCapturing();
    }

    Graph testGraph;
    Mock<Event> forkEvent;
    Mock<Event> joinEvent;
    Mock<CommandList> mainCmdList;
    Mock<CommandList> subCmdList;
    Graph *subGraph = nullptr;

    // additional, non dependency-tracking event responsibilities of the fork/join operations
    ze_event_handle_t forkSignalExtraWaitEvent = nullptr; // main C1 also waits on this event
    ze_event_handle_t forkWaitExtraWaitEvent = nullptr;   // subgraph C0 also waits on this event
    ze_event_handle_t joinWaitExtraSignalEvent = nullptr; // main C2 also signals this event
};

TEST_F(GraphDotExporterTest, GivenForkJoinOperationsWithoutAdditionalEventResponsibilitiesWhenCollectVisibleCommandsThenTheyAreSkipped) {
    MixedEventForkJoinScenario scenario{&ctx, this->device};
    scenario.capture();
    ASSERT_NE(scenario.subGraph, nullptr);

    EXPECT_EQ(std::vector<CapturedCommandId>({0, 3}), exporter.collectVisibleCommands(scenario.testGraph));
    EXPECT_EQ(std::vector<CapturedCommandId>({1}), exporter.collectVisibleCommands(*scenario.subGraph));
}

TEST_F(GraphDotExporterTest, GivenForkWaitAlsoWaitingOnUserEventWhenCollectVisibleCommandsThenItIsNotSkipped) {
    Mock<Event> userEvent;
    MixedEventForkJoinScenario scenario{&ctx, this->device};
    scenario.forkWaitExtraWaitEvent = userEvent.toHandle();
    scenario.capture();
    ASSERT_NE(scenario.subGraph, nullptr);

    EXPECT_EQ(std::vector<CapturedCommandId>({0, 3}), exporter.collectVisibleCommands(scenario.testGraph));
    EXPECT_EQ(std::vector<CapturedCommandId>({0, 1}), exporter.collectVisibleCommands(*scenario.subGraph));

    std::string dot = exporter.exportToString(scenario.testGraph);
    EXPECT_NE(dot.find("L1_S0_C0 [label="), std::string::npos);
    EXPECT_NE(dot.find("L0_S0_C0 -> L1_S0_C0;"), std::string::npos); // fork edge ends at the preserved fork operation
}

TEST_F(GraphDotExporterTest, GivenBothForkAndJoinOperationsWithAdditionalEventResponsibilitiesWhenExportToStringThenOnlyPureDependencyOperationsAreSkipped) {
    Mock<Event> userSignalEvent;
    Mock<Event> hostProbeEvent;
    MixedEventForkJoinScenario scenario{&ctx, this->device};
    scenario.forkSignalExtraWaitEvent = userSignalEvent.toHandle();
    scenario.joinWaitExtraSignalEvent = hostProbeEvent.toHandle();
    scenario.capture();
    ASSERT_NE(scenario.subGraph, nullptr);

    EXPECT_EQ(std::vector<CapturedCommandId>({0, 1, 2, 3}), exporter.collectVisibleCommands(scenario.testGraph));
    EXPECT_EQ(std::vector<CapturedCommandId>({1}), exporter.collectVisibleCommands(*scenario.subGraph));

    std::string dot = exporter.exportToString(scenario.testGraph);
    EXPECT_NE(dot.find("L0_S0_C1 -> L1_S0_C1;"), std::string::npos); // fork edge
    EXPECT_NE(dot.find("L1_S0_C1 -> L0_S0_C2;"), std::string::npos); // join edge
}

TEST_F(GraphDotExporterSimpleStyleTest, GivenEmptyGraphWhenExportToStringThenHeaderUsesSimpleNodeStyle) {
    Graph testGraph{&ctx, {.preallocated = true}};

    std::string dot = exporter.exportToString(testGraph);
    EXPECT_NE(dot.find("digraph \"graph\" {"), std::string::npos);
    EXPECT_NE(dot.find("rankdir=TB;"), std::string::npos);
    EXPECT_NE(dot.find("dpi=300;"), std::string::npos);
    EXPECT_NE(dot.find("node [style=filled];"), std::string::npos);
    EXPECT_NE(dot.find("edge [color=black];"), std::string::npos);
    EXPECT_NE(dot.find('}'), std::string::npos);
}

TEST_F(GraphDotExporterSimpleStyleTest, GivenCommandWhenGetCommandNodeAttributesThenReturnsWhiteFill) {
    Graph testGraph{&ctx, {.preallocated = true}};
    Mock<Event> event;
    Mock<CommandList> cmdlist;
    auto cmdlistHandle = cmdlist.toHandle();
    cmdlist.cmdListType = L0::CommandList::CommandListType::typeImmediate;
    cmdlist.device = this->device;
    testGraph.startCapturingFrom(cmdlist, false);
    testGraph.capture<CaptureApi::zeCommandListAppendBarrier>(cmdlistHandle, &event, 0U, nullptr);
    testGraph.stopCapturing();

    EXPECT_EQ(exporter.getCommandNodeAttributes(testGraph, 0), ", fillcolor=white");
}

TEST_F(GraphDotExporterSimpleStyleTest, GivenCommandWhenGetCommandNodeLabelThenLabelIncludesType) {
    Graph testGraph{&ctx, {.preallocated = true}};
    Mock<Event> event;
    Mock<CommandList> cmdlist;
    auto cmdlistHandle = cmdlist.toHandle();
    cmdlist.cmdListType = L0::CommandList::CommandListType::typeImmediate;
    cmdlist.device = this->device;
    testGraph.startCapturingFrom(cmdlist, false);
    testGraph.capture<CaptureApi::zeCommandListAppendBarrier>(cmdlistHandle, &event, 0U, nullptr);
    testGraph.stopCapturing();

    std::string label = exporter.getCommandNodeLabel(testGraph, 0, "");
    EXPECT_EQ(label, "\"TYPE = zeCommandListAppendBarrier\"");
}

TEST_F(GraphDotExporterSimpleStyleTest, GivenKernelCommandWhenGetCommandNodeLabelThenLabelIncludesTypeAndName) {
    Graph testGraph{&ctx, {.preallocated = true}};
    Mock<CommandList> cmdlist;
    auto cmdlistHandle = cmdlist.toHandle();
    cmdlist.cmdListType = L0::CommandList::CommandListType::typeImmediate;
    cmdlist.device = this->device;

    NEO::Device *neoDevice(NEO::MockDevice::createWithNewExecutionEnvironment<NEO::MockDevice>(NEO::defaultHwInfo.get(), 0));
    MockDeviceImp l0Device(neoDevice);
    std::unique_ptr<L0::ult::Module> mockModule = std::make_unique<L0::ult::Module>(&l0Device, nullptr, ModuleType::user);

    NEO::KernelInfo kernelInfo{};
    kernelInfo.kernelDescriptor.kernelMetadata.kernelName = "test";
    uint8_t kernelHeap[10]{};
    kernelInfo.heapInfo.pKernelHeap = kernelHeap;
    kernelInfo.heapInfo.kernelHeapSize = sizeof(kernelHeap);

    auto kernelImmutableData = std::make_unique<KernelImmutableData>(&l0Device);
    auto mockIsaAllocation = std::make_unique<MockGraphicsAllocation>();
    mockIsaAllocation->setAllocationType(NEO::AllocationType::kernelIsa);
    kernelImmutableData->setIsaPerKernelAllocation(mockIsaAllocation.release());
    kernelImmutableData->initialize(&kernelInfo, &l0Device, nullptr, nullptr);
    mockModule->kernelImmData.push_back(std::move(kernelImmutableData));

    Mock<KernelImp> kernel(device->getNEODevice()->getGmmHelper());
    kernel.setModule(mockModule.get());

    ze_kernel_desc_t kernelDesc = {};
    kernelDesc.pKernelName = "test";
    auto result = kernel.initialize(&kernelDesc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);

    ze_group_count_t launchArgs = {1, 1, 1};
    testGraph.startCapturingFrom(cmdlist, false);
    testGraph.capture<CaptureApi::zeCommandListAppendLaunchKernel>(cmdlistHandle, kernel.toHandle(), &launchArgs, nullptr, 0U, nullptr);
    testGraph.stopCapturing();

    std::string label = exporter.getCommandNodeLabel(testGraph, 0, "");
    EXPECT_EQ(label, "\"TYPE = zeCommandListAppendLaunchKernel\\nNAME = test\"");
}

TEST_F(GraphDotExporterSimpleStyleTest, GivenGraphWithSubgraphsWhenWriteSubgraphsThenGeneratesSimpleSubgraphStructure) {
    Graph testGraph{&ctx, {.preallocated = true}};
    Mock<Event> forkEvent;
    auto forkEventHandle = forkEvent.toHandle();
    Mock<Event> joinEvent;
    auto joinEventHandle = joinEvent.toHandle();
    Mock<CommandList> mainCmdList;
    mainCmdList.cmdListType = L0::CommandList::CommandListType::typeImmediate;
    mainCmdList.device = this->device;
    Mock<CommandList> subCmdList;
    subCmdList.cmdListType = L0::CommandList::CommandListType::typeImmediate;
    subCmdList.device = this->device;

    auto mainCmdListHandle = mainCmdList.toHandle();
    auto subCmdListHandle = subCmdList.toHandle();

    Graph *testGraphPtr = &testGraph;
    testGraph.startCapturingFrom(mainCmdList, false);
    captureCommand<CaptureApi::zeCommandListAppendBarrier>(mainCmdList, testGraphPtr, nullptr, mainCmdListHandle, forkEventHandle, 0U, nullptr);

    Graph *subGraph = nullptr;
    testGraph.forkTo(subCmdList, subGraph, forkEvent);
    ASSERT_NE(subGraph, nullptr);

    captureCommand<CaptureApi::zeCommandListAppendMemoryCopy>(subCmdList, subGraph, nullptr, subCmdListHandle, nullptr, nullptr, 0U, nullptr, 0U, nullptr);
    captureCommand<CaptureApi::zeCommandListAppendBarrier>(subCmdList, subGraph, nullptr, subCmdListHandle, joinEventHandle, 0U, nullptr);

    testGraph.tryJoinOnNextCommand(subCmdList, joinEvent);
    captureCommand<CaptureApi::zeCommandListAppendBarrier>(mainCmdList, testGraphPtr, nullptr, mainCmdListHandle, nullptr, 0U, nullptr);
    testGraph.stopCapturing();

    std::ostringstream dot;
    exporter.writeSubgraphs(dot, testGraph, 0);
    std::string output = dot.str();

    EXPECT_EQ(output.find("subgraph cluster"), std::string::npos);
    EXPECT_NE(output.find("L1_S0_C0"), std::string::npos);
}

TEST_F(GraphDotExporterFileTest, GivenEmptyGraphWhenExportToFileThenWritesValidDotContent) {
    Graph testGraph{&ctx, {.preallocated = true}};
    setupSuccessfulWrite(testGraph);

    auto result = exporter.exportToFile(testGraph, testFilePath.c_str());
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    std::string writtenContent = getWrittenContent();
    EXPECT_NE(writtenContent.find("digraph \"graph\" {"), std::string::npos);
    EXPECT_NE(writtenContent.find('}'), std::string::npos);

    EXPECT_EQ(mockFopenCalledBefore + 1, NEO::IoFunctions::mockFopenCalled);
    EXPECT_EQ(mockFwriteCalledBefore + 1, NEO::IoFunctions::mockFwriteCalled);
    EXPECT_EQ(mockFcloseCalledBefore + 1, NEO::IoFunctions::mockFcloseCalled);
}

TEST_F(GraphDotExporterFileTest, GivenFailedFileOpenWhenExportToFileThenReturnsUnknownError) {
    DebugManagerStateRestore restorer;
    NEO::debugManager.flags.PrintDebugMessages.set(true);

    Graph testGraph{&ctx, {.preallocated = true}};
    setupFailedOpen();

    StreamCapture capture;
    capture.captureStderr();

    auto result = exporter.exportToFile(testGraph, testFilePath.c_str());
    EXPECT_EQ(ZE_RESULT_ERROR_UNKNOWN, result);

    EXPECT_EQ(mockFopenCalledBefore + 1, NEO::IoFunctions::mockFopenCalled);
    EXPECT_EQ(mockFwriteCalledBefore, NEO::IoFunctions::mockFwriteCalled);

    auto errorMessage = capture.getCapturedStderr();
    auto expectedErrorMessage = "Failed to open file " + testFilePath + " for writing graph content\n";
    EXPECT_EQ(expectedErrorMessage, errorMessage);
}

TEST_F(GraphDotExporterFileTest, GivenFailedFileWriteWhenExportToFileThenReturnsUnknownError) {
    DebugManagerStateRestore restorer;
    NEO::debugManager.flags.PrintDebugMessages.set(true);

    Graph testGraph{&ctx, {.preallocated = true}};
    setupFailedWrite();

    StreamCapture capture;
    capture.captureStderr();

    auto result = exporter.exportToFile(testGraph, testFilePath.c_str());
    EXPECT_EQ(ZE_RESULT_ERROR_UNKNOWN, result);

    EXPECT_EQ(mockFopenCalledBefore + 1, NEO::IoFunctions::mockFopenCalled);
    EXPECT_EQ(mockFwriteCalledBefore + 1, NEO::IoFunctions::mockFwriteCalled);
    EXPECT_EQ(mockFcloseCalledBefore + 1, NEO::IoFunctions::mockFcloseCalled);

    auto errorMessage = capture.getCapturedStderr();
    auto expectedErrorMessage = "Failed to write graph content to file " + testFilePath + "\n";
    EXPECT_EQ(expectedErrorMessage, errorMessage);
}

TEST_F(GraphDotExporterFileTest, WhenGetGraphDumpDefaultFileNameThenComposedFromApplicationNamePidGraphIdAndHandles) {
    VariableBackup<std::string> processNameBackup(&NEO::SysCalls::getProcessNameResult, "myApp");
    Graph testGraph{&ctx, {.preallocated = true}};
    ExecutableGraph execGraph;
    auto expectedFileName = "myApp_" +
                            std::to_string(NEO::SysCalls::getProcessId()) + "_" +
                            std::to_string(testGraph.getId()) + "_" +
                            GraphDumpHelper::formatPointer(&testGraph) + "_" +
                            GraphDumpHelper::formatPointer(&execGraph) + ".dot";
    EXPECT_EQ(expectedFileName, getGraphDumpDefaultFileName(testGraph, execGraph));
}

TEST_F(GraphDotExporterFileTest, GivenEmptyApplicationNameWhenGetGraphDumpDefaultFileNameThenFallsBackToUnknownPrefix) {
    VariableBackup<std::string> processNameBackup(&NEO::SysCalls::getProcessNameResult, std::string{});
    Graph testGraph{&ctx, {.preallocated = true}};
    ExecutableGraph execGraph;
    auto expectedFileName = "unknown_" +
                            std::to_string(NEO::SysCalls::getProcessId()) + "_" +
                            std::to_string(testGraph.getId()) + "_" +
                            GraphDumpHelper::formatPointer(&testGraph) + "_" +
                            GraphDumpHelper::formatPointer(&execGraph) + ".dot";
    EXPECT_EQ(expectedFileName, getGraphDumpDefaultFileName(testGraph, execGraph));
}

TEST_F(GraphDotExporterFileTest, WhenDumpGraphOnInstantiateThenGraphContentWrittenToFile) {
    Graph testGraph{&ctx, {.preallocated = true}};
    ExecutableGraph execGraph;
    setupSuccessfulWrite(testGraph, GraphExportStyle::detailed, GraphExportEventNodes::hideInternal);

    dumpGraphOnInstantiate(testGraph, execGraph);

    EXPECT_EQ(mockFopenCalledBefore + 1, NEO::IoFunctions::mockFopenCalled);
    EXPECT_EQ(mockFwriteCalledBefore + 1, NEO::IoFunctions::mockFwriteCalled);
    EXPECT_EQ(mockFcloseCalledBefore + 1, NEO::IoFunctions::mockFcloseCalled);

    std::string writtenContent = getWrittenContent();
    EXPECT_NE(writtenContent.find("digraph \"graph\" {"), std::string::npos);
}

TEST(GraphDumpHelperTest, GivenNullptrAndPtrWhenFormatPointerIsCalledThenReturnsFormattedString) {
    EXPECT_EQ(GraphDumpHelper::formatPointer(nullptr), "nullptr");
    const void *ptr = reinterpret_cast<void *>(0x1234);
    EXPECT_EQ(GraphDumpHelper::formatPointer(ptr), "0x1234");
}

TEST(GraphDumpHelperTest, givenValueWhenFormatHexThenUppercaseHexWithPrefixReturned) {
    EXPECT_EQ("0x0", GraphDumpHelper::formatHex(0u));
    EXPECT_EQ("0x1C", GraphDumpHelper::formatHex(0x1Cu));
    EXPECT_EQ("0xFFFFFFFFFFFFFFFF", GraphDumpHelper::formatHex(UINT64_MAX));
}

TEST(GraphDumpHelperTest, givenWidthWhenFormatHexThenValueIsZeroPadded) {
    EXPECT_EQ("0x00000005", GraphDumpHelper::formatHex(5u, 8u));
    EXPECT_EQ("0x123456789", GraphDumpHelper::formatHex(0x123456789u, 8u));
}

TEST(GraphDumpHelperTest, givenFlagsWhenFormatFlagsThenEightDigitHexReturned) {
    EXPECT_EQ("0x00000000", GraphDumpHelper::formatFlags(0u));
    EXPECT_EQ("0x00000005", GraphDumpHelper::formatFlags(0x5u));
    EXPECT_EQ("0x80000000", GraphDumpHelper::formatFlags(0x80000000u));
}

TEST(GraphDumpHelperTest, givenStructureTypeWhenFormatStructureTypeThenEightDigitHexReturned) {
    EXPECT_EQ("0x00000001", GraphDumpHelper::formatStructureType(ZE_STRUCTURE_TYPE_DRIVER_PROPERTIES));
    EXPECT_EQ("0x00010002", GraphDumpHelper::formatStructureType(ZE_STRUCTURE_TYPE_RAYTRACING_MEM_ALLOC_EXT_DESC));
    EXPECT_EQ("0x00020001", GraphDumpHelper::formatStructureType(ZE_STRUCTURE_TYPE_RELAXED_ALLOCATION_LIMITS_EXP_DESC));
}

TEST(GraphDumpHelperTest, givenStructureTypeWhenFormatStructureExtTypeThenEightDigitHexReturned) {
    EXPECT_EQ("0x00030033", GraphDumpHelper::formatStructureExtType(ZE_STRUCTURE_TYPE_EVENT_EXP_FLAGS_DESC));
}

TEST(GraphDumpHelperTest, GivenGroupCountWhenFormatGroupCountIsCalledThenReturnsFormattedString) {
    ze_group_count_t groupCount{1, 2, 3};
    EXPECT_EQ(GraphDumpHelper::formatGroupCount(groupCount), "1x2x3");
}

TEST(GraphDumpHelperTest, GivenGroupSizeWhenFormatGroupSizeIsCalledThenReturnsFormattedString) {
    ze_group_size_t groupSize{1, 2, 3};
    EXPECT_EQ(GraphDumpHelper::formatGroupSize(groupSize), "1x2x3");
}

TEST(GraphDumpHelperTest, GivenNullptrWhenAddLaunchKernelExtensionParametersIsCalledThenParamsContainNullptr) {
    std::vector<std::pair<std::string, std::string>> params;
    GraphDumpHelper::addLaunchKernelExtensionParameters(params, nullptr, nullptr);

    EXPECT_EQ(params.size(), 1U);
    EXPECT_EQ(params[0].first, "pNext");
    EXPECT_EQ(params[0].second, "nullptr");
}

TEST(GraphDumpHelperTest, GivenLaunchKernelExtensionWhenAddLaunchKernelExtensionParametersIsCalledThenParamsAreFilledProperly) {
    ze_command_list_append_launch_kernel_param_cooperative_desc_t cooperativeDesc = {
        ZE_STRUCTURE_TYPE_COMMAND_LIST_APPEND_PARAM_COOPERATIVE_DESC, nullptr, static_cast<ze_bool_t>(true)};

    std::vector<std::pair<std::string, std::string>> params;
    GraphDumpHelper::addLaunchKernelExtensionParameters(params, &cooperativeDesc, &cooperativeDesc);

    EXPECT_EQ(params.size(), 3U);
    EXPECT_EQ(params[0].first, "pNext");
    EXPECT_EQ(params[0].second, L0::GraphDumpHelper::formatPointer(&cooperativeDesc));
    EXPECT_EQ(params[1].first, "cooperative.stype");
    EXPECT_EQ(params[1].second, L0::GraphDumpHelper::formatStructureType(cooperativeDesc.stype));
    EXPECT_EQ(params[2].first, "cooperative.isCooperative");
    EXPECT_EQ(params[2].second, "true");
}

TEST(GraphDumpHelperTest, GivenGraphNodeDescriptorWithCreatedNodeWhenAddLaunchKernelExtensionParametersIsCalledThenDescriptorFlagsAndResolvedNodeHandleTypeAndFlagsAreFilled) {
    constexpr ze_mutable_graph_node_exp_flags_t descriptorFlags = ZE_MUTABLE_GRAPH_NODE_EXP_FLAG_GROUP_COUNT;
    constexpr ze_mutable_graph_node_exp_flags_t graphNodeFlags = ZE_MUTABLE_GRAPH_NODE_EXP_FLAG_GROUP_COUNT | ZE_MUTABLE_GRAPH_NODE_EXP_FLAG_GROUP_SIZE;
    L0::GraphNode graphNode{ZE_GRAPH_NODE_EXP_TYPE_LAUNCH_KERNEL, graphNodeFlags};
    ze_graph_node_handle_t graphNodeHandle = graphNode.toHandle();
    ze_graph_node_exp_desc_t graphNodeDesc = {ZE_STRUCTURE_TYPE_GRAPH_NODE_EXP_DESC};
    graphNodeDesc.flags = descriptorFlags;
    graphNodeDesc.phNodeHandle = &graphNodeHandle;

    std::vector<std::pair<std::string, std::string>> params;
    GraphDumpHelper::addLaunchKernelExtensionParameters(params, &graphNodeDesc, &graphNodeDesc);

    ASSERT_EQ(6U, params.size());
    EXPECT_EQ("graphNode.stype", params[1].first);
    EXPECT_EQ(L0::GraphDumpHelper::formatStructureExtType(graphNodeDesc.stype), params[1].second);
    EXPECT_EQ("graphNode.flags", params[2].first);
    EXPECT_EQ(L0::GraphDumpHelper::formatFlags(descriptorFlags), params[2].second);
    EXPECT_EQ("graphNode.phNodeHandle", params[3].first);
    EXPECT_EQ(L0::GraphDumpHelper::formatPointer(graphNodeHandle), params[3].second);
    EXPECT_EQ("graphNode.phNodeHandle.type", params[4].first);
    EXPECT_EQ(std::to_string(static_cast<uint32_t>(ZE_GRAPH_NODE_EXP_TYPE_LAUNCH_KERNEL)), params[4].second);
    EXPECT_EQ("graphNode.phNodeHandle.flags", params[5].first);
    EXPECT_EQ(L0::GraphDumpHelper::formatFlags(graphNodeFlags), params[5].second);
}

TEST(GraphDumpHelperTest, GivenGraphNodeDescriptorWithoutNodeHandlePointerWhenAddLaunchKernelExtensionParametersIsCalledThenResolvedNodeHandleIsNullptrAndNodeTypeAndFlagsAreNotFilled) {
    ze_graph_node_exp_desc_t graphNodeDesc = {ZE_STRUCTURE_TYPE_GRAPH_NODE_EXP_DESC};

    std::vector<std::pair<std::string, std::string>> params;
    GraphDumpHelper::addLaunchKernelExtensionParameters(params, &graphNodeDesc, &graphNodeDesc);

    ASSERT_EQ(4U, params.size());
    EXPECT_EQ("graphNode.stype", params[1].first);
    EXPECT_EQ("graphNode.flags", params[2].first);
    EXPECT_EQ(L0::GraphDumpHelper::formatFlags(0u), params[2].second);
    EXPECT_EQ("graphNode.phNodeHandle", params[3].first);
    EXPECT_EQ("nullptr", params[3].second);
}

TEST(GraphDumpHelperTest, GivenMutableKernelDataDescriptorWhenAddLaunchKernelExtensionParametersIsCalledThenNumKernelsAndKernelGroupPointerAreFilled) {
    ze_kernel_handle_t kernelGroup[2] = {};
    ze_mutable_kernel_data_exp_desc_t mutableKernelDataDesc = {ZE_STRUCTURE_TYPE_MUTABLE_KERNEL_DATA_EXP_DESC};
    mutableKernelDataDesc.numKernels = 2u;
    mutableKernelDataDesc.phKernelGroup = kernelGroup;

    std::vector<std::pair<std::string, std::string>> params;
    GraphDumpHelper::addLaunchKernelExtensionParameters(params, &mutableKernelDataDesc, &mutableKernelDataDesc);

    ASSERT_EQ(4U, params.size());
    EXPECT_EQ("mutableKernelData.stype", params[1].first);
    EXPECT_EQ(L0::GraphDumpHelper::formatStructureExtType(mutableKernelDataDesc.stype), params[1].second);
    EXPECT_EQ("mutableKernelData.numKernels", params[2].first);
    EXPECT_EQ("2", params[2].second);
    EXPECT_EQ("mutableKernelData.phKernelGroup", params[3].first);
    EXPECT_EQ(L0::GraphDumpHelper::formatPointer(kernelGroup), params[3].second);
}

TEST(GraphDumpHelperTest, GivenUnknownLaunchKernelExtensionWhenAddLaunchKernelExtensionParametersIsCalledThenParamsAreFilledProperly) {
    ze_base_desc_t unknownDesc = {ZE_STRUCTURE_TYPE_FORCE_UINT32, nullptr};

    std::vector<std::pair<std::string, std::string>> params;
    GraphDumpHelper::addLaunchKernelExtensionParameters(params, &unknownDesc, &unknownDesc);

    EXPECT_EQ(params.size(), 2U);
    EXPECT_EQ(params[0].first, "pNext");
    EXPECT_EQ(params[0].second, L0::GraphDumpHelper::formatPointer(&unknownDesc));
    EXPECT_EQ(params[1].first, "extension.stype");
    EXPECT_EQ(params[1].second, L0::GraphDumpHelper::formatStructureType(unknownDesc.stype) + " (not recognized)");
}

TEST(GraphDumpHelperTest, GivenNullptrWhenAddEventExtensionParametersIsCalledThenParamsContainNullptr) {
    std::vector<std::pair<std::string, std::string>> params;
    GraphDumpHelper::addEventExtensionParameters(params, nullptr, nullptr);

    EXPECT_EQ(params.size(), 1U);
    EXPECT_EQ(params[0].first, "pNext");
    EXPECT_EQ(params[0].second, "nullptr");
}

TEST(GraphDumpHelperTest, GivenEventFlagsExtensionWhenAddEventExpExtensionParametersIsCalledThenParamsAreFilledProperly) {
    ze_event_exp_flags_desc_t eventFlagsDesc = {
        ZE_STRUCTURE_TYPE_EVENT_EXP_FLAGS_DESC, nullptr, ZE_EVENT_EXP_FLAG_APPEND_GRAPH_EXTERNAL};

    std::vector<std::pair<std::string, std::string>> params;
    GraphDumpHelper::addEventExtensionParameters(params, &eventFlagsDesc, &eventFlagsDesc);

    EXPECT_EQ(params.size(), 3U);
    EXPECT_EQ(params[0].first, "pNext");
    EXPECT_EQ(params[0].second, L0::GraphDumpHelper::formatPointer(&eventFlagsDesc));
    EXPECT_EQ(params[1].first, "eventFlagsExp.stype");
    EXPECT_EQ(params[1].second, L0::GraphDumpHelper::formatStructureExtType(eventFlagsDesc.stype));
    EXPECT_EQ(params[2].first, "eventFlagsExp.flags");
    EXPECT_EQ(params[2].second, L0::GraphDumpHelper::formatFlags(ZE_EVENT_EXP_FLAG_APPEND_GRAPH_EXTERNAL));
}

TEST(GraphDumpHelperTest, GivenEventFlagsExtensionWhenAddEventCoreExtensionParametersIsCalledThenParamsAreFilledProperly) {
    ze_event_ext_flags_desc_t eventFlagsDesc = {
        ZE_STRUCTURE_TYPE_EVENT_EXT_FLAGS_DESC, nullptr, ZE_EVENT_EXT_FLAG_APPEND_GRAPH_EXTERNAL};

    std::vector<std::pair<std::string, std::string>> params;
    GraphDumpHelper::addEventExtensionParameters(params, &eventFlagsDesc, &eventFlagsDesc);

    EXPECT_EQ(params.size(), 3U);
    EXPECT_EQ(params[0].first, "pNext");
    EXPECT_EQ(params[0].second, L0::GraphDumpHelper::formatPointer(&eventFlagsDesc));
    EXPECT_EQ(params[1].first, "eventFlagsExt.stype");
    EXPECT_EQ(params[1].second, L0::GraphDumpHelper::formatStructureType(eventFlagsDesc.stype));
    EXPECT_EQ(params[2].first, "eventFlagsExt.flags");
    EXPECT_EQ(params[2].second, L0::GraphDumpHelper::formatFlags(ZE_EVENT_EXT_FLAG_APPEND_GRAPH_EXTERNAL));
}

TEST(GraphDumpHelperTest, GivenUnknownEventExtensionWhenAddEventExtensionParametersIsCalledThenParamsAreFilledProperly) {
    ze_base_desc_t unknownDesc = {ZE_STRUCTURE_TYPE_FORCE_UINT32, nullptr};

    std::vector<std::pair<std::string, std::string>> params;
    GraphDumpHelper::addEventExtensionParameters(params, &unknownDesc, &unknownDesc);

    EXPECT_EQ(params.size(), 2U);
    EXPECT_EQ(params[0].first, "pNext");
    EXPECT_EQ(params[0].second, L0::GraphDumpHelper::formatPointer(&unknownDesc));
    EXPECT_EQ(params[1].first, "extension.stype");
    EXPECT_EQ(params[1].second, L0::GraphDumpHelper::formatStructureType(unknownDesc.stype) + " (not recognized)");
}

DEFINE_APIARGS_FIELDS(zeCommandListAppendWriteGlobalTimestamp, "hCommandList", "dstptr", "hSignalEvent", "numWaitEvents", "phWaitEvents", "phWaitEvents[0]");
DEFINE_APIARGS_FIELDS(zeCommandListAppendBarrier, "hCommandList", "hSignalEvent", "numWaitEvents", "phWaitEvents", "phWaitEvents[0]");
DEFINE_APIARGS_FIELDS(zeCommandListAppendMemoryRangesBarrier, "hCommandList", "numRanges", "pRangeSizes", "pRanges", "hSignalEvent", "numWaitEvents", "phWaitEvents", "phWaitEvents[0]");
DEFINE_APIARGS_FIELDS(zeCommandListAppendMemoryCopy, "hCommandList", "dstptr", "srcptr", "size", "hSignalEvent", "numWaitEvents", "phWaitEvents", "phWaitEvents[0]");
DEFINE_APIARGS_FIELDS(zeCommandListAppendMemoryFill, "hCommandList", "ptr", "pattern", "patternSize", "size", "hSignalEvent", "numWaitEvents", "phWaitEvents", "phWaitEvents[0]");
DEFINE_APIARGS_FIELDS(zeCommandListAppendMemoryCopyRegion, "hCommandList", "dstptr", "dstRegion", "dstPitch", "dstSlicePitch", "srcptr", "srcRegion", "srcPitch", "srcSlicePitch", "hSignalEvent", "numWaitEvents", "phWaitEvents", "phWaitEvents[0]");
DEFINE_APIARGS_FIELDS(zeCommandListAppendMemoryCopyFromContext, "hCommandList", "dstptr", "hContextSrc", "srcptr", "size", "hSignalEvent", "numWaitEvents", "phWaitEvents", "phWaitEvents[0]");
DEFINE_APIARGS_FIELDS(zeCommandListAppendImageCopy, "hCommandList", "hDstImage", "hSrcImage", "hSignalEvent", "numWaitEvents", "phWaitEvents", "phWaitEvents[0]");
DEFINE_APIARGS_FIELDS(zeCommandListAppendImageCopyRegion, "hCommandList", "hDstImage", "hSrcImage", "pDstRegion", "pSrcRegion", "hSignalEvent", "numWaitEvents", "phWaitEvents", "phWaitEvents[0]");
DEFINE_APIARGS_FIELDS(zeCommandListAppendImageCopyToMemory, "hCommandList", "dstptr", "hSrcImage", "pSrcRegion", "hSignalEvent", "numWaitEvents", "phWaitEvents", "phWaitEvents[0]");
DEFINE_APIARGS_FIELDS(zeCommandListAppendImageCopyFromMemory, "hCommandList", "hDstImage", "srcptr", "pDstRegion", "hSignalEvent", "numWaitEvents", "phWaitEvents", "phWaitEvents[0]");
DEFINE_APIARGS_FIELDS(zeCommandListAppendMemoryPrefetch, "hCommandList", "ptr", "size");
DEFINE_APIARGS_FIELDS(zeCommandListAppendMemAdvise, "hCommandList", "hDevice", "ptr", "size", "advice");
DEFINE_APIARGS_FIELDS(zeCommandListAppendSignalEvent, "hCommandList", "hEvent");
DEFINE_APIARGS_FIELDS(zeCommandListAppendSignalEventWithParameters, "hCommandList", "pNext", "hEvent");
DEFINE_APIARGS_FIELDS(zeCommandListAppendWaitOnEvents, "hCommandList", "numEvents", "phEvents", "phEvents[0]");
DEFINE_APIARGS_FIELDS(zeCommandListAppendWaitOnEventsWithParameters, "hCommandList", "pNext", "numEvents", "phEvents", "phEvents[0]");
DEFINE_APIARGS_FIELDS(zeCommandListAppendEventReset, "hCommandList", "hEvent");
DEFINE_APIARGS_FIELDS(zeCommandListAppendQueryKernelTimestamps, "hCommandList", "numEvents", "phEvents", "phEvents[0]", "dstptr", "pOffsets", "hSignalEvent", "numWaitEvents", "phWaitEvents", "phWaitEvents[0]");
DEFINE_APIARGS_FIELDS(zeCommandListAppendLaunchKernel, "hCommandList", "hKernel", "kernelName", "launchFuncArgs", "hSignalEvent", "numWaitEvents", "phWaitEvents", "phWaitEvents[0]");
DEFINE_APIARGS_FIELDS(zeCommandListAppendLaunchCooperativeKernel, "hCommandList", "hKernel", "kernelName", "launchFuncArgs", "hSignalEvent", "numWaitEvents", "phWaitEvents", "phWaitEvents[0]");
DEFINE_APIARGS_FIELDS(zeCommandListAppendLaunchKernelIndirect, "hCommandList", "hKernel", "kernelName", "pLaunchArgumentsBuffer", "hSignalEvent", "numWaitEvents", "phWaitEvents", "phWaitEvents[0]");
DEFINE_APIARGS_FIELDS(zeCommandListAppendLaunchKernelWithParameters, "hCommandList", "hKernel", "kernelName", "groupCounts", "pNext", "hSignalEvent", "numWaitEvents", "phWaitEvents", "phWaitEvents[0]");
DEFINE_APIARGS_FIELDS(zeCommandListAppendLaunchKernelWithArguments, "hCommandList", "hKernel", "kernelName", "groupCounts", "groupSizes", "pArguments", "pNext", "hSignalEvent", "numWaitEvents", "phWaitEvents", "phWaitEvents[0]");
DEFINE_APIARGS_FIELDS(zeCommandListAppendLaunchMultipleKernelsIndirect, "hCommandList", "numKernels", "phKernels", "pCountBuffer", "pLaunchArgumentsBuffer", "hSignalEvent", "numWaitEvents", "phWaitEvents", "phWaitEvents[0]");
DEFINE_APIARGS_FIELDS(zeCommandListAppendSignalExternalSemaphoreExt, "hCommandList", "numSemaphores", "phSemaphores", "phSemaphores[0]", "signalParams", "hSignalEvent", "numWaitEvents", "phWaitEvents", "phWaitEvents[0]");
DEFINE_APIARGS_FIELDS(zeCommandListAppendWaitExternalSemaphoreExt, "hCommandList", "numSemaphores", "phSemaphores", "phSemaphores[0]", "waitParams", "hSignalEvent", "numWaitEvents", "phWaitEvents", "phWaitEvents[0]");
DEFINE_APIARGS_FIELDS(zeCommandListAppendImageCopyToMemoryExt, "hCommandList", "dstptr", "hSrcImage", "pSrcRegion", "destRowPitch", "destSlicePitch", "hSignalEvent", "numWaitEvents", "phWaitEvents", "phWaitEvents[0]");
DEFINE_APIARGS_FIELDS(zeCommandListAppendImageCopyFromMemoryExt, "hCommandList", "hDstImage", "srcptr", "pDstRegion", "srcRowPitch", "srcSlicePitch", "hSignalEvent", "numWaitEvents", "phWaitEvents", "phWaitEvents[0]");
DEFINE_APIARGS_FIELDS(zeCommandListAppendMemoryCopyWithParameters, "hCommandList", "dstptr", "srcptr", "size", "pNext", "hSignalEvent", "numWaitEvents", "phWaitEvents", "phWaitEvents[0]");
DEFINE_APIARGS_FIELDS(zeCommandListAppendMemoryFillWithParameters, "hCommandList", "ptr", "pattern", "patternSize", "size", "pNext", "hSignalEvent", "numWaitEvents", "phWaitEvents", "phWaitEvents[0]");
DEFINE_APIARGS_FIELDS(zeCommandListAppendHostFunction, "hCommandList", "pHostFunction", "pUserData", "pNext", "hSignalEvent", "numWaitEvents", "phWaitEvents", "phWaitEvents[0]");
DEFINE_APIARGS_FIELDS(zetCommandListAppendMetricStreamerMarker, "hCommandList", "hMetricStreamer", "value");
DEFINE_APIARGS_FIELDS(zetCommandListAppendMetricQueryBegin, "hCommandList", "hMetricQuery");
DEFINE_APIARGS_FIELDS(zetCommandListAppendMetricQueryEnd, "hCommandList", "hMetricQuery", "hSignalEvent", "numWaitEvents", "phWaitEvents", "phWaitEvents[0]");
DEFINE_APIARGS_FIELDS(zetCommandListAppendMetricMemoryBarrier, "hCommandList");
DEFINE_APIARGS_FIELDS(zetCommandListAppendMarkerExp, "hCommandList", "hMetricGroup", "value");
DEFINE_APIARGS_FIELDS(NoopedCommandListFailedFunction, "hCommandList", "failed_function_name", "failed_function_return_value");

TEST_F(ExtractParametersTest, zeCommandListAppendWriteGlobalTimestamp) {
    Closure<CaptureApi::zeCommandListAppendWriteGlobalTimestamp>::ApiArgs args{};
    args.numWaitEvents = 1;
    args.phWaitEvents = dummyEvents;
    args.hSignalEvent = dummyEvents[0];
    expectAllApiArgsPresent<CaptureApi::zeCommandListAppendWriteGlobalTimestamp>(args);
}

TEST_F(ExtractParametersTest, zeCommandListAppendBarrier) {
    Closure<CaptureApi::zeCommandListAppendBarrier>::ApiArgs args{};
    args.numWaitEvents = 1;
    args.phWaitEvents = dummyEvents;
    args.hSignalEvent = dummyEvents[0];
    expectAllApiArgsPresent<CaptureApi::zeCommandListAppendBarrier>(args);
}

TEST_F(ExtractParametersTest, zeCommandListAppendMemoryRangesBarrier) {
    Closure<CaptureApi::zeCommandListAppendMemoryRangesBarrier>::ApiArgs args{};
    args.numWaitEvents = 1;
    args.phWaitEvents = dummyEvents;
    args.hSignalEvent = dummyEvents[0];
    args.numRanges = 1;
    args.pRangeSizes = dummyRangeSizes;
    args.pRanges = dummyRanges;
    expectAllApiArgsPresent<CaptureApi::zeCommandListAppendMemoryRangesBarrier>(args);
}

TEST_F(ExtractParametersTest, zeCommandListAppendMemoryCopy) {
    Closure<CaptureApi::zeCommandListAppendMemoryCopy>::ApiArgs args{};
    args.numWaitEvents = 1;
    args.phWaitEvents = dummyEvents;
    args.hSignalEvent = dummyEvents[0];
    expectAllApiArgsPresent<CaptureApi::zeCommandListAppendMemoryCopy>(args);
}

TEST_F(ExtractParametersTest, zeCommandListAppendMemoryFill) {
    Closure<CaptureApi::zeCommandListAppendMemoryFill>::ApiArgs args{};
    args.numWaitEvents = 1;
    args.phWaitEvents = dummyEvents;
    args.hSignalEvent = dummyEvents[0];
    expectAllApiArgsPresent<CaptureApi::zeCommandListAppendMemoryFill>(args);
}

TEST_F(ExtractParametersTest, zeCommandListAppendMemoryCopyRegion) {
    Closure<CaptureApi::zeCommandListAppendMemoryCopyRegion>::ApiArgs args{};
    args.numWaitEvents = 1;
    args.phWaitEvents = dummyEvents;
    args.hSignalEvent = dummyEvents[0];
    expectAllApiArgsPresent<CaptureApi::zeCommandListAppendMemoryCopyRegion>(args);
}

TEST_F(ExtractParametersTest, zeCommandListAppendMemoryCopyFromContext) {
    Closure<CaptureApi::zeCommandListAppendMemoryCopyFromContext>::ApiArgs args{};
    args.numWaitEvents = 1;
    args.phWaitEvents = dummyEvents;
    args.hSignalEvent = dummyEvents[0];
    expectAllApiArgsPresent<CaptureApi::zeCommandListAppendMemoryCopyFromContext>(args);
}

TEST_F(ExtractParametersTest, zeCommandListAppendImageCopy) {
    Closure<CaptureApi::zeCommandListAppendImageCopy>::ApiArgs args{};
    args.numWaitEvents = 1;
    args.phWaitEvents = dummyEvents;
    args.hSignalEvent = dummyEvents[0];
    expectAllApiArgsPresent<CaptureApi::zeCommandListAppendImageCopy>(args);
}

TEST_F(ExtractParametersTest, zeCommandListAppendImageCopyRegion) {
    Closure<CaptureApi::zeCommandListAppendImageCopyRegion>::ApiArgs args{};
    args.numWaitEvents = 1;
    args.phWaitEvents = dummyEvents;
    args.hSignalEvent = dummyEvents[0];
    args.hDstImage = reinterpret_cast<ze_image_handle_t>(0x1);
    args.hSrcImage = reinterpret_cast<ze_image_handle_t>(0x2);
    args.pDstRegion = &dummyRegion;
    args.pSrcRegion = &dummyRegion;
    expectAllApiArgsPresent<CaptureApi::zeCommandListAppendImageCopyRegion>(args);
}

TEST_F(ExtractParametersTest, zeCommandListAppendImageCopyToMemory) {
    Closure<CaptureApi::zeCommandListAppendImageCopyToMemory>::ApiArgs args{};
    args.numWaitEvents = 1;
    args.phWaitEvents = dummyEvents;
    args.hSignalEvent = dummyEvents[0];
    args.pSrcRegion = &dummyRegion;
    expectAllApiArgsPresent<CaptureApi::zeCommandListAppendImageCopyToMemory>(args);
}

TEST_F(ExtractParametersTest, zeCommandListAppendImageCopyFromMemory) {
    Closure<CaptureApi::zeCommandListAppendImageCopyFromMemory>::ApiArgs args{};
    args.numWaitEvents = 1;
    args.phWaitEvents = dummyEvents;
    args.hSignalEvent = dummyEvents[0];
    args.pDstRegion = &dummyRegion;
    expectAllApiArgsPresent<CaptureApi::zeCommandListAppendImageCopyFromMemory>(args);
}

TEST_F(ExtractParametersTest, zeCommandListAppendMemoryPrefetch) {
    Closure<CaptureApi::zeCommandListAppendMemoryPrefetch>::ApiArgs args{};
    expectAllApiArgsPresent<CaptureApi::zeCommandListAppendMemoryPrefetch>(args);
}

TEST_F(ExtractParametersTest, zeCommandListAppendMemAdvise) {
    Closure<CaptureApi::zeCommandListAppendMemAdvise>::ApiArgs args{};
    expectAllApiArgsPresent<CaptureApi::zeCommandListAppendMemAdvise>(args);
}

TEST_F(ExtractParametersTest, zeCommandListAppendSignalEvent) {
    Closure<CaptureApi::zeCommandListAppendSignalEvent>::ApiArgs args{};
    expectAllApiArgsPresent<CaptureApi::zeCommandListAppendSignalEvent>(args);
}

TEST_F(ExtractParametersTest, zeCommandListAppendSignalEventWithParameters) {
    MockEvent event;
    Closure<CaptureApi::zeCommandListAppendSignalEventWithParameters>::ApiArgs args{};
    args.hEvent = event.toHandle();
    expectAllApiArgsPresent<CaptureApi::zeCommandListAppendSignalEventWithParameters>(args);
}

TEST_F(ExtractParametersTest, zeCommandListAppendWaitOnEvents) {
    Closure<CaptureApi::zeCommandListAppendWaitOnEvents>::ApiArgs args{};
    args.numEvents = 1;
    args.phEvents = dummyEvents;
    expectAllApiArgsPresent<CaptureApi::zeCommandListAppendWaitOnEvents>(args);
}

TEST_F(ExtractParametersTest, zeCommandListAppendWaitOnEventsWithParameters) {
    Closure<CaptureApi::zeCommandListAppendWaitOnEventsWithParameters>::ApiArgs args{};
    args.numEvents = 1;
    args.phEvents = dummyEvents;
    expectAllApiArgsPresent<CaptureApi::zeCommandListAppendWaitOnEventsWithParameters>(args);
}

TEST_F(ExtractParametersTest, zeCommandListAppendEventReset) {
    Closure<CaptureApi::zeCommandListAppendEventReset>::ApiArgs args{};
    expectAllApiArgsPresent<CaptureApi::zeCommandListAppendEventReset>(args);
}

TEST_F(ExtractParametersTest, zeCommandListAppendQueryKernelTimestamps) {
    Closure<CaptureApi::zeCommandListAppendQueryKernelTimestamps>::ApiArgs args{};
    args.numEvents = 1;
    args.phEvents = dummyEvents;
    args.numWaitEvents = 1;
    args.phWaitEvents = dummyEvents;
    args.hSignalEvent = dummyEvents[0];
    args.pOffsets = dummyOffsets;
    expectAllApiArgsPresent<CaptureApi::zeCommandListAppendQueryKernelTimestamps>(args);
}

TEST_F(ExtractParametersTest, zeCommandListAppendLaunchKernel) {
    Closure<CaptureApi::zeCommandListAppendLaunchKernel>::ApiArgs args{};
    args.numWaitEvents = 1;
    args.phWaitEvents = dummyEvents;
    args.hSignalEvent = dummyEvents[0];
    args.kernelHandle = kernel.get();
    args.launchKernelArgs = &dummyLaunchArgs;
    expectAllApiArgsPresent<CaptureApi::zeCommandListAppendLaunchKernel>(args);
}

TEST_F(ExtractParametersTest, zeCommandListAppendLaunchCooperativeKernel) {
    Closure<CaptureApi::zeCommandListAppendLaunchCooperativeKernel>::ApiArgs args{};
    args.numWaitEvents = 1;
    args.phWaitEvents = dummyEvents;
    args.hSignalEvent = dummyEvents[0];
    args.kernelHandle = kernel.get();
    args.launchKernelArgs = &dummyLaunchArgs;
    expectAllApiArgsPresent<CaptureApi::zeCommandListAppendLaunchCooperativeKernel>(args);
}

TEST_F(ExtractParametersTest, zeCommandListAppendLaunchKernelIndirect) {
    Closure<CaptureApi::zeCommandListAppendLaunchKernelIndirect>::ApiArgs args{};
    args.numWaitEvents = 1;
    args.phWaitEvents = dummyEvents;
    args.hSignalEvent = dummyEvents[0];
    args.kernelHandle = kernel.get();
    args.launchArgsBuffer = &dummyLaunchArgs;
    expectAllApiArgsPresent<CaptureApi::zeCommandListAppendLaunchKernelIndirect>(args);
}

TEST_F(ExtractParametersTest, zeCommandListAppendLaunchKernelWithParameters) {
    Closure<CaptureApi::zeCommandListAppendLaunchKernelWithParameters>::ApiArgs args{nullptr};
    args.numWaitEvents = 1;
    args.phWaitEvents = dummyEvents;
    args.hSignalEvent = dummyEvents[0];
    args.kernelHandle = kernel->toHandle();
    args.pGroupCounts = &dummyLaunchArgs;
    expectAllApiArgsPresent<CaptureApi::zeCommandListAppendLaunchKernelWithParameters>(args);
}

TEST_F(ExtractParametersTest, NoopedCommandListFailedFunction) {
    Closure<CaptureApi::NoopedCommandListFailedFunction>::ApiArgs args{};
    args.failedFunctionName = "dummyFunction";
    expectAllApiArgsPresent<CaptureApi::NoopedCommandListFailedFunction>(args);

    Closure<CaptureApi::NoopedCommandListFailedFunction> closure(args, storage);
    auto params = GraphDumpHelper::extractParameters<CaptureApi::NoopedCommandListFailedFunction>(closure, storage);

    std::string cmdListHandle = GraphDumpHelper::formatPointer(nullptr);
    EXPECT_EQ(cmdListHandle, getParamValue(params, "hCommandList"));
    std::string expectedFailedFunctionName = "dummyFunction";
    EXPECT_EQ(expectedFailedFunctionName, getParamValue(params, "failed_function_name"));
    std::string expectedFailedFunctionReturnValue = "0x0";
    EXPECT_EQ(expectedFailedFunctionReturnValue, getParamValue(params, "failed_function_return_value"));
}

TEST_F(ExtractParametersTest, zeCommandListAppendLaunchKernelWithArguments) {
    const ze_group_size_t groupSizes{dummyLaunchArgs.groupCountX, dummyLaunchArgs.groupCountY, dummyLaunchArgs.groupCountZ};
    Closure<CaptureApi::zeCommandListAppendLaunchKernelWithArguments>::ApiArgs args{
        .hCommandList = nullptr,
        .kernelHandle = kernel->toHandle(),
        .groupCounts = dummyLaunchArgs,
        .groupSizes = groupSizes,
        .pArguments = nullptr,
        .pNext = nullptr,
        .hSignalEvent = dummyEvents[0],
        .numWaitEvents = 1U,
        .phWaitEvents = dummyEvents};
    expectAllApiArgsPresent<CaptureApi::zeCommandListAppendLaunchKernelWithArguments>(args);
}

TEST_F(ExtractParametersTest, zeCommandListAppendLaunchMultipleKernelsIndirect) {
    Closure<CaptureApi::zeCommandListAppendLaunchMultipleKernelsIndirect>::ApiArgs args{};
    args.numWaitEvents = 1;
    args.phWaitEvents = dummyEvents;
    args.hSignalEvent = dummyEvents[0];
    args.numKernels = 1;
    args.phKernels = dummyKernels;
    args.pCountBuffer = dummyCountBuffer;
    args.launchArgsBuffer = &dummyLaunchArgs;
    expectAllApiArgsPresent<CaptureApi::zeCommandListAppendLaunchMultipleKernelsIndirect>(args);
}

TEST_F(ExtractParametersTest, zeCommandListAppendSignalExternalSemaphoreExt) {
    Closure<CaptureApi::zeCommandListAppendSignalExternalSemaphoreExt>::ApiArgs args{};
    args.numWaitEvents = 1;
    args.phWaitEvents = dummyEvents;
    args.hSignalEvent = dummyEvents[0];
    args.numSemaphores = 1;
    args.phSemaphores = dummySemaphores;
    args.signalParams = &dummySignalParams;
    expectAllApiArgsPresent<CaptureApi::zeCommandListAppendSignalExternalSemaphoreExt>(args);
}

TEST_F(ExtractParametersTest, zeCommandListAppendWaitExternalSemaphoreExt) {
    Closure<CaptureApi::zeCommandListAppendWaitExternalSemaphoreExt>::ApiArgs args{};
    args.numWaitEvents = 1;
    args.phWaitEvents = dummyEvents;
    args.hSignalEvent = dummyEvents[0];
    args.numSemaphores = 1;
    args.phSemaphores = dummySemaphores;
    args.waitParams = &dummyWaitParams;
    expectAllApiArgsPresent<CaptureApi::zeCommandListAppendWaitExternalSemaphoreExt>(args);
}

TEST_F(ExtractParametersTest, zeCommandListAppendImageCopyToMemoryExt) {
    Closure<CaptureApi::zeCommandListAppendImageCopyToMemoryExt>::ApiArgs args{};
    args.numWaitEvents = 1;
    args.phWaitEvents = dummyEvents;
    args.hSignalEvent = dummyEvents[0];
    args.pSrcRegion = &dummyRegion;
    expectAllApiArgsPresent<CaptureApi::zeCommandListAppendImageCopyToMemoryExt>(args);
}

TEST_F(ExtractParametersTest, zeCommandListAppendImageCopyFromMemoryExt) {
    Closure<CaptureApi::zeCommandListAppendImageCopyFromMemoryExt>::ApiArgs args{};
    args.numWaitEvents = 1;
    args.phWaitEvents = dummyEvents;
    args.hSignalEvent = dummyEvents[0];
    args.pDstRegion = &dummyRegion;
    expectAllApiArgsPresent<CaptureApi::zeCommandListAppendImageCopyFromMemoryExt>(args);
}

TEST_F(ExtractParametersTest, zeCommandListAppendHostFunction) {
    Closure<CaptureApi::zeCommandListAppendHostFunction>::ApiArgs args{};
    args.pHostFunction = reinterpret_cast<ze_host_function_callback_t>(0xA0);
    args.pUserData = reinterpret_cast<void *>(0xB0);
    args.pNext = nullptr;
    args.numWaitEvents = 1;
    args.phWaitEvents = dummyEvents;
    args.hSignalEvent = dummyEvents[0];
    expectAllApiArgsPresent<CaptureApi::zeCommandListAppendHostFunction>(args);
}

TEST_F(ExtractParametersTest, zetCommandListAppendMetricStreamerMarker) {
    Closure<CaptureApi::zetCommandListAppendMetricStreamerMarker>::ApiArgs args{};
    args.hMetricStreamer = reinterpret_cast<zet_metric_streamer_handle_t>(0x1234);
    args.value = 3U;
    expectAllApiArgsPresent<CaptureApi::zetCommandListAppendMetricStreamerMarker>(args);
}

TEST_F(ExtractParametersTest, zetCommandListAppendMetricQueryBegin) {
    Closure<CaptureApi::zetCommandListAppendMetricQueryBegin>::ApiArgs args{};
    args.hMetricQuery = reinterpret_cast<zet_metric_query_handle_t>(0x1234);
    expectAllApiArgsPresent<CaptureApi::zetCommandListAppendMetricQueryBegin>(args);
}

TEST_F(ExtractParametersTest, zetCommandListAppendMetricQueryEnd) {
    Closure<CaptureApi::zetCommandListAppendMetricQueryEnd>::ApiArgs args{};
    args.hMetricQuery = reinterpret_cast<zet_metric_query_handle_t>(0x1234);
    args.hSignalEvent = dummyEvents[0];
    args.numWaitEvents = 1;
    args.phWaitEvents = dummyEvents;
    expectAllApiArgsPresent<CaptureApi::zetCommandListAppendMetricQueryEnd>(args);
}

TEST_F(ExtractParametersTest, zetCommandListAppendMetricMemoryBarrier) {
    Closure<CaptureApi::zetCommandListAppendMetricMemoryBarrier>::ApiArgs args{};
    expectAllApiArgsPresent<CaptureApi::zetCommandListAppendMetricMemoryBarrier>(args);
}

TEST_F(ExtractParametersTest, zetCommandListAppendMarkerExp) {
    Closure<CaptureApi::zetCommandListAppendMarkerExp>::ApiArgs args{};
    args.hMetricGroup = reinterpret_cast<zet_metric_group_handle_t>(0x1234);
    args.value = 7U;
    expectAllApiArgsPresent<CaptureApi::zetCommandListAppendMarkerExp>(args);
}

TEST_F(ExtractParametersTest, GivenMultipleWaitEventsWhenExtractParametersIsCalledThenParametersAreExtractedCorrectly) {
    ze_event_handle_t multipleWaitEvents[2] = {
        reinterpret_cast<ze_event_handle_t>(0x100),
        reinterpret_cast<ze_event_handle_t>(0x200)};

    Closure<CaptureApi::zeCommandListAppendBarrier>::ApiArgs args{};
    args.numWaitEvents = 2;
    args.phWaitEvents = multipleWaitEvents;
    args.hSignalEvent = dummyEvents[0];
    Closure<CaptureApi::zeCommandListAppendBarrier> closure(args, storage);
    auto params = GraphDumpHelper::extractParameters<CaptureApi::zeCommandListAppendBarrier>(closure, storage);

    EXPECT_TRUE(hasParam(params, "phWaitEvents"));
    EXPECT_TRUE(hasParam(params, "phWaitEvents[0]"));
    EXPECT_TRUE(hasParam(params, "phWaitEvents[1]"));

    std::string waitEventStr1 = GraphDumpHelper::formatPointer(multipleWaitEvents[0]);
    std::string waitEventStr2 = GraphDumpHelper::formatPointer(multipleWaitEvents[1]);
    EXPECT_EQ(getParamValue(params, "phWaitEvents[0]"), waitEventStr1);
    EXPECT_EQ(getParamValue(params, "phWaitEvents[1]"), waitEventStr2);
}

TEST_F(ExtractParametersTest, GivenMultipleEventsWhenExtractParametersIsCalledThenParametersAreExtractedCorrectly) {
    constexpr uintptr_t firstEventAddress = 0x400;
    constexpr uintptr_t secondEventAddress = 0x500;
    ze_event_handle_t multipleEvents[2] = {
        reinterpret_cast<ze_event_handle_t>(firstEventAddress),
        reinterpret_cast<ze_event_handle_t>(secondEventAddress)};

    Closure<CaptureApi::zeCommandListAppendWaitOnEvents>::ApiArgs args{};
    args.numEvents = 2;
    args.phEvents = multipleEvents;

    Closure<CaptureApi::zeCommandListAppendWaitOnEvents> closure(args, storage);
    auto params = GraphDumpHelper::extractParameters<CaptureApi::zeCommandListAppendWaitOnEvents>(closure, storage);

    EXPECT_TRUE(hasParam(params, "phEvents"));
    EXPECT_TRUE(hasParam(params, "phEvents[0]"));
    EXPECT_TRUE(hasParam(params, "phEvents[1]"));

    std::string eventStr1 = GraphDumpHelper::formatPointer(multipleEvents[0]);
    std::string eventStr2 = GraphDumpHelper::formatPointer(multipleEvents[1]);
    EXPECT_EQ(getParamValue(params, "phEvents[0]"), eventStr1);
    EXPECT_EQ(getParamValue(params, "phEvents[1]"), eventStr2);
}

TEST_F(ExtractParametersTest, GivenMultipleSemaphoresWhenExtractParametersIsCalledThenParametersAreExtractedCorrectly) {
    constexpr uintptr_t firstSemaphoreAddress = 0x600;
    constexpr uintptr_t secondSemaphoreAddress = 0x700;
    ze_external_semaphore_ext_handle_t multipleSemaphores[2] = {
        reinterpret_cast<ze_external_semaphore_ext_handle_t>(firstSemaphoreAddress),
        reinterpret_cast<ze_external_semaphore_ext_handle_t>(secondSemaphoreAddress)};

    Closure<CaptureApi::zeCommandListAppendSignalExternalSemaphoreExt>::ApiArgs args{};
    args.numSemaphores = 2;
    args.phSemaphores = multipleSemaphores;
    args.signalParams = &dummySignalParams;

    Closure<CaptureApi::zeCommandListAppendSignalExternalSemaphoreExt> closure(args, storage);
    auto params = GraphDumpHelper::extractParameters<CaptureApi::zeCommandListAppendSignalExternalSemaphoreExt>(closure, storage);

    EXPECT_TRUE(hasParam(params, "phSemaphores"));
    EXPECT_TRUE(hasParam(params, "phSemaphores[0]"));
    EXPECT_TRUE(hasParam(params, "phSemaphores[1]"));

    std::string semaphoreStr1 = GraphDumpHelper::formatPointer(multipleSemaphores[0]);
    std::string semaphoreStr2 = GraphDumpHelper::formatPointer(multipleSemaphores[1]);
    EXPECT_EQ(getParamValue(params, "phSemaphores[0]"), semaphoreStr1);
    EXPECT_EQ(getParamValue(params, "phSemaphores[1]"), semaphoreStr2);
}

TEST_F(ExtractParametersTest, GivenZeroEventsWhenExtractParametersIsCalledThenNoIndividualEntriesArePresent) {
    Closure<CaptureApi::zeCommandListAppendWaitOnEvents>::ApiArgs args{};
    args.numEvents = 0;
    args.phEvents = nullptr;

    Closure<CaptureApi::zeCommandListAppendWaitOnEvents> closure(args, storage);
    auto params = GraphDumpHelper::extractParameters<CaptureApi::zeCommandListAppendWaitOnEvents>(closure, storage);

    EXPECT_TRUE(hasParam(params, "hCommandList"));
    EXPECT_FALSE(hasParam(params, "numEvents"));
    EXPECT_FALSE(hasParam(params, "phEvents"));
    EXPECT_FALSE(hasParam(params, "phEvents[0]"));
}

TEST_F(ExtractParametersTest, GivenNoOptionalRegionParametersWhenExtractParametersIsCalledThenNoRegionEntriesArePresent) {
    Closure<CaptureApi::zeCommandListAppendImageCopyRegion>::ApiArgs args{};
    Closure<CaptureApi::zeCommandListAppendImageCopyRegion> closure(args, storage);
    auto params = GraphDumpHelper::extractParameters<CaptureApi::zeCommandListAppendImageCopyRegion>(closure, storage);

    EXPECT_TRUE(hasParam(params, "hCommandList"));
    EXPECT_FALSE(hasParam(params, "pSrcRegion"));
    EXPECT_FALSE(hasParam(params, "pDstRegion"));
}

TEST_F(ExtractParametersTest, GivenNoOptionalOffsetsParameterWhenExtractParametersIsCalledThenOffsetsEntryIsPresentAsNullptr) {
    Closure<CaptureApi::zeCommandListAppendQueryKernelTimestamps>::ApiArgs args{};
    Closure<CaptureApi::zeCommandListAppendQueryKernelTimestamps> closure(args, storage);
    auto params = GraphDumpHelper::extractParameters<CaptureApi::zeCommandListAppendQueryKernelTimestamps>(closure, storage);

    EXPECT_TRUE(hasParam(params, "hCommandList"));
    EXPECT_EQ(getParamValue(params, "pOffsets"), "nullptr");
}

TEST_F(ExtractParametersTest, GivenLaunchKernelWithParametersWhenNoExtensionsProvidedThenReportsNullptr) {
    Closure<CaptureApi::zeCommandListAppendLaunchKernelWithParameters>::ApiArgs args{nullptr};
    args.numWaitEvents = 1;
    args.phWaitEvents = dummyEvents;
    args.hSignalEvent = dummyEvents[0];
    args.kernelHandle = kernel->toHandle();
    args.pGroupCounts = &dummyLaunchArgs;

    Closure<CaptureApi::zeCommandListAppendLaunchKernelWithParameters> closure(args, storage);
    auto params = GraphDumpHelper::extractParameters<CaptureApi::zeCommandListAppendLaunchKernelWithParameters>(closure, storage);

    EXPECT_EQ(getParamValue(params, "pNext"), "nullptr");
}

TEST_F(ExtractParametersTest, GivenLaunchKernelWithParametersWhenCooperativeExtensionProvidedThenExtractsCooperativeDetails) {
    ze_command_list_append_launch_kernel_param_cooperative_desc_t cooperativeDesc = {
        ZE_STRUCTURE_TYPE_COMMAND_LIST_APPEND_PARAM_COOPERATIVE_DESC, nullptr, static_cast<ze_bool_t>(true)};

    Closure<CaptureApi::zeCommandListAppendLaunchKernelWithParameters>::ApiArgs args{nullptr};
    args.numWaitEvents = 1;
    args.phWaitEvents = dummyEvents;
    args.hSignalEvent = dummyEvents[0];
    args.kernelHandle = kernel->toHandle();
    args.pGroupCounts = &dummyLaunchArgs;
    args.pNext = &cooperativeDesc;

    Closure<CaptureApi::zeCommandListAppendLaunchKernelWithParameters> closure(args, storage);
    auto params = GraphDumpHelper::extractParameters<CaptureApi::zeCommandListAppendLaunchKernelWithParameters>(closure, storage);

    const auto expectedPointer = GraphDumpHelper::formatPointer(&cooperativeDesc);
    const auto expectedStype = GraphDumpHelper::formatStructureType(ZE_STRUCTURE_TYPE_COMMAND_LIST_APPEND_PARAM_COOPERATIVE_DESC);

    EXPECT_EQ(getParamValue(params, "pNext"), expectedPointer);
    EXPECT_EQ(getParamValue(params, "cooperative.stype"), expectedStype);
    EXPECT_EQ(getParamValue(params, "cooperative.isCooperative"), "true");
}

TEST_F(ExtractParametersTest, GivenLaunchKernelWithParametersWithKernelInstructionGraphNodeWhenExtractParametersThenKernelGroupOfNodeIsReported) {
    Mock<KernelImp> otherKernel(this->device->getNEODevice()->getGmmHelper());
    otherKernel.setModule(module.get());
    ze_kernel_handle_t kernelGroup[2] = {otherKernel.toHandle(), kernel->toHandle()};
    ze_mutable_kernel_data_exp_desc_t kernelDataDesc = {ZE_STRUCTURE_TYPE_MUTABLE_KERNEL_DATA_EXP_DESC};
    kernelDataDesc.numKernels = 2u;
    kernelDataDesc.phKernelGroup = kernelGroup;
    ze_graph_node_handle_t nodeHandle = nullptr;
    ze_graph_node_exp_desc_t graphNodeDesc = {ZE_STRUCTURE_TYPE_GRAPH_NODE_EXP_DESC};
    graphNodeDesc.pNext = &kernelDataDesc;
    graphNodeDesc.flags = ZE_MUTABLE_GRAPH_NODE_EXP_FLAG_KERNEL_INSTRUCTION;
    graphNodeDesc.phNodeHandle = &nodeHandle;
    ClosureExternalStorage nodeStorage;
    nodeStorage.graphNodeCreationEnabled = true;

    Closure<CaptureApi::zeCommandListAppendLaunchKernelWithParameters>::ApiArgs args{nullptr};
    args.kernelHandle = kernel->toHandle();
    args.pGroupCounts = &dummyLaunchArgs;
    args.pNext = &graphNodeDesc;

    Closure<CaptureApi::zeCommandListAppendLaunchKernelWithParameters> closure(args, nodeStorage);
    ASSERT_EQ(ZE_RESULT_SUCCESS, nodeStorage.lastResult);
    auto params = GraphDumpHelper::extractParameters<CaptureApi::zeCommandListAppendLaunchKernelWithParameters>(closure, nodeStorage);

    EXPECT_EQ("2", getParamValue(params, "graphNode.phNodeHandle.numKernels"));
    EXPECT_EQ(GraphDumpHelper::formatPointer(kernel->toHandle()), getParamValue(params, "graphNode.phNodeHandle.kernelGroup[0]"));
    EXPECT_EQ(GraphDumpHelper::formatPointer(otherKernel.toHandle()), getParamValue(params, "graphNode.phNodeHandle.kernelGroup[1]"));
    EXPECT_FALSE(hasParam(params, "graphNode.phNodeHandle.kernelGroup[2]"));
}

TEST_F(ExtractParametersTest, GivenLaunchKernelWithArgumentsWhenExtractParametersThenReportsBasicFields) {
    ze_group_size_t groupSizes{dummyLaunchArgs.groupCountX, dummyLaunchArgs.groupCountY, dummyLaunchArgs.groupCountZ};
    int firstArgument = 0;
    int secondArgument = 0;
    void *argumentPointers[2] = {&firstArgument, &secondArgument};

    Closure<CaptureApi::zeCommandListAppendLaunchKernelWithArguments>::ApiArgs args{
        .hCommandList = nullptr,
        .kernelHandle = kernel->toHandle(),
        .groupCounts = dummyLaunchArgs,
        .groupSizes = groupSizes,
        .pArguments = argumentPointers,
        .pNext = nullptr,
        .hSignalEvent = dummyEvents[0],
        .numWaitEvents = 1U,
        .phWaitEvents = dummyEvents};

    Closure<CaptureApi::zeCommandListAppendLaunchKernelWithArguments> closure(args, storage);
    auto params = GraphDumpHelper::extractParameters<CaptureApi::zeCommandListAppendLaunchKernelWithArguments>(closure, storage);

    EXPECT_EQ(getParamValue(params, "groupCounts"), "1x1x1");
    EXPECT_EQ(getParamValue(params, "groupSizes"), "1x1x1");
    EXPECT_EQ(getParamValue(params, "pArguments"), GraphDumpHelper::formatPointer(static_cast<const void *>(argumentPointers)));
    EXPECT_EQ(getParamValue(params, "pNext"), "nullptr");
}

TEST_F(ExtractParametersTest, GivenLaunchKernelWithArgumentsWhenCooperativeExtensionProvidedThenExtractsCooperativeDetails) {
    ze_command_list_append_launch_kernel_param_cooperative_desc_t cooperativeDesc = {
        ZE_STRUCTURE_TYPE_COMMAND_LIST_APPEND_PARAM_COOPERATIVE_DESC, nullptr, static_cast<ze_bool_t>(true)};

    ze_group_size_t groupSizes{dummyLaunchArgs.groupCountX, dummyLaunchArgs.groupCountY, dummyLaunchArgs.groupCountZ};
    Closure<CaptureApi::zeCommandListAppendLaunchKernelWithArguments>::ApiArgs args{
        .hCommandList = nullptr,
        .kernelHandle = kernel->toHandle(),
        .groupCounts = dummyLaunchArgs,
        .groupSizes = groupSizes,
        .pArguments = nullptr,
        .pNext = &cooperativeDesc,
        .hSignalEvent = dummyEvents[0],
        .numWaitEvents = 1U,
        .phWaitEvents = dummyEvents};

    Closure<CaptureApi::zeCommandListAppendLaunchKernelWithArguments> closure(args, storage);
    auto params = GraphDumpHelper::extractParameters<CaptureApi::zeCommandListAppendLaunchKernelWithArguments>(closure, storage);

    const auto expectedPointer = GraphDumpHelper::formatPointer(&cooperativeDesc);
    const auto expectedStype = GraphDumpHelper::formatStructureType(ZE_STRUCTURE_TYPE_COMMAND_LIST_APPEND_PARAM_COOPERATIVE_DESC);
    EXPECT_EQ(getParamValue(params, "pNext"), expectedPointer);
    EXPECT_EQ(getParamValue(params, "cooperative.stype"), expectedStype);
    EXPECT_EQ(getParamValue(params, "cooperative.isCooperative"), "true");
    EXPECT_EQ(getParamValue(params, "pArguments"), "nullptr");
}

TEST_F(ExtractParametersTest, GivenMemoryCopyWithParametersWhenNoExtensionsProvidedThenReportsNullptr) {
    Closure<CaptureApi::zeCommandListAppendMemoryCopyWithParameters>::ApiArgs args{nullptr};
    args.numWaitEvents = 1;
    args.phWaitEvents = dummyEvents;
    args.hSignalEvent = dummyEvents[0];

    expectAllApiArgsPresent<CaptureApi::zeCommandListAppendMemoryCopyWithParameters>(args);
}

TEST_F(ExtractParametersTest, GivenMemoryFillWithParametersWhenNoExtensionsProvidedThenReportsNullptr) {
    Closure<CaptureApi::zeCommandListAppendMemoryFillWithParameters>::ApiArgs args{nullptr};
    args.numWaitEvents = 1;
    args.phWaitEvents = dummyEvents;
    args.hSignalEvent = dummyEvents[0];

    expectAllApiArgsPresent<CaptureApi::zeCommandListAppendMemoryFillWithParameters>(args);
}

TEST_F(ExtractParametersTest, GivenSignalEventWithParametersWhenEventFlagsExpExtensionProvidedThenExtractsFlagsDetails) {
    MockEvent event;
    ze_event_exp_flags_desc_t eventFlagsDesc = {
        ZE_STRUCTURE_TYPE_EVENT_EXP_FLAGS_DESC, nullptr, ZE_EVENT_EXP_FLAG_APPEND_GRAPH_EXTERNAL};

    Closure<CaptureApi::zeCommandListAppendSignalEventWithParameters>::ApiArgs args{nullptr};
    args.hEvent = event.toHandle();
    args.pNext = &eventFlagsDesc;

    Closure<CaptureApi::zeCommandListAppendSignalEventWithParameters> closure(args, storage);
    auto params = GraphDumpHelper::extractParameters<CaptureApi::zeCommandListAppendSignalEventWithParameters>(closure, storage);

    const auto expectedPointer = GraphDumpHelper::formatPointer(closure.apiArgs.pNext);
    const auto expectedStype = GraphDumpHelper::formatStructureExtType(ZE_STRUCTURE_TYPE_EVENT_EXP_FLAGS_DESC);

    EXPECT_EQ(getParamValue(params, "pNext"), expectedPointer);
    EXPECT_EQ(getParamValue(params, "eventFlagsExp.stype"), expectedStype);
    EXPECT_EQ(getParamValue(params, "eventFlagsExp.flags"), GraphDumpHelper::formatFlags(ZE_EVENT_EXP_FLAG_APPEND_GRAPH_EXTERNAL));
}

TEST_F(ExtractParametersTest, GivenSignalEventWithParametersWhenEventFlagsCoreExtensionProvidedThenExtractsFlagsDetails) {
    MockEvent event;
    ze_event_ext_flags_desc_t eventFlagsDesc = {
        ZE_STRUCTURE_TYPE_EVENT_EXT_FLAGS_DESC, nullptr, ZE_EVENT_EXT_FLAG_APPEND_GRAPH_EXTERNAL};

    Closure<CaptureApi::zeCommandListAppendSignalEventWithParameters>::ApiArgs args{nullptr};
    args.hEvent = event.toHandle();
    args.pNext = &eventFlagsDesc;

    Closure<CaptureApi::zeCommandListAppendSignalEventWithParameters> closure(args, storage);
    auto params = GraphDumpHelper::extractParameters<CaptureApi::zeCommandListAppendSignalEventWithParameters>(closure, storage);

    const auto expectedPointer = GraphDumpHelper::formatPointer(closure.apiArgs.pNext);
    const auto expectedStype = GraphDumpHelper::formatStructureType(ZE_STRUCTURE_TYPE_EVENT_EXT_FLAGS_DESC);

    EXPECT_EQ(getParamValue(params, "pNext"), expectedPointer);
    EXPECT_EQ(getParamValue(params, "eventFlagsExt.stype"), expectedStype);
    EXPECT_EQ(getParamValue(params, "eventFlagsExt.flags"), GraphDumpHelper::formatFlags(ZE_EVENT_EXT_FLAG_APPEND_GRAPH_EXTERNAL));
}

TEST_F(ExtractParametersTest, GivenWaitEventsWithParametersWhenEventFlagsExpExtensionProvidedThenExtractsFlagsDetails) {
    ze_event_exp_flags_desc_t eventFlagsDesc = {
        ZE_STRUCTURE_TYPE_EVENT_EXP_FLAGS_DESC, nullptr, ZE_EVENT_EXP_FLAG_APPEND_GRAPH_EXTERNAL};

    Closure<CaptureApi::zeCommandListAppendWaitOnEventsWithParameters>::ApiArgs args{nullptr};
    args.numEvents = 1;
    args.phEvents = dummyEvents;
    args.pNext = &eventFlagsDesc;

    Closure<CaptureApi::zeCommandListAppendWaitOnEventsWithParameters> closure(args, storage);
    auto params = GraphDumpHelper::extractParameters<CaptureApi::zeCommandListAppendWaitOnEventsWithParameters>(closure, storage);

    const auto expectedPointer = GraphDumpHelper::formatPointer(closure.apiArgs.pNext);
    const auto expectedStype = GraphDumpHelper::formatStructureExtType(ZE_STRUCTURE_TYPE_EVENT_EXP_FLAGS_DESC);

    EXPECT_EQ(getParamValue(params, "pNext"), expectedPointer);
    EXPECT_EQ(getParamValue(params, "eventFlagsExp.stype"), expectedStype);
    EXPECT_EQ(getParamValue(params, "eventFlagsExp.flags"), GraphDumpHelper::formatFlags(ZE_EVENT_EXP_FLAG_APPEND_GRAPH_EXTERNAL));
}

TEST_F(ExtractParametersTest, GivenWaitEventsWithParametersWhenEventFlagsCoreExtensionProvidedThenExtractsFlagsDetails) {
    ze_event_ext_flags_desc_t eventFlagsDesc = {
        ZE_STRUCTURE_TYPE_EVENT_EXT_FLAGS_DESC, nullptr, ZE_EVENT_EXT_FLAG_APPEND_GRAPH_EXTERNAL};

    Closure<CaptureApi::zeCommandListAppendWaitOnEventsWithParameters>::ApiArgs args{nullptr};
    args.numEvents = 1;
    args.phEvents = dummyEvents;
    args.pNext = &eventFlagsDesc;

    Closure<CaptureApi::zeCommandListAppendWaitOnEventsWithParameters> closure(args, storage);
    auto params = GraphDumpHelper::extractParameters<CaptureApi::zeCommandListAppendWaitOnEventsWithParameters>(closure, storage);

    const auto expectedPointer = GraphDumpHelper::formatPointer(closure.apiArgs.pNext);
    const auto expectedStype = GraphDumpHelper::formatStructureType(ZE_STRUCTURE_TYPE_EVENT_EXT_FLAGS_DESC);

    EXPECT_EQ(getParamValue(params, "pNext"), expectedPointer);
    EXPECT_EQ(getParamValue(params, "eventFlagsExt.stype"), expectedStype);
    EXPECT_EQ(getParamValue(params, "eventFlagsExt.flags"), GraphDumpHelper::formatFlags(ZE_EVENT_EXT_FLAG_APPEND_GRAPH_EXTERNAL));
}

class ExtractKernelParametersTestFixture : public ModuleImmutableDataFixture, public ExtractParametersTestFixture {
  public:
    void setUp() {
        ModuleImmutableDataFixture::setUp();
        ExtractParametersTestFixture::setUp();

        uint32_t perHwThreadPrivateMemorySizeRequested = 0u;
        mockKernelImmData = std::make_unique<MockImmutableData>(perHwThreadPrivateMemorySizeRequested);
        mockKernelImmData->mockKernelInfo->kernelDescriptor.kernelMetadata.kernelName = kernelName;
        createModuleFromMockBinary(perHwThreadPrivateMemorySizeRequested, false, mockKernelImmData.get());
        auto pModule = ModuleImmutableDataFixture::module.get();
        mockKernel = std::make_unique<ModuleImmutableDataFixture::MockKernel>(pModule);
    }

    void tearDown() {
        mockKernel.reset(nullptr);
        mockKernelImmData.reset(nullptr);
        ModuleImmutableDataFixture::tearDown();
        ExtractParametersTestFixture::tearDown();
    }

    ze_kernel_handle_t kernelHandle;
    std::unique_ptr<MockImmutableData> mockKernelImmData;
    std::unique_ptr<MockKernel> mockKernel;
};

using ExtractKernelParametersTest = Test<ExtractKernelParametersTestFixture>;

TEST_F(ExtractKernelParametersTest, GivenKernelArgWhenExtractParametersIsCalledThenKernelArgIsPresent) {
    constexpr ConstStringRef argType = "uint32_t";
    constexpr ConstStringRef argName = "exampleVar";

    mockKernelImmData->resizeExplicitArgs(1);
    ArgTypeMetadataExtended metadata;
    metadata.type = argType.data();
    metadata.argName = argName.data();
    mockKernelImmData->mockKernelDescriptor->explicitArgsExtendedMetadata.push_back(metadata);
    createKernel(mockKernel.get());

    Closure<CaptureApi::zeCommandListAppendLaunchKernel>::ApiArgs args{};
    args.numWaitEvents = 1;
    args.phWaitEvents = dummyEvents;
    args.hSignalEvent = dummyEvents[0];
    args.kernelHandle = mockKernel->toHandle();
    args.launchKernelArgs = &dummyLaunchArgs;

    Closure<CaptureApi::zeCommandListAppendLaunchKernel> closure(args, storage);
    auto params = GraphDumpHelper::extractParameters<CaptureApi::zeCommandListAppendLaunchKernel>(closure, storage);

    const std::string expectedKernelArgParam = "arg[0]";
    const std::string expectedKernelArgDetails = argType.str() + " " + argName.str();
    EXPECT_TRUE(hasParam(params, expectedKernelArgParam));
    EXPECT_EQ(getParamValue(params, expectedKernelArgParam), expectedKernelArgDetails);
}

TEST_F(ExtractKernelParametersTest, GivenKernelNameWhenExtractParametersIsCalledThenKernelNameIsPresent) {
    createKernel(mockKernel.get());

    Closure<CaptureApi::zeCommandListAppendLaunchKernel>::ApiArgs args{};
    args.numWaitEvents = 1;
    args.phWaitEvents = dummyEvents;
    args.hSignalEvent = dummyEvents[0];
    args.kernelHandle = mockKernel->toHandle();
    args.launchKernelArgs = &dummyLaunchArgs;

    Closure<CaptureApi::zeCommandListAppendLaunchKernel> closure(args, storage);
    auto params = GraphDumpHelper::extractParameters<CaptureApi::zeCommandListAppendLaunchKernel>(closure, storage);

    EXPECT_TRUE(hasParam(params, "kernelName"));
    EXPECT_EQ(getParamValue(params, "kernelName"), kernelName);
}

using GraphDumpApiTest = GraphDotExporterFileTest;
TEST_F(GraphDumpApiTest, GivenNullGraphHandleWhenZeGraphDumpContentsExpIsCalledThenReturnsInvalidArgument) {
    auto result = L0::zeGraphDumpContentsExp(nullptr, testFilePath.c_str(), nullptr);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, result);
}

TEST_F(GraphDumpApiTest, GivenNullFilePathWhenZeGraphDumpContentsExpIsCalledThenReturnsInvalidArgument) {
    Graph testGraph{&ctx, {.preallocated = true}};
    ze_graph_handle_t graphHandle = testGraph.toHandle();

    auto result = L0::zeGraphDumpContentsExp(graphHandle, nullptr, nullptr);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, result);
}

TEST_F(GraphDumpApiTest, GivenUnsupportedExtensionTypeWhenZeGraphDumpContentsExpIsCalledThenReturnsUnsupportedFeature) {
    Graph testGraph{&ctx, {.preallocated = true}};
    ze_graph_handle_t graphHandle = testGraph.toHandle();

    ze_base_desc_t unsupportedDesc = {ZE_STRUCTURE_TYPE_FORCE_UINT32};
    auto result = L0::zeGraphDumpContentsExp(graphHandle, testFilePath.c_str(), &unsupportedDesc);

    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, result);
}

TEST_F(GraphDumpApiTest, GivenValidParametersWithNullpNextWhenZeGraphDumpContentsExpIsCalledThenUsesDetailedStyleByDefault) {
    Graph testGraph{&ctx, {.preallocated = true}};
    Mock<Event> event;
    auto eventHandle = event.toHandle();
    Mock<CommandList> cmdlist;
    auto cmdlistHandle = cmdlist.toHandle();
    cmdlist.cmdListType = L0::CommandList::CommandListType::typeImmediate;
    cmdlist.device = this->device;
    testGraph.startCapturingFrom(cmdlist, false);
    testGraph.capture<CaptureApi::zeCommandListAppendBarrier>(cmdlistHandle, eventHandle, 0U, nullptr);
    testGraph.stopCapturing();

    setupSuccessfulWrite(testGraph);

    ze_graph_handle_t graphHandle = testGraph.toHandle();
    auto result = L0::zeGraphDumpContentsExp(graphHandle, testFilePath.c_str(), nullptr);

    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(mockFopenCalledBefore + 1, NEO::IoFunctions::mockFopenCalled);
    EXPECT_EQ(mockFwriteCalledBefore + 1, NEO::IoFunctions::mockFwriteCalled);
    EXPECT_EQ(mockFcloseCalledBefore + 1, NEO::IoFunctions::mockFcloseCalled);

    std::string writtenContent(buffer.get());
    EXPECT_NE(writtenContent.find("node [shape=box, style=filled]"), std::string::npos);
}

TEST_F(GraphDumpApiTest, GivenSimpleStyleExpExtensionWhenZeGraphDumpContentsExpIsCalledThenUsesSimpleStyle) {
    Graph testGraph{&ctx, {.preallocated = true}};
    Mock<Event> event;
    auto eventHandle = event.toHandle();
    Mock<CommandList> cmdlist;
    auto cmdlistHandle = cmdlist.toHandle();
    cmdlist.cmdListType = L0::CommandList::CommandListType::typeImmediate;
    cmdlist.device = this->device;

    testGraph.startCapturingFrom(cmdlist, false);
    testGraph.capture<CaptureApi::zeCommandListAppendBarrier>(cmdlistHandle, eventHandle, 0U, nullptr);
    testGraph.stopCapturing();

    setupSuccessfulWrite(testGraph, GraphExportStyle::simple, GraphExportEventNodes::hideInternal);

    ze_record_replay_graph_exp_dump_desc_t dumpDesc = {};
    dumpDesc.stype = ZE_STRUCTURE_TYPE_RECORD_REPLAY_GRAPH_EXP_DUMP_DESC;
    dumpDesc.pNext = nullptr;
    dumpDesc.mode = ZE_RECORD_REPLAY_GRAPH_EXP_DUMP_MODE_SIMPLE;

    ze_graph_handle_t graphHandle = testGraph.toHandle();
    auto result = L0::zeGraphDumpContentsExp(graphHandle, testFilePath.c_str(), &dumpDesc);

    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(mockFopenCalledBefore + 1, NEO::IoFunctions::mockFopenCalled);
    EXPECT_EQ(mockFwriteCalledBefore + 1, NEO::IoFunctions::mockFwriteCalled);
    EXPECT_EQ(mockFcloseCalledBefore + 1, NEO::IoFunctions::mockFcloseCalled);

    std::string writtenContent(buffer.get());
    EXPECT_NE(writtenContent.find("node [style=filled]"), std::string::npos);
}

TEST_F(GraphDumpApiTest, GivenDetailedStyleExpExtensionWhenZeGraphDumpContentsExpIsCalledThenUsesDetailedStyle) {
    Graph testGraph{&ctx, {.preallocated = true}};
    Mock<Event> event;
    auto eventHandle = event.toHandle();
    Mock<CommandList> cmdlist;
    auto cmdlistHandle = cmdlist.toHandle();
    cmdlist.cmdListType = L0::CommandList::CommandListType::typeImmediate;
    cmdlist.device = this->device;

    testGraph.startCapturingFrom(cmdlist, false);
    testGraph.capture<CaptureApi::zeCommandListAppendBarrier>(cmdlistHandle, eventHandle, 0U, nullptr);
    testGraph.stopCapturing();

    setupSuccessfulWrite(testGraph);

    ze_record_replay_graph_exp_dump_desc_t dumpDesc = {};
    dumpDesc.stype = ZE_STRUCTURE_TYPE_RECORD_REPLAY_GRAPH_EXP_DUMP_DESC;
    dumpDesc.pNext = nullptr;
    dumpDesc.mode = ZE_RECORD_REPLAY_GRAPH_EXP_DUMP_MODE_DETAILED;

    ze_graph_handle_t graphHandle = testGraph.toHandle();
    auto result = L0::zeGraphDumpContentsExp(graphHandle, testFilePath.c_str(), &dumpDesc);

    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    std::string writtenContent(buffer.get());
    EXPECT_NE(writtenContent.find("node [shape=box, style=filled]"), std::string::npos);
}

TEST_F(GraphDumpApiTest, GivenDetailedStyleWithEventNodesExpExtensionWhenZeGraphDumpContentsExpIsCalledThenDumpsInternalEventOperations) {
    ForkJoinEventNodesScenario scenario{&ctx, this->device};
    scenario.capture();
    ASSERT_NE(scenario.subGraph, nullptr);

    setupSuccessfulWrite(scenario.testGraph, GraphExportStyle::detailed, GraphExportEventNodes::show);

    ze_record_replay_graph_exp_dump_desc_t dumpDesc = {};
    dumpDesc.stype = ZE_STRUCTURE_TYPE_RECORD_REPLAY_GRAPH_EXP_DUMP_DESC;
    dumpDesc.pNext = nullptr;
    dumpDesc.mode = ZE_RECORD_REPLAY_GRAPH_EXP_DUMP_MODE_DETAILED_WITH_EVENT_NODES;

    auto result = L0::zeGraphDumpContentsExp(scenario.testGraph.toHandle(), testFilePath.c_str(), &dumpDesc);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    std::string writtenContent(buffer.get());
    EXPECT_NE(writtenContent.find("node [shape=box, style=filled]"), std::string::npos);
    EXPECT_NE(writtenContent.find("zeCommandListAppendSignalEvent"), std::string::npos);
}

TEST_F(GraphDumpApiTest, GivenSimpleStyleWithEventNodesExpExtensionWhenZeGraphDumpContentsExpIsCalledThenDumpsInternalEventOperations) {
    ForkJoinEventNodesScenario scenario{&ctx, this->device};
    scenario.capture();
    ASSERT_NE(scenario.subGraph, nullptr);

    setupSuccessfulWrite(scenario.testGraph, GraphExportStyle::simple, GraphExportEventNodes::show);

    ze_record_replay_graph_exp_dump_desc_t dumpDesc = {};
    dumpDesc.stype = ZE_STRUCTURE_TYPE_RECORD_REPLAY_GRAPH_EXP_DUMP_DESC;
    dumpDesc.pNext = nullptr;
    dumpDesc.mode = ZE_RECORD_REPLAY_GRAPH_EXP_DUMP_MODE_SIMPLE_WITH_EVENT_NODES;

    auto result = L0::zeGraphDumpContentsExp(scenario.testGraph.toHandle(), testFilePath.c_str(), &dumpDesc);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    std::string writtenContent(buffer.get());
    EXPECT_NE(writtenContent.find("node [style=filled]"), std::string::npos);
    EXPECT_NE(writtenContent.find("zeCommandListAppendSignalEvent"), std::string::npos);
}

TEST_F(GraphDumpApiTest, GivenDefaultModeWhenZeGraphDumpContentsExpIsCalledThenInternalEventOperationsAreNotDumped) {
    ForkJoinEventNodesScenario scenario{&ctx, this->device};
    scenario.capture();
    ASSERT_NE(scenario.subGraph, nullptr);

    setupSuccessfulWrite(scenario.testGraph);

    auto result = L0::zeGraphDumpContentsExp(scenario.testGraph.toHandle(), testFilePath.c_str(), nullptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    std::string writtenContent(buffer.get());
    EXPECT_EQ(writtenContent.find("zeCommandListAppendSignalEvent"), std::string::npos);
    EXPECT_EQ(writtenContent.find("zeCommandListAppendWaitOnEvents"), std::string::npos);
}

TEST_F(GraphDumpApiTest, GivenInvalidStyleExpExtensionWhenZeGraphDumpContentsExpIsCalledThenReturnsInvalidArgument) {
    Graph testGraph{&ctx, {.preallocated = true}};
    Mock<Event> event;
    auto eventHandle = event.toHandle();
    Mock<CommandList> cmdlist;
    auto cmdlistHandle = cmdlist.toHandle();
    cmdlist.cmdListType = L0::CommandList::CommandListType::typeImmediate;
    cmdlist.device = this->device;

    testGraph.startCapturingFrom(cmdlist, false);
    testGraph.capture<CaptureApi::zeCommandListAppendBarrier>(cmdlistHandle, eventHandle, 0U, nullptr);
    testGraph.stopCapturing();

    setupSuccessfulWrite(testGraph);

    ze_record_replay_graph_exp_dump_desc_t dumpDesc = {};
    dumpDesc.stype = ZE_STRUCTURE_TYPE_RECORD_REPLAY_GRAPH_EXP_DUMP_DESC;
    dumpDesc.pNext = nullptr;
    dumpDesc.mode = ZE_RECORD_REPLAY_GRAPH_EXP_DUMP_MODE_FORCE_UINT32;

    ze_graph_handle_t graphHandle = testGraph.toHandle();
    auto result = L0::zeGraphDumpContentsExp(graphHandle, testFilePath.c_str(), &dumpDesc);

    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, result);
}

TEST_F(GraphDumpApiTest, GivenSimpleStyleExtensionWhenZeGraphDumpContentsExtIsCalledThenUsesSimpleStyle) {
    Graph testGraph{&ctx, {.preallocated = true}};
    Mock<Event> event;
    auto eventHandle = event.toHandle();
    Mock<CommandList> cmdlist;
    auto cmdlistHandle = cmdlist.toHandle();
    cmdlist.cmdListType = L0::CommandList::CommandListType::typeImmediate;
    cmdlist.device = this->device;

    testGraph.startCapturingFrom(cmdlist, false);
    testGraph.capture<CaptureApi::zeCommandListAppendBarrier>(cmdlistHandle, eventHandle, 0U, nullptr);
    testGraph.stopCapturing();

    setupSuccessfulWrite(testGraph, GraphExportStyle::simple, GraphExportEventNodes::hideInternal);

    ze_record_replay_graph_ext_dump_desc_t dumpDesc = {};
    dumpDesc.stype = ZE_STRUCTURE_TYPE_RECORD_REPLAY_GRAPH_EXT_DUMP_DESC;
    dumpDesc.pNext = nullptr;
    dumpDesc.mode = ZE_RECORD_REPLAY_GRAPH_EXT_DUMP_MODE_SIMPLE;

    ze_graph_handle_t graphHandle = testGraph.toHandle();
    auto result = L0::zeGraphDumpContentsExt(graphHandle, testFilePath.c_str(), &dumpDesc);

    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(mockFopenCalledBefore + 1, NEO::IoFunctions::mockFopenCalled);
    EXPECT_EQ(mockFwriteCalledBefore + 1, NEO::IoFunctions::mockFwriteCalled);
    EXPECT_EQ(mockFcloseCalledBefore + 1, NEO::IoFunctions::mockFcloseCalled);

    std::string writtenContent(buffer.get());
    EXPECT_NE(writtenContent.find("node [style=filled]"), std::string::npos);
}

TEST_F(GraphDumpApiTest, GivenDetailedStyleExtensionWhenZeGraphDumpContentsExtIsCalledThenUsesDetailedStyle) {
    Graph testGraph{&ctx, {.preallocated = true}};
    Mock<Event> event;
    auto eventHandle = event.toHandle();
    Mock<CommandList> cmdlist;
    auto cmdlistHandle = cmdlist.toHandle();
    cmdlist.cmdListType = L0::CommandList::CommandListType::typeImmediate;
    cmdlist.device = this->device;

    testGraph.startCapturingFrom(cmdlist, false);
    testGraph.capture<CaptureApi::zeCommandListAppendBarrier>(cmdlistHandle, eventHandle, 0U, nullptr);
    testGraph.stopCapturing();

    setupSuccessfulWrite(testGraph);

    ze_record_replay_graph_ext_dump_desc_t dumpDesc = {};
    dumpDesc.stype = ZE_STRUCTURE_TYPE_RECORD_REPLAY_GRAPH_EXT_DUMP_DESC;
    dumpDesc.pNext = nullptr;
    dumpDesc.mode = ZE_RECORD_REPLAY_GRAPH_EXT_DUMP_MODE_DETAILED;

    ze_graph_handle_t graphHandle = testGraph.toHandle();
    auto result = L0::zeGraphDumpContentsExt(graphHandle, testFilePath.c_str(), &dumpDesc);

    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    std::string writtenContent(buffer.get());
    EXPECT_NE(writtenContent.find("node [shape=box, style=filled]"), std::string::npos);
}

TEST_F(GraphDumpApiTest, GivenDetailedStyleWithEventNodesExtensionWhenZeGraphDumpContentsExtIsCalledThenDumpsInternalEventOperations) {
    ForkJoinEventNodesScenario scenario{&ctx, this->device};
    scenario.capture();
    ASSERT_NE(scenario.subGraph, nullptr);

    setupSuccessfulWrite(scenario.testGraph, GraphExportStyle::detailed, GraphExportEventNodes::show);

    ze_record_replay_graph_ext_dump_desc_t dumpDesc = {};
    dumpDesc.stype = ZE_STRUCTURE_TYPE_RECORD_REPLAY_GRAPH_EXT_DUMP_DESC;
    dumpDesc.pNext = nullptr;
    dumpDesc.mode = ZE_RECORD_REPLAY_GRAPH_EXT_DUMP_MODE_DETAILED_WITH_EVENT_NODES;

    auto result = L0::zeGraphDumpContentsExt(scenario.testGraph.toHandle(), testFilePath.c_str(), &dumpDesc);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    std::string writtenContent(buffer.get());
    EXPECT_NE(writtenContent.find("node [shape=box, style=filled]"), std::string::npos);
    EXPECT_NE(writtenContent.find("zeCommandListAppendSignalEvent"), std::string::npos);
}

TEST_F(GraphDumpApiTest, GivenSimpleStyleWithEventNodesExtensionWhenZeGraphDumpContentsExtIsCalledThenDumpsInternalEventOperations) {
    ForkJoinEventNodesScenario scenario{&ctx, this->device};
    scenario.capture();
    ASSERT_NE(scenario.subGraph, nullptr);

    setupSuccessfulWrite(scenario.testGraph, GraphExportStyle::simple, GraphExportEventNodes::show);

    ze_record_replay_graph_ext_dump_desc_t dumpDesc = {};
    dumpDesc.stype = ZE_STRUCTURE_TYPE_RECORD_REPLAY_GRAPH_EXT_DUMP_DESC;
    dumpDesc.pNext = nullptr;
    dumpDesc.mode = ZE_RECORD_REPLAY_GRAPH_EXT_DUMP_MODE_SIMPLE_WITH_EVENT_NODES;

    auto result = L0::zeGraphDumpContentsExt(scenario.testGraph.toHandle(), testFilePath.c_str(), &dumpDesc);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    std::string writtenContent(buffer.get());
    EXPECT_NE(writtenContent.find("node [style=filled]"), std::string::npos);
    EXPECT_NE(writtenContent.find("zeCommandListAppendSignalEvent"), std::string::npos);
}

TEST_F(GraphDumpApiTest, GivenInvalidStyleExtensionWhenZeGraphDumpContentsExtIsCalledThenReturnsInvalidArgument) {
    Graph testGraph{&ctx, {.preallocated = true}};
    Mock<Event> event;
    auto eventHandle = event.toHandle();
    Mock<CommandList> cmdlist;
    auto cmdlistHandle = cmdlist.toHandle();
    cmdlist.cmdListType = L0::CommandList::CommandListType::typeImmediate;
    cmdlist.device = this->device;

    testGraph.startCapturingFrom(cmdlist, false);
    testGraph.capture<CaptureApi::zeCommandListAppendBarrier>(cmdlistHandle, eventHandle, 0U, nullptr);
    testGraph.stopCapturing();

    setupSuccessfulWrite(testGraph);

    ze_record_replay_graph_ext_dump_desc_t dumpDesc = {};
    dumpDesc.stype = ZE_STRUCTURE_TYPE_RECORD_REPLAY_GRAPH_EXT_DUMP_DESC;
    dumpDesc.pNext = nullptr;
    dumpDesc.mode = ZE_RECORD_REPLAY_GRAPH_EXT_DUMP_MODE_FORCE_UINT32;

    ze_graph_handle_t graphHandle = testGraph.toHandle();
    auto result = L0::zeGraphDumpContentsExt(graphHandle, testFilePath.c_str(), &dumpDesc);

    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, result);
}

} // namespace ult
} // namespace L0
