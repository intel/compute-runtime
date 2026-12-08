/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/api/core/ze_graph_api_entrypoints.h"

#include "shared/source/debug_settings/debug_settings_manager.h"

#include "level_zero/api/core/ze_barrier_api_entrypoints.h"
#include "level_zero/api/core/ze_cmdlist_api_entrypoints.h"
#include "level_zero/core/source/cmdlist/cmdlist.h"
#include "level_zero/core/source/context/context.h"
#include "level_zero/core/source/device/device.h"
#include "level_zero/core/source/gfx_core_helpers/l0_gfx_core_helper.h"
#include "level_zero/driver_experimental/zex_graph.h"
#include "level_zero/experimental/source/graph/graph.h"
#include "level_zero/experimental/source/graph/graph_export.h"

namespace L0 {

namespace {

bool isMutableGraphSupported(L0::Context &ctx) {
    for (const auto &contextDevice : ctx.getDevices()) {
        auto device = L0::Device::fromHandle(contextDevice.second);
        auto capabilities = L0GfxCoreHelper::getRecordReplayGraphCapabilities(device->getNEODevice()->getRootDeviceEnvironment());
        if ((capabilities & ZE_RECORD_REPLAY_GRAPH_EXT_FLAG_MUTABLE_GRAPH) == 0) {
            return false;
        }
    }
    return true;
}

ze_result_t obtainGraphCreationParamsFromExtensions(const void *pNext, L0::Context *ctx, GraphCreationParams &creationParams) {
    if (nullptr == pNext) {
        return ZE_RESULT_SUCCESS;
    }

    auto extension = reinterpret_cast<const ze_base_desc_t *>(pNext);
    if (ZE_STRUCTURE_TYPE_MUTABLE_GRAPH_EXP_DESC == extension->stype) {
        if (false == isMutableGraphSupported(*ctx)) {
            return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
        }
        creationParams.mutableGraph = true;
        const auto mutableGraphDesc = reinterpret_cast<const ze_mutable_graph_exp_desc_t *>(pNext);
        creationParams.launchKernelImplicitNodes = 0u != (mutableGraphDesc->flags & ZE_MUTABLE_GRAPH_EXP_FLAG_LAUNCH_KERNEL_IMPLICIT_NODE);
    } else {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    return ZE_RESULT_SUCCESS;
}

} // namespace

ze_result_t ZE_APICALL zeGraphCreateExt(ze_context_handle_t hContext, const void *pNext, ze_graph_handle_t *phGraph) {
    auto ctx = L0::Context::fromHandle(hContext);
    if (nullptr == ctx) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    if (nullptr == phGraph) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    GraphCreationParams creationParams{.preallocated = true};
    if (auto ret = obtainGraphCreationParamsFromExtensions(pNext, ctx, creationParams); ZE_RESULT_SUCCESS != ret) {
        return ret;
    }

    *phGraph = new Graph(ctx, creationParams);

    return ZE_RESULT_SUCCESS;
}

ze_result_t ZE_APICALL zeCommandListBeginGraphCaptureExt(ze_command_list_handle_t hCommandList, const void *pNext) {
    auto cmdList = L0::CommandList::fromHandle(hCommandList);
    if (nullptr == cmdList) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    if (cmdList->isCapturingGraph() || !cmdList->isImmediateType() || cmdList->isInSynchronousMode()) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    ze_context_handle_t hCtx = nullptr;
    cmdList->getContextHandle(&hCtx);
    auto ctx = L0::Context::fromHandle(hCtx);

    GraphCreationParams creationParams{};
    if (auto ret = obtainGraphCreationParamsFromExtensions(pNext, ctx, creationParams); ZE_RESULT_SUCCESS != ret) {
        return ret;
    }

    auto graph = new Graph(ctx, creationParams);
    cmdList->setGraphCaptureTarget(graph);
    graph->startCapturingFrom(*cmdList, false);

    return ZE_RESULT_SUCCESS;
}

ze_result_t ZE_APICALL zeCommandListBeginCaptureIntoGraphExt(ze_command_list_handle_t hCommandList, ze_graph_handle_t hGraph, const void *pNext) {
    if (nullptr != pNext) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    auto cmdList = L0::CommandList::fromHandle(hCommandList);
    if (nullptr == cmdList) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    if (cmdList->isCapturingGraph()) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    auto graph = L0::Graph::fromHandle(hGraph);
    if (nullptr == graph || !graph->empty()) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    cmdList->setGraphCaptureTarget(graph);
    graph->startCapturingFrom(*cmdList, false);

    return ZE_RESULT_SUCCESS;
}

ze_result_t ZE_APICALL zeCommandListEndGraphCaptureExt(ze_command_list_handle_t hCommandList, const void *pNext, ze_graph_handle_t *phGraph) {
    if (nullptr != pNext) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    auto cmdList = L0::CommandList::fromHandle(hCommandList);
    if (nullptr == cmdList) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    auto *graph = cmdList->getGraphCaptureTarget();
    if (nullptr == graph) {
        return ZE_RESULT_ERROR_COMMAND_LIST_NOT_CAPTURING;
    }

    if ((nullptr == phGraph) && (false == graph->wasPreallocated())) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    graph->stopCapturing();

    if (nullptr == phGraph) {
        UNRECOVERABLE_IF(false == graph->wasPreallocated());
    } else {
        *phGraph = graph->toHandle();
    }
    cmdList->setGraphCaptureTarget(nullptr);

    if (false == graph->valid()) {
        return ZE_RESULT_ERROR_GRAPH_UNJOINED_FORKS;
    }

    return ZE_RESULT_SUCCESS;
}

ze_result_t ZE_APICALL zeGraphInstantiateExt(ze_graph_handle_t hGraph, const void *pNext, ze_executable_graph_handle_t *phExecutableGraph) {
    if (nullptr != pNext) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    auto virtualGraph = L0::Graph::fromHandle(hGraph);
    if (nullptr == virtualGraph) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    if (nullptr == phExecutableGraph) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    if (false == virtualGraph->validForInstantiation()) {
        return virtualGraph->closed() ? ZE_RESULT_ERROR_INVALID_GRAPH
                                      : ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    auto execGraph = std::make_unique<ExecutableGraph>();
    GraphInstatiateSettings settings{const_cast<void *>(pNext), virtualGraph->isMultiEngineGraph()};
    auto ret = execGraph->instantiateFrom(*virtualGraph, settings);
    if (ret != ZE_RESULT_SUCCESS) {
        return ret;
    }
    *phExecutableGraph = execGraph.release();

    return ZE_RESULT_SUCCESS;
}

static ze_result_t executeGraphEagerly(ze_command_list_handle_t hCommandList, L0::Graph &sourceGraph,
                                       ze_event_handle_t hSignalEvent, uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents) {
    if (numWaitEvents > 0) {
        auto ret = L0::zeCommandListAppendWaitOnEvents(hCommandList, numWaitEvents, phWaitEvents);
        if (ret != ZE_RESULT_SUCCESS) {
            return ret;
        }
    }

    // reappend recorded commands one by one - root level commands to target command list, forks to their original command lists
    ze_command_visit_ext_desc_t visitDesc{ZE_STRUCTURE_TYPE_COMMAND_VISIT_EXT_DESC};
    visitDesc.hReappendTargetCommandList = hCommandList;
    visitDesc.defaultOp = ZE_COMMAND_VISIT_EXT_DEFAULT_OP_REAPPEND;
    auto ret = sourceGraph.visit(&visitDesc);
    if (ret != ZE_RESULT_SUCCESS) {
        return ret;
    }

    if (nullptr != hSignalEvent) {
        return L0::zeCommandListAppendBarrier(hCommandList, hSignalEvent, 0, nullptr);
    }

    return ZE_RESULT_SUCCESS;
}

ze_result_t ZE_APICALL zeCommandListAppendGraphExt(ze_command_list_handle_t hCommandList, ze_executable_graph_handle_t hGraph, const void *pNext,
                                                   ze_event_handle_t hSignalEvent, uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents) {
    if (nullptr != pNext) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    auto cmdList = L0::CommandList::fromHandle(hCommandList);
    if (nullptr == cmdList) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    auto graph = L0::ExecutableGraph::fromHandle(hGraph);
    if (nullptr == graph) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    if (NEO::debugManager.flags.GraphEagerSubmit.get()) {
        auto *sourceGraph = graph->getSourceGraph();
        if (nullptr != sourceGraph) {
            return executeGraphEagerly(hCommandList, *sourceGraph, hSignalEvent, numWaitEvents, phWaitEvents);
        }
    }

    return graph->execute(cmdList, pNext, hSignalEvent, numWaitEvents, phWaitEvents);
}

ze_result_t ZE_APICALL zeGraphDestroyExt(ze_graph_handle_t hGraph) {
    auto graph = L0::Graph::fromHandle(hGraph);
    if (nullptr == graph) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }
    delete graph;
    return ZE_RESULT_SUCCESS;
}

ze_result_t ZE_APICALL zeExecutableGraphDestroyExt(ze_executable_graph_handle_t hGraph) {
    auto graph = L0::ExecutableGraph::fromHandle(hGraph);
    if (nullptr == graph) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }
    delete graph;
    return ZE_RESULT_SUCCESS;
}

ze_result_t ZE_APICALL zeCommandListIsGraphCaptureEnabledExt(ze_command_list_handle_t hCommandList) {
    auto cmdList = L0::CommandList::fromHandle(hCommandList);
    if (nullptr == cmdList) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }
    return cmdList->getGraphCaptureTarget() ? ZE_RESULT_QUERY_TRUE : ZE_RESULT_QUERY_FALSE;
}

