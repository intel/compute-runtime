/*
 * Copyright (C) 2025-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "level_zero/experimental/source/graph/graph.h"

#include "gtest/gtest.h"

namespace L0 {
namespace ult {

struct MockGraphNode : GraphNode {
    using GraphNode::appendedKernelEntryIndex;
    using GraphNode::currentKernelEntryIndex;
    using GraphNode::externalStorage;
    using GraphNode::getCurrentKernelEntry;
    using GraphNode::kernelEntries;
};

struct MockGraph : Graph {
    using Graph::captureTargetDesc;
    using Graph::executionTarget;
    using Graph::Graph;
    using Graph::graphNodes;
    using Graph::parentGraph;
    using Graph::recordedApiCommands;
    using Graph::recordedSignals;
    using Graph::segments;

    auto addGraphNode(std::unique_ptr<GraphNode> &&graphNode) -> void {
        this->recordedApiCommands.externalStorage.graphNode = std::move(graphNode);
        this->storeCreatedGraphNode();
    }
};

struct MockExecutableGraph : ExecutableGraph {
    using ExecutableGraph::commitUpdatedNodeCommandLists;
    using ExecutableGraph::ExecutableGraph;
    using ExecutableGraph::executionTarget;
    using ExecutableGraph::graphWideImmediateCountersCrossSyncs;
    using ExecutableGraph::graphWidePatchPreambleCrossSync;
    using ExecutableGraph::implicitSyncMutation;
    using ExecutableGraph::lastExecutionCsr;
    using ExecutableGraph::lastExecutionTaskCount;
    using ExecutableGraph::myCommandLists;
    using ExecutableGraph::myOrderedSegments;
    using ExecutableGraph::patchPreambleBarrierCounter;
    using ExecutableGraph::segmentsCrossSync;
    using ExecutableGraph::src;
    using ExecutableGraph::subGraphs;
    using ExecutableGraph::updatedNodeCommandLists;
    using ExecutableGraph::usePatchingPreamble;
    using ExecutableGraph::waitForLastExecution;
};

} // namespace ult
} // namespace L0