ze_result_t ZE_APICALL zeCommandListGetGraphExt(ze_command_list_handle_t hCommandList, ze_graph_handle_t *phGraph) {
    auto cmdList = L0::CommandList::fromHandle(hCommandList);
    if ((nullptr == cmdList) || (nullptr == phGraph)) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    auto *graph = cmdList->getGraphCaptureTarget();
    if (nullptr == graph) {
        *phGraph = nullptr;
        return ZE_RESULT_ERROR_COMMAND_LIST_NOT_CAPTURING;
    }
    *phGraph = graph->getRootGraph();
    return ZE_RESULT_SUCCESS;
}

ze_result_t ZE_APICALL zeGraphIsEmptyExt(ze_graph_handle_t hGraph) {
    auto graph = L0::Graph::fromHandle(hGraph);
    if (nullptr == graph) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }
    if (false == graph->valid()) {
        return ZE_RESULT_ERROR_INVALID_GRAPH;
    }
    return graph->empty() ? ZE_RESULT_QUERY_TRUE : ZE_RESULT_QUERY_FALSE;
}

ze_result_t ZE_APICALL zeGraphDumpContentsExt(ze_graph_handle_t hGraph, const char *filePath, const void *pNext) {
    auto *graph = L0::Graph::fromHandle(hGraph);
    if (nullptr == graph) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    if (nullptr == filePath) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    L0::GraphExportStyle exportStyle = L0::GraphExportStyle::detailed;
    L0::GraphExportEventNodes exportEventNodes = L0::GraphExportEventNodes::hideInternal;
    const ze_base_desc_t *desc = reinterpret_cast<const ze_base_desc_t *>(pNext);

    if (auto result = L0::Graph::obtainGraphDumpSettings(desc, exportStyle, exportEventNodes); result != ZE_RESULT_SUCCESS) {
        return result;
    }

    L0::GraphDotExporter exporter{exportStyle, exportEventNodes};
    return exporter.exportToFile(*graph, filePath);
}

ze_result_t ZE_APICALL zeGraphSetDestructionCallbackExt(ze_graph_handle_t hGraph, zex_mem_graph_free_callback_fn_t pfnCallback, void *pUserData, const void *pNext) {
    if ((nullptr == hGraph) || (nullptr == pfnCallback)) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }
    auto *graph = L0::Graph::fromHandle(hGraph);
    return graph->addDestructorCallback(pfnCallback, pUserData, const_cast<void *>(pNext));
}

ze_result_t ZE_APICALL zeExecutableGraphGetSourceGraphExt(ze_executable_graph_handle_t hGraph, ze_graph_handle_t *phSourceGraph) {
    auto *graph = L0::ExecutableGraph::fromHandle(hGraph);
    if ((nullptr == graph) || (nullptr == phSourceGraph)) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    auto *sourceGraph = graph->getSourceGraph();
    if (nullptr == sourceGraph) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    *phSourceGraph = sourceGraph->toHandle();
    return ZE_RESULT_SUCCESS;
}

ze_result_t ZE_APICALL zeGraphGetPrimaryCommandListExt(ze_graph_handle_t hGraph, ze_command_list_handle_t *phCommandList) {
    auto *graph = L0::Graph::fromHandle(hGraph);
    if ((nullptr == graph) || (nullptr == phCommandList)) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    auto *primaryCmdList = graph->getRootGraph()->getPrimaryCaptureSource();
    if (nullptr == primaryCmdList) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    *phCommandList = primaryCmdList->toHandle();
    return ZE_RESULT_SUCCESS;
}

ze_result_t ZE_APICALL zeGraphVisitExt(ze_graph_handle_t hGraph, const ze_command_visit_ext_desc_t *desc) {
    auto *graph = L0::Graph::fromHandle(hGraph);
    if (nullptr == graph) {
        return ZE_RESULT_ERROR_INVALID_NULL_HANDLE;
    }

    if (nullptr == desc) {
        return ZE_RESULT_ERROR_INVALID_NULL_POINTER;
    }

    return graph->visit(desc);
}

ze_result_t ZE_APICALL zeGraphGetIdExt(ze_graph_handle_t hGraph, uint64_t *pGraphId) {
    const auto *graph = L0::Graph::fromHandle(hGraph);
    if (nullptr == graph) {
        return ZE_RESULT_ERROR_INVALID_NULL_HANDLE;
    }

    if (nullptr == pGraphId) {
        return ZE_RESULT_ERROR_INVALID_NULL_POINTER;
    }

    *pGraphId = graph->getId();
    return ZE_RESULT_SUCCESS;
}

ze_result_t ZE_APICALL zeGraphPauseCaptureExt(ze_graph_handle_t hGraph) {
    return L0::Graph::fromHandle(hGraph)->pauseCapturing();
}

ze_result_t ZE_APICALL zeGraphResumeCaptureExt(ze_graph_handle_t hGraph) {
    return L0::Graph::fromHandle(hGraph)->resumeCapturing();
}

} // namespace L0

extern "C" {

ZE_APIEXPORT ze_result_t ZE_APICALL zeGraphCreateExt(ze_context_handle_t hContext, const void *pNext, ze_graph_handle_t *phGraph) {
    return L0::zeGraphCreateExt(hContext, pNext, phGraph);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zeCommandListBeginGraphCaptureExt(ze_command_list_handle_t hCommandList, const void *pNext) {
    return L0::zeCommandListBeginGraphCaptureExt(hCommandList, pNext);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zeCommandListBeginCaptureIntoGraphExt(ze_command_list_handle_t hCommandList, ze_graph_handle_t hGraph, const void *pNext) {
    return L0::zeCommandListBeginCaptureIntoGraphExt(hCommandList, hGraph, pNext);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zeCommandListEndGraphCaptureExt(ze_command_list_handle_t hCommandList, const void *pNext, ze_graph_handle_t *phGraph) {
    return L0::zeCommandListEndGraphCaptureExt(hCommandList, pNext, phGraph);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zeGraphInstantiateExt(ze_graph_handle_t hGraph, const void *pNext, ze_executable_graph_handle_t *phExecutableGraph) {
    return L0::zeGraphInstantiateExt(hGraph, pNext, phExecutableGraph);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zeCommandListAppendGraphExt(ze_command_list_handle_t hCommandList, ze_executable_graph_handle_t hGraph, const void *pNext,
                                                                ze_event_handle_t hSignalEvent, uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents) {
    return L0::zeCommandListAppendGraphExt(hCommandList, hGraph, pNext, hSignalEvent, numWaitEvents, phWaitEvents);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zeGraphDestroyExt(ze_graph_handle_t hGraph) {
    return L0::zeGraphDestroyExt(hGraph);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zeExecutableGraphDestroyExt(ze_executable_graph_handle_t hGraph) {
    return L0::zeExecutableGraphDestroyExt(hGraph);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zeCommandListIsGraphCaptureEnabledExt(ze_command_list_handle_t hCommandList) {
    return L0::zeCommandListIsGraphCaptureEnabledExt(hCommandList);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zeGraphIsEmptyExt(ze_graph_handle_t hGraph) {
    return L0::zeGraphIsEmptyExt(hGraph);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zeGraphDumpContentsExt(ze_graph_handle_t hGraph, const char *filePath, const void *pNext) {
    return L0::zeGraphDumpContentsExt(hGraph, filePath, pNext);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zeCommandListGetGraphExt(ze_command_list_handle_t hCommandList, ze_graph_handle_t *phGraph) {
    return L0::zeCommandListGetGraphExt(hCommandList, phGraph);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zeGraphSetDestructionCallbackExt(ze_graph_handle_t hGraph, zex_mem_graph_free_callback_fn_t pfnCallback, void *pUserData, const void *pNext) {
    return L0::zeGraphSetDestructionCallbackExt(hGraph, pfnCallback, pUserData, pNext);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zeExecutableGraphGetSourceGraphExt(ze_executable_graph_handle_t hGraph, ze_graph_handle_t *phSourceGraph) {
    return L0::zeExecutableGraphGetSourceGraphExt(hGraph, phSourceGraph);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zeGraphGetPrimaryCommandListExt(ze_graph_handle_t hGraph, ze_command_list_handle_t *phCommandList) {
    return L0::zeGraphGetPrimaryCommandListExt(hGraph, phCommandList);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zeGraphPauseCaptureExt(ze_graph_handle_t hGraph) {
    return L0::zeGraphPauseCaptureExt(hGraph);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zeGraphResumeCaptureExt(ze_graph_handle_t hGraph) {
    return L0::zeGraphResumeCaptureExt(hGraph);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zeGraphGetIdExt(ze_graph_handle_t hGraph, uint64_t *pGraphId) {
    return L0::zeGraphGetIdExt(hGraph, pGraphId);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zeGraphVisitExt(
    ze_graph_handle_t hGraph,
    const ze_command_visit_ext_desc_t *pDesc) {
    return L0::zeGraphVisitExt(hGraph, pDesc);
}

} // extern "C"
