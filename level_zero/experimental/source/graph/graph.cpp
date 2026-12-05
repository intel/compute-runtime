/*
 * Copyright (C) 2025-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/experimental/source/graph/graph.h"

#include "shared/source/command_stream/command_stream_receiver.h"
#include "shared/source/command_stream/csr_definitions.h"
#include "shared/source/command_stream/wait_status.h"
#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/helpers/gfx_core_helper.h"
#include "shared/source/os_interface/product_helper.h"
#include "shared/source/utilities/tag_allocator.h"

#include "level_zero/api/internal/l0_cmdlist.h"
#include "level_zero/core/source/cmdlist/cmdlist.h"
#include "level_zero/core/source/cmdqueue/cmdqueue_cmdlist_execution_internal_options.h"
#include "level_zero/core/source/context/context.h"
#include "level_zero/core/source/device/device.h"
#include "level_zero/core/source/event/event.h"
#include "level_zero/core/source/gfx_core_helpers/l0_gfx_core_helper.h"
#include "level_zero/core/source/helpers/pnext.h"
#include "level_zero/core/source/kernel/kernel_imp.h"
#include "level_zero/core/source/mutable_cmdlist/mutable_cmdlist.h"
#include "level_zero/core/source/mutable_cmdlist/mutable_kernel_argument.h"
#include "level_zero/driver_experimental/zex_cmdlist.h"
#include "level_zero/driver_experimental/zex_graph.h"
#include "level_zero/experimental/source/graph/graph_export.h"
#include "level_zero/tools/source/metrics/metric.h"

#include <algorithm>
#include <cstring>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>

namespace L0 {

namespace {

constexpr bool isAppendKernelCommand(CaptureApi api) {
    return (api == CaptureApi::zeCommandListAppendLaunchKernel) ||
           (api == CaptureApi::zeCommandListAppendLaunchKernelWithParameters) ||
           (api == CaptureApi::zeCommandListAppendLaunchKernelWithArguments) ||
           (api == CaptureApi::zeCommandListAppendLaunchCooperativeKernel) ||
           (api == CaptureApi::zeCommandListAppendLaunchKernelIndirect);
}

template <CaptureApi api>
inline void updateSignalEventForClosure(Closure<api> &closure, ze_event_handle_t signalEvent) {
    if constexpr (HasHSignalEvent<typename Closure<api>::ApiArgs>) {
        closure.apiArgs.hSignalEvent = signalEvent;
    } else if constexpr (api == CaptureApi::zeCommandListAppendSignalEvent || api == CaptureApi::zeCommandListAppendSignalEventWithParameters) {
        closure.apiArgs.hEvent = signalEvent;
    }
}

template <CaptureApi api>
inline void updateWaitEventsForClosure(Closure<api> &closure, ClosureExternalStorage &externalStorage, uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents) {
    if constexpr (HasPhWaitEvents<typename Closure<api>::ApiArgs>) {
        closure.apiArgs.numWaitEvents = numWaitEvents;
        closure.indirectArgs.waitEvents = externalStorage.registerEventsList(phWaitEvents, phWaitEvents + numWaitEvents);
    } else if constexpr (HasPhEvents<typename Closure<api>::ApiArgs> && (false == HasPhWaitEvents<typename Closure<api>::ApiArgs>)) {
        closure.apiArgs.numEvents = numWaitEvents;
        closure.indirectArgs.waitEvents = externalStorage.registerEventsList(phWaitEvents, phWaitEvents + numWaitEvents);
    }
}

template <CaptureApi api>
inline void updateKernelHandleForClosure(Closure<api> &closure, ClosureExternalStorage &externalStorage, ze_kernel_handle_t kernelHandle) {
    if constexpr (isAppendKernelCommand(api)) {
        auto kernel = static_cast<KernelImp *>(Kernel::fromHandle(kernelHandle));
        closure.apiArgs.kernelHandle = kernelHandle;
        closure.indirectArgs.capturedKernel = kernel->makeDependentClone();
        if constexpr (api == CaptureApi::zeCommandListAppendLaunchKernelWithArguments) {
            // as per MCL spec - kernel arguments are invalidated when swapping kernel object
            auto &explicitArgs = kernel->getKernelDescriptor().payloadMappings.explicitArgs;
            closure.indirectArgs.argumentsId = externalStorage.registerKernelArguments(std::span(explicitArgs.begin(), explicitArgs.end()), nullptr);
        }
    }
}

template <CaptureApi api>
inline void updateKernelArgumentForClosure(Closure<api> &closure, ClosureExternalStorage &externalStorage, uint32_t argIndex, size_t argSize, const void *argValue) {
    if constexpr (isAppendKernelCommand(api)) {
        closure.indirectArgs.capturedKernel->setArgumentValue(argIndex, argSize, argValue);
        if constexpr (api == CaptureApi::zeCommandListAppendLaunchKernelWithArguments) {
            auto *kernelHandle = closure.indirectArgs.capturedKernel.get();
            auto kernel = static_cast<KernelImp *>(Kernel::fromHandle(kernelHandle));
            auto &explicitArgs = kernel->getKernelDescriptor().payloadMappings.explicitArgs;
            auto arguments = externalStorage.getKernelArguments(std::span(explicitArgs.begin(), explicitArgs.end()), closure.indirectArgs.argumentsId);
            CommandList::setKernelStateArgument(explicitArgs[argIndex], arguments[argIndex], argSize, argValue);
        }
    }
}

template <CaptureApi api>
inline void updateKernelGlobalOffsetForClosure(Closure<api> &closure, const uint32_t *globalOffset) {
    if constexpr (isAppendKernelCommand(api)) {
        closure.indirectArgs.capturedKernel->setGlobalOffsetExp(globalOffset[0], globalOffset[1], globalOffset[2]);
    }
}

template <CaptureApi api>
inline void updateKernelGroupSizeForClosure(Closure<api> &closure, const uint32_t *groupSize) {
    if constexpr (isAppendKernelCommand(api)) {
        if constexpr (api == CaptureApi::zeCommandListAppendLaunchKernelWithArguments) {
            closure.apiArgs.groupSizes = {groupSize[0], groupSize[1], groupSize[2]};
        } else {
            closure.indirectArgs.capturedKernel->setGroupSize(groupSize[0], groupSize[1], groupSize[2]);
        }
    }
}

template <CaptureApi api>
inline void updateKernelGroupCountForClosure(Closure<api> &closure, const ze_group_count_t *groupCount) {
    if constexpr (isAppendKernelCommand(api)) {
        if constexpr (api == CaptureApi::zeCommandListAppendLaunchKernelIndirect) {
            // uses indirect group count buffer instead
        } else if constexpr (api == CaptureApi::zeCommandListAppendLaunchKernelWithParameters) {
            closure.indirectArgs.groupCounts = *groupCount;
        } else if constexpr (api == CaptureApi::zeCommandListAppendLaunchKernelWithArguments) {
            closure.apiArgs.groupCounts = *groupCount;
        } else {
            closure.getGroupCounts() = *groupCount;
        }
    }
}

ze_mutable_graph_node_exp_flags_t getDeviceMutableGraphCapabilities(const L0::CommandList &commandList) {
    const auto &rootDeviceEnvironment = commandList.getDevice()->getNEODevice()->getRootDeviceEnvironment();
    return L0GfxCoreHelper::getMutableGraphCapabilities(rootDeviceEnvironment);
}

inline const auto &getKernelExplicitArgs(const KernelImp &kernel) {
    return kernel.getKernelDescriptor().payloadMappings.explicitArgs;
}

inline bool requestsKernelSwitch(ze_mutable_graph_node_exp_flags_t nodeFlags, const ze_graph_node_update_launch_kernel_exp_desc_t &launchKernelDesc) {
    return (0u != (nodeFlags & ZE_MUTABLE_GRAPH_NODE_EXP_FLAG_KERNEL_INSTRUCTION)) && (nullptr != launchKernelDesc.hKernel);
}

inline ze_result_t validateLaunchKernelArgumentsUpdate(const GraphNode &graphNode, const KernelImp *targetKernel, const ze_graph_node_update_launch_kernel_exp_desc_t &launchKernelDesc) {
    if (0u == (graphNode.getEffectiveFlags() & ZE_MUTABLE_GRAPH_NODE_EXP_FLAG_KERNEL_ARGUMENT)) {
        return ZE_RESULT_SUCCESS;
    }
    const auto &explicitArgs = getKernelExplicitArgs(*targetKernel);
    if ((false == explicitArgs.empty()) && ((nullptr == launchKernelDesc.pArgSizes) || (nullptr == launchKernelDesc.pArgValues))) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }
    for (uint32_t argIndex = 0U; argIndex < explicitArgs.size(); ++argIndex) {
        if (false == CommandList::isKernelStateArgumentSizeValid(explicitArgs[argIndex], launchKernelDesc.pArgSizes[argIndex])) {
            return ZE_RESULT_ERROR_INVALID_ARGUMENT;
        }
    }
    return ZE_RESULT_SUCCESS;
}

inline ze_result_t validateKernelArgumentUpdate(const GraphNode &graphNode, const KernelImp *targetKernel, const ze_graph_node_update_kernel_argument_exp_desc_t &kernelArgumentDesc) {
    if (0u == (graphNode.getEffectiveFlags() & ZE_MUTABLE_GRAPH_NODE_EXP_FLAG_KERNEL_ARGUMENT)) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }
    const auto &explicitArgs = getKernelExplicitArgs(*targetKernel);
    if ((kernelArgumentDesc.argIndex >= explicitArgs.size()) ||
        (false == CommandList::isKernelStateArgumentSizeValid(explicitArgs[kernelArgumentDesc.argIndex], kernelArgumentDesc.argSize))) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }
    return ZE_RESULT_SUCCESS;
}

inline ze_result_t validateGraphNodeUpdateDescriptors(const GraphNode &graphNode, const KernelImp *currentKernel, const void *pUpdateDesc, GraphNodeUpdatePlan &updatePlan) {
    if (nullptr == pUpdateDesc) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }
    const auto nodeFlags = graphNode.getEffectiveFlags();
    const KernelImp *targetKernel = currentKernel;
    bool kernelDescriptorSeen = false;
    auto desc = static_cast<const ze_base_desc_t *>(pUpdateDesc);
    while (desc) {
        if (desc->stype == ZE_STRUCTURE_TYPE_GRAPH_NODE_UPDATE_LAUNCH_KERNEL_EXP_DESC) {
            if (kernelDescriptorSeen) {
                return ZE_RESULT_ERROR_INVALID_DESCRIPTOR_CHAIN_EXP;
            }
            const auto &launchKernelDesc = *reinterpret_cast<const ze_graph_node_update_launch_kernel_exp_desc_t *>(desc);
            if (requestsKernelSwitch(nodeFlags, launchKernelDesc)) {
                updatePlan.kernelEntryIndex = graphNode.findKernelEntryIndex(launchKernelDesc.hKernel);
                if (false == updatePlan.kernelEntryIndex.has_value()) {
                    return ZE_RESULT_ERROR_INVALID_KERNEL_HANDLE;
                }
                targetKernel = graphNode.getKernelEntryKernel(*updatePlan.kernelEntryIndex);
            }
            const auto result = validateLaunchKernelArgumentsUpdate(graphNode, targetKernel, launchKernelDesc);
            if (ZE_RESULT_SUCCESS != result) {
                return result;
            }
        } else if (desc->stype == ZE_STRUCTURE_TYPE_GRAPH_NODE_UPDATE_KERNEL_ARGUMENT_EXP_DESC) {
            const auto result = validateKernelArgumentUpdate(graphNode, targetKernel, *reinterpret_cast<const ze_graph_node_update_kernel_argument_exp_desc_t *>(desc));
            if (ZE_RESULT_SUCCESS != result) {
                return result;
            }
        } else if (desc->stype == ZE_STRUCTURE_TYPE_GRAPH_NODE_UPDATE_GROUP_COUNT_EXP_DESC) {
            if (0u == (nodeFlags & ZE_MUTABLE_GRAPH_NODE_EXP_FLAG_GROUP_COUNT)) {
                return ZE_RESULT_ERROR_INVALID_ARGUMENT;
            }
        } else if (desc->stype == ZE_STRUCTURE_TYPE_GRAPH_NODE_UPDATE_GROUP_SIZE_EXP_DESC) {
            if (0u == (nodeFlags & ZE_MUTABLE_GRAPH_NODE_EXP_FLAG_GROUP_SIZE)) {
                return ZE_RESULT_ERROR_INVALID_ARGUMENT;
            }
        } else if (desc->stype == ZE_STRUCTURE_TYPE_GRAPH_NODE_UPDATE_GLOBAL_OFFSET_EXP_DESC) {
            if (0u == (nodeFlags & ZE_MUTABLE_GRAPH_NODE_EXP_FLAG_GLOBAL_OFFSET)) {
                return ZE_RESULT_ERROR_INVALID_ARGUMENT;
            }
        } else {
            return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
        }
        kernelDescriptorSeen = true;
        desc = static_cast<const ze_base_desc_t *>(desc->pNext);
    }
    return ZE_RESULT_SUCCESS;
}

template <typename GetCurrentKernelT>
inline ze_result_t validateGraphNodesUpdate(const GraphNodesContainer &graphNodes, uint32_t numNodes, const ze_graph_node_handle_t *phNodes, const void *const *ppUpdateDescs, std::vector<GraphNodeUpdatePlan> &updatePlans, const GetCurrentKernelT &getCurrentKernel) {
    updatePlans.assign(numNodes, {});
    for (uint32_t i = 0U; i < numNodes; ++i) {
        if (nullptr == phNodes[i]) {
            return ZE_RESULT_ERROR_INVALID_ARGUMENT;
        }
        const auto *graphNode = GraphNode::fromHandle(phNodes[i]);
        const auto nodeIndex = graphNode->getIndex();
        if ((nodeIndex >= graphNodes.size()) || (graphNodes[nodeIndex].get() != graphNode)) {
            return ZE_RESULT_ERROR_INVALID_ARGUMENT;
        }
        const auto result = validateGraphNodeUpdateDescriptors(*graphNode, getCurrentKernel(*graphNode), ppUpdateDescs[i], updatePlans[i]);
        if (ZE_RESULT_SUCCESS != result) {
            return result;
        }
    }
    return ZE_RESULT_SUCCESS;
}

inline ze_result_t applyGraphNodeUpdateDescriptors(GraphNode &graphNode, const GraphNodeUpdatePlan &updatePlan, const void *pUpdateDesc) {
    if (updatePlan.kernelEntryIndex.has_value()) {
        graphNode.selectKernelEntry(*updatePlan.kernelEntryIndex);
    }
    const auto nodeFlags = graphNode.getEffectiveFlags();
    const auto storedKernelArguments = graphNode.getStoredKernelArguments();
    auto desc = static_cast<const ze_base_desc_t *>(pUpdateDesc);
    while (desc) {
        if (desc->stype == ZE_STRUCTURE_TYPE_GRAPH_NODE_UPDATE_LAUNCH_KERNEL_EXP_DESC) {
            auto launchKernelDesc = reinterpret_cast<const ze_graph_node_update_launch_kernel_exp_desc_t *>(desc);
            if (0u != (nodeFlags & ZE_MUTABLE_GRAPH_NODE_EXP_FLAG_KERNEL_ARGUMENT)) {
                const auto numKernelArguments = getKernelExplicitArgs(*graphNode.getKernel()).size();
                for (uint32_t argIndex = 0U; argIndex < numKernelArguments; ++argIndex) {
                    const auto result = graphNode.updateKernelArgument(storedKernelArguments, launchKernelDesc->pArgValues[argIndex], launchKernelDesc->pArgSizes[argIndex], argIndex);
                    if (ZE_RESULT_SUCCESS != result) {
                        return result;
                    }
                }
            }
            if (0u != (nodeFlags & ZE_MUTABLE_GRAPH_NODE_EXP_FLAG_GROUP_COUNT)) {
                graphNode.updateGroupCount(launchKernelDesc->groupCount);
            }
            if (0u != (nodeFlags & ZE_MUTABLE_GRAPH_NODE_EXP_FLAG_GROUP_SIZE)) {
                auto result = graphNode.updateGroupSize(launchKernelDesc->groupSize);
                if (ZE_RESULT_SUCCESS != result) {
                    return result;
                }
            }
        } else if (desc->stype == ZE_STRUCTURE_TYPE_GRAPH_NODE_UPDATE_KERNEL_ARGUMENT_EXP_DESC) {
            const auto kernelArgumentDesc = reinterpret_cast<const ze_graph_node_update_kernel_argument_exp_desc_t *>(desc);
            const auto result = graphNode.updateKernelArgument(storedKernelArguments, kernelArgumentDesc->pArgValue, kernelArgumentDesc->argSize, kernelArgumentDesc->argIndex);
            if (ZE_RESULT_SUCCESS != result) {
                return result;
            }
        } else if (desc->stype == ZE_STRUCTURE_TYPE_GRAPH_NODE_UPDATE_GROUP_COUNT_EXP_DESC) {
            auto groupCountDesc = reinterpret_cast<const ze_graph_node_update_group_count_exp_desc_t *>(desc);
            graphNode.updateGroupCount(groupCountDesc->groupCount);
        } else if (desc->stype == ZE_STRUCTURE_TYPE_GRAPH_NODE_UPDATE_GLOBAL_OFFSET_EXP_DESC) {
            auto globalOffsetDesc = reinterpret_cast<const ze_graph_node_update_global_offset_exp_desc_t *>(desc);
            auto result = graphNode.updateGlobalOffset(globalOffsetDesc->offsetX, globalOffsetDesc->offsetY, globalOffsetDesc->offsetZ);
            if (ZE_RESULT_SUCCESS != result) {
                return result;
            }
        } else {
            auto groupSizeDesc = reinterpret_cast<const ze_graph_node_update_group_size_exp_desc_t *>(desc);
            auto result = graphNode.updateGroupSize(groupSizeDesc->groupSize);
            if (ZE_RESULT_SUCCESS != result) {
                return result;
            }
        }
        desc = static_cast<const ze_base_desc_t *>(desc->pNext);
    }
    return ZE_RESULT_SUCCESS;
}

template <typename ContainerT>
auto getOptionalData(ContainerT &container) {
    return container.empty() ? nullptr : container.data();
}

inline L0::CommandList *resolveExecutionTargetForInstantiate(L0::CommandList *executionTarget, ze_command_list_handle_t hCommandList) {
    if (nullptr != executionTarget) {
        return executionTarget;
    }
    return L0::CommandList::fromHandle(hCommandList);
}

SubstitutedWaitEvents substituteEventList(std::span<const ze_event_handle_t> events, const GraphInternalEvents *internalEvents, bool externalWaitEvents) {
    SubstitutedWaitEvents substitutedEvents;
    for (auto hEvent : events) {
        substitutedEvents.push_back((internalEvents && externalWaitEvents == false) ? internalEvents->getInternal(hEvent) : hEvent);
    }
    return substitutedEvents;
}

struct ExternalEventProperties {
    bool signalEventExternal = false;
    bool waitEventsExternal = false;
};

struct InstantiationEventParams : EventParams {
    InstantiationEventParams(EventParams events, const GraphInternalEvents *internalEvents, const ExternalEventProperties &eventProperties)
        : EventParams(events), waitEvents(substituteEventList({events.phWaitEvents, events.numWaitEvents}, internalEvents, eventProperties.waitEventsExternal)) {
        if (internalEvents && eventProperties.signalEventExternal == false) {
            hSignalEvent = internalEvents->getInternal(hSignalEvent);
        }
        phWaitEvents = getOptionalData(waitEvents);
    }

    InstantiationEventParams(const InstantiationEventParams &) = delete;

    SubstitutedWaitEvents waitEvents;
};

template <CaptureApi api, typename IndirectArgsT>
InstantiationEventParams getEffectiveEventParams(const typename Closure<api>::ApiArgs &apiArgs,
                                                 IndirectArgsT &indirectArgs,
                                                 ClosureExternalStorage &externalStorage,
                                                 std::optional<EventParams> enforcedEvents,
                                                 ClosureInstantiateContext &instantiateContext,
                                                 const ExternalEventProperties &eventProperties) {
    if (enforcedEvents.has_value()) {
        return {*enforcedEvents, instantiateContext.internalEvents, eventProperties};
    }

    auto waitEventsList = getClosureWaitEventsList<api>(apiArgs, indirectArgs, externalStorage);
    auto signalEventHandle = getClosureSignalEvent<api>(apiArgs);
    if (signalEventHandle) {
        auto effectiveSignalEvent = instantiateContext.internalEvents->getInternal(signalEventHandle);
        if (L0::Event::fromHandle(effectiveSignalEvent)->isExternalEvent() || eventProperties.signalEventExternal) {
            UNRECOVERABLE_IF(nullptr == instantiateContext.cbEventInfoContainer);
            instantiateContext.storedCbEventState.storeFromEvent(L0::Event::fromHandle(signalEventHandle));
        }
    }
    return {EventParams{
                .hSignalEvent = signalEventHandle,
                .numWaitEvents = static_cast<uint32_t>(waitEventsList.size()),
                .phWaitEvents = waitEventsList.empty() ? nullptr : waitEventsList.data()},
            instantiateContext.internalEvents, eventProperties};
}

auto hasSameTimestampNodes(const NEO::InOrderExecEventHelper &eventHelper,
                           const NEO::InOrderExecEventHelper &graphHelper) -> bool {
    if (eventHelper.getTimestampNodesCount() != graphHelper.getTimestampNodesCount() ||
        eventHelper.getAdditionalTimestampNodesCount() != graphHelper.getAdditionalTimestampNodesCount()) {
        return false;
    }
    for (size_t i = 0; i < graphHelper.getTimestampNodesCount(); ++i) {
        if (eventHelper.getTimestampNode(i) != graphHelper.getTimestampNode(i)) {
            return false;
        }
    }
    for (size_t i = 0; i < graphHelper.getAdditionalTimestampNodesCount(); ++i) {
        if (eventHelper.getAdditionalTimestampNode(i) != graphHelper.getAdditionalTimestampNode(i)) {
            return false;
        }
    }
    return true;
}

auto attachGraphTimestampNodes(NEO::InOrderExecEventHelper &eventHelper,
                               const NEO::InOrderExecEventHelper &graphHelper) -> void {
    // graph keeps its own reference for its whole lifetime, event gets an additional one
    // which is dropped when the event is re-signaled (node moved to release list -> returnTag)
    for (size_t i = 0; i < graphHelper.getTimestampNodesCount(); ++i) {
        auto node = graphHelper.getTimestampNode(i);
        node->incRefCount();
        eventHelper.addTimestampNode(node);
    }
    for (size_t i = 0; i < graphHelper.getAdditionalTimestampNodesCount(); ++i) {
        auto node = graphHelper.getAdditionalTimestampNode(i);
        node->incRefCount();
        eventHelper.addAdditionalTimestampNode(node);
    }
}

inline const ze_graph_node_exp_desc_t *findGraphNodeDescriptor(const void *pNext) {
    auto desc = static_cast<const ze_base_desc_t *>(pNext);
    while (desc) {
        if (desc->stype == ZE_STRUCTURE_TYPE_GRAPH_NODE_EXP_DESC) {
            return reinterpret_cast<const ze_graph_node_exp_desc_t *>(desc);
        }
        desc = static_cast<const ze_base_desc_t *>(desc->pNext);
    }
    return nullptr;
}

inline ze_result_t addGroupKernelEntries(GraphNode &graphNode, const void *pNext, ze_kernel_handle_t appendedKernel, const ze_group_count_t &groupCount) {
    const auto kernelDataDesc = PNextRange(pNext).get<ze_mutable_kernel_data_exp_desc_t>(static_cast<ze_structure_type_t>(ZE_STRUCTURE_TYPE_MUTABLE_KERNEL_DATA_EXP_DESC));
    if ((nullptr == kernelDataDesc) || (0u == kernelDataDesc->numKernels)) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }
    if (nullptr == kernelDataDesc->phKernelGroup) {
        return ZE_RESULT_ERROR_INVALID_NULL_POINTER;
    }
    std::unordered_set<ze_kernel_handle_t> collectedKernels;
    collectedKernels.reserve(kernelDataDesc->numKernels);
    graphNode.reserveKernelEntries(kernelDataDesc->numKernels);
    for (uint32_t kernelIndex = 0u; kernelIndex < kernelDataDesc->numKernels; ++kernelIndex) {
        const auto kernelHandle = kernelDataDesc->phKernelGroup[kernelIndex];
        if (nullptr == kernelHandle) {
            return ZE_RESULT_ERROR_INVALID_NULL_HANDLE;
        }
        if (collectedKernels.insert(kernelHandle).second && (appendedKernel != kernelHandle)) {
            graphNode.addKernelEntry(kernelHandle, groupCount);
        }
    }
    if (false == collectedKernels.contains(appendedKernel)) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }
    return ZE_RESULT_SUCCESS;
}

inline void updateClonedGraphNodeHandlePointer(void *clonedPNext, ze_graph_node_handle_t *phNodeHandle) {
    auto clonedGraphNodeDesc = const_cast<ze_graph_node_exp_desc_t *>(findGraphNodeDescriptor(clonedPNext));
    UNRECOVERABLE_IF(nullptr == clonedGraphNodeDesc);
    clonedGraphNodeDesc->phNodeHandle = phNodeHandle;
}

inline ze_result_t createLaunchKernelGraphNode(const void *pNext, CapturedLaunchKernelState &state, ze_kernel_handle_t userKernel, KernelImp *kernel, const ze_group_count_t &groupCount, ClosureExternalStorage &externalStorage) {
    const auto graphNodeDesc = findGraphNodeDescriptor(pNext);
    ze_mutable_graph_node_exp_flags_t nodeFlags = 0u;
    if (nullptr != graphNodeDesc) {
        if (false == externalStorage.graphNodeCreationEnabled) {
            updateClonedGraphNodeHandlePointer(state.clonedPNext, nullptr);
            return ZE_RESULT_SUCCESS;
        }
        if (nullptr == graphNodeDesc->phNodeHandle) {
            return ZE_RESULT_ERROR_INVALID_ARGUMENT;
        }
        nodeFlags = graphNodeDesc->flags;
    } else if (0u != externalStorage.implicitGraphNodeFlags) {
        nodeFlags = externalStorage.implicitGraphNodeFlags;
    } else {
        return ZE_RESULT_SUCCESS;
    }
    auto graphNode = std::make_unique<GraphNode>(ZE_GRAPH_NODE_EXP_TYPE_LAUNCH_KERNEL, nodeFlags);
    graphNode->setKernel(kernel);
    graphNode->setUserKernel(userKernel);
    if (0u != (resolveGraphNodeFlags(nodeFlags) & ZE_MUTABLE_GRAPH_NODE_EXP_FLAG_KERNEL_INSTRUCTION)) {
        if (auto result = addGroupKernelEntries(*graphNode, pNext, userKernel, groupCount); ZE_RESULT_SUCCESS != result) {
            return result;
        }
    }
    state.graphNodeHandle = graphNode->toHandle();
    if (nullptr != graphNodeDesc) {
        *graphNodeDesc->phNodeHandle = state.graphNodeHandle;
        updateClonedGraphNodeHandlePointer(state.clonedPNext, &state.graphNodeHandle);
    }
    externalStorage.graphNode = std::move(graphNode);
    return ZE_RESULT_SUCCESS;
}

ze_result_t createImplicitLaunchKernelGraphNode(std::unique_ptr<CapturedLaunchKernelState> &state, ze_kernel_handle_t userKernel, KernelImp *kernel, const ze_group_count_t &groupCount, ClosureExternalStorage &externalStorage) {
    if (0u == externalStorage.implicitGraphNodeFlags) {
        return ZE_RESULT_SUCCESS;
    }
    state = std::make_unique<CapturedLaunchKernelState>();
    state->groupCounts = groupCount;
    if (auto result = createLaunchKernelGraphNode(nullptr, *state, userKernel, kernel, state->groupCounts, externalStorage); ZE_RESULT_SUCCESS != result) {
        return result;
    }
    updateGraphNodeReferences(state->graphNodeHandle, &state->groupCounts, nullptr);
    return ZE_RESULT_SUCCESS;
}

ze_graph_node_handle_t getGraphNodeHandle(const CapturedLaunchKernelState *state) {
    return (nullptr != state) ? state->graphNodeHandle : nullptr;
}

void copyKernelGroup(CapturedLaunchKernelState &state) {
    const auto *kernelGroupDesc = L0::PNextRange{state.clonedPNext}.get<ze_mutable_kernel_data_exp_desc_t>(static_cast<ze_structure_type_t>(ZE_STRUCTURE_TYPE_MUTABLE_KERNEL_DATA_EXP_DESC));
    if ((nullptr == kernelGroupDesc) || (nullptr == kernelGroupDesc->phKernelGroup)) {
        return;
    }
    state.kernelGroup.assign(kernelGroupDesc->phKernelGroup, kernelGroupDesc->phKernelGroup + kernelGroupDesc->numKernels);
    const_cast<ze_mutable_kernel_data_exp_desc_t *>(kernelGroupDesc)->phKernelGroup = state.kernelGroup.data();
}

uint32_t getRecordedCommandsCountWithSubgraphs(const Graph &graph) {
    auto estimatedNumberOfCommands = static_cast<uint32_t>(graph.getCapturedCommands().size());
    for (const auto *subgraph : graph.getSubgraphs()) {
        estimatedNumberOfCommands += getRecordedCommandsCountWithSubgraphs(*subgraph);
    }
    return estimatedNumberOfCommands;
}

void prepareExecSubGraphs(const Graph &currLevelSrc, ExecutableGraph &parent, std::unordered_map<const Graph *, ExecSubGraphBuilder> &subgraphs) {
    std::unique_ptr<ExecutableGraph> currLevelDst = std::make_unique<ExecutableGraph>(parent.getOrderedCommands().share(),
                                                                                      parent.getExternalCbEventInfoContainer().share(),
                                                                                      parent.getNodeCommands().share());
    subgraphs[&currLevelSrc] = {currLevelDst.get()};
    for (auto &child : currLevelSrc.getSubgraphs()) {
        prepareExecSubGraphs(*child, *currLevelDst, subgraphs);
    }
    parent.addSubgraph(std::move(currLevelDst));
}

inline void getSubgraphsWithPostJoinCommands(Graph &graph, std::unordered_set<const Graph *> &subgraphsWithPostJoinCommands) {
    const auto &resolvedJoins = graph.getResolvedJoins();
    for (auto *subgraph : graph.getSubgraphs()) {
        auto resolvedSubgraphJoinIt = resolvedJoins.find(subgraph);
        if ((resolvedSubgraphJoinIt == resolvedJoins.end()) || (false == subgraph->isLastCommand(resolvedSubgraphJoinIt->second.joinSignalCommandId))) {
            subgraphsWithPostJoinCommands.insert(subgraph);
        }
        getSubgraphsWithPostJoinCommands(*subgraph, subgraphsWithPostJoinCommands);
    }
}

} // namespace

GraphInstatiateSettings::GraphInstatiateSettings(void *pNext, bool multiEngineGraph) {
    UNRECOVERABLE_IF(nullptr != pNext);

    this->forkPolicy = multiEngineGraph ? ForkPolicy::ForkPolicyMonolythicLevels : ForkPolicy::ForkPolicyFlat;
    int32_t overrideForceGraphForkPolicy = NEO::debugManager.flags.ForceGraphForkPolicy.get();
    if (overrideForceGraphForkPolicy != -1) {
        this->forkPolicy = static_cast<ForkPolicy>(overrideForceGraphForkPolicy);
    }
}

void RecordedApiCommands::updateKernelArgument(MclCommandId commandId, uint32_t argIndex, size_t argSize, const void *argValue) {
    auto *cmd = getCommandByMclId(commandId);
    if (nullptr == cmd) {
        return;
    }
    switch (static_cast<CaptureApi>(cmd->index())) {
#define RR_CAPTURED_API(X)                                                                                                                                     \
    case CaptureApi::X: {                                                                                                                                      \
        updateKernelArgumentForClosure<CaptureApi::X>(std::get<static_cast<size_t>(CaptureApi::X)>(*cmd), this->externalStorage, argIndex, argSize, argValue); \
    } break;
        RR_CAPTURED_APIS()
#undef RR_CAPTURED_API
    default:
        break;
    }
}

void RecordedApiCommands::updateKernelGroupCount(MclCommandId commandId, const ze_group_count_t *pGroupCount) {
    auto *cmd = getCommandByMclId(commandId);
    if ((nullptr == cmd) || (nullptr == pGroupCount)) {
        return;
    }

    switch (static_cast<CaptureApi>(cmd->index())) {
#define RR_CAPTURED_API(X)                                                                                                \
    case CaptureApi::X: {                                                                                                 \
        updateKernelGroupCountForClosure<CaptureApi::X>(std::get<static_cast<size_t>(CaptureApi::X)>(*cmd), pGroupCount); \
    } break;
        RR_CAPTURED_APIS()
#undef RR_CAPTURED_API
    default:
        break;
    }
}

void RecordedApiCommands::updateKernelGroupSize(MclCommandId commandId, const uint32_t *groupSize) {
    auto *cmd = getCommandByMclId(commandId);
    if ((nullptr == cmd) || (nullptr == groupSize)) {
        return;
    }

    switch (static_cast<CaptureApi>(cmd->index())) {
#define RR_CAPTURED_API(X)                                                                                             \
    case CaptureApi::X: {                                                                                              \
        updateKernelGroupSizeForClosure<CaptureApi::X>(std::get<static_cast<size_t>(CaptureApi::X)>(*cmd), groupSize); \
    } break;
        RR_CAPTURED_APIS()
#undef RR_CAPTURED_API
    default:
        break;
    }
}

void RecordedApiCommands::updateKernelGlobalOffset(MclCommandId commandId, const uint32_t *globalOffset) {
    auto *cmd = getCommandByMclId(commandId);
    if (nullptr == cmd) {
        return;
    }

    switch (static_cast<CaptureApi>(cmd->index())) {
#define RR_CAPTURED_API(X)                                                                                                   \
    case CaptureApi::X: {                                                                                                    \
        updateKernelGlobalOffsetForClosure<CaptureApi::X>(std::get<static_cast<size_t>(CaptureApi::X)>(*cmd), globalOffset); \
    } break;
        RR_CAPTURED_APIS()
#undef RR_CAPTURED_API
    default:
        break;
    }
}

void RecordedApiCommands::updateSignalEvent(MclCommandId commandId, ze_event_handle_t signalEvent) {
    auto *cmd = getCommandByMclId(commandId);
    if (nullptr == cmd) {
        return;
    }

    switch (static_cast<CaptureApi>(cmd->index())) {
#define RR_CAPTURED_API(X)                                                                                           \
    case CaptureApi::X: {                                                                                            \
        updateSignalEventForClosure<CaptureApi::X>(std::get<static_cast<size_t>(CaptureApi::X)>(*cmd), signalEvent); \
    } break;
        RR_CAPTURED_APIS()
#undef RR_CAPTURED_API
    default:
        break;
    }
}

void RecordedApiCommands::updateWaitEvents(MclCommandId commandId, uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents) {
    auto *cmd = getCommandByMclId(commandId);
    if (nullptr == cmd) {
        return;
    }

    switch (static_cast<CaptureApi>(cmd->index())) {
#define RR_CAPTURED_API(X)                                                                                                                                 \
    case CaptureApi::X: {                                                                                                                                  \
        updateWaitEventsForClosure<CaptureApi::X>(std::get<static_cast<size_t>(CaptureApi::X)>(*cmd), this->externalStorage, numWaitEvents, phWaitEvents); \
    } break;
        RR_CAPTURED_APIS()
#undef RR_CAPTURED_API
    default:
        break;
    }
}

void RecordedApiCommands::updateKernel(MclCommandId commandId, ze_kernel_handle_t kernelHandle) {
    auto *cmd = getCommandByMclId(commandId);
    if ((nullptr == cmd) || (nullptr == kernelHandle)) {
        return;
    }

    switch (static_cast<CaptureApi>(cmd->index())) {
#define RR_CAPTURED_API(X)                                                                                                                    \
    case CaptureApi::X: {                                                                                                                     \
        updateKernelHandleForClosure<CaptureApi::X>(std::get<static_cast<size_t>(CaptureApi::X)>(*cmd), this->externalStorage, kernelHandle); \
    } break;
        RR_CAPTURED_APIS()
#undef RR_CAPTURED_API
    default:
        break;
    }
}

void Graph::setCaptureTargetRecursively(bool attach) {
    if (this->captureSrc != nullptr) {
        if (attach) {
            if (this->captureSrc->getGraphCaptureTarget() == nullptr) {
                this->captureSrc->setGraphCaptureTarget(this);
            }
        } else {
            if (this->captureSrc->getGraphCaptureTarget() == this) {
                this->captureSrc->releaseGraphCaptureTarget();
            }
        }
    }

    for (auto &subGraph : this->subGraphs) {
        subGraph->setCaptureTargetRecursively(attach);
    }
}

void Graph::setRecordedSignalsRecursively(bool attach) {
    auto &internalEvents = this->getInternalEvents();
    for (const auto &recordedSignal : this->recordedSignals) {
        internalEvents.setPaused(recordedSignal.first, this->captureSrc, false == attach);
    }

    for (auto &subGraph : this->subGraphs) {
        subGraph->setRecordedSignalsRecursively(attach);
    }
}

Graph::~Graph() {
    for (auto *sg : subGraphs) {
        if (false == sg->wasPreallocated()) {
            delete sg;
        }
    }

    for (const auto &clb : this->destructorCallbacks) {
        clb.pfnCallback(clb.pUserData);
    }
}

ze_result_t Graph::obtainGraphDumpSettings(const ze_base_desc_t *desc,
                                           L0::GraphExportStyle &exportStyle,
                                           L0::GraphExportEventNodes &exportEventNodes) {
    if (desc != nullptr) {
        if (desc->stype == ZE_STRUCTURE_TYPE_RECORD_REPLAY_GRAPH_EXP_DUMP_DESC) {
            const auto *dumpDesc = reinterpret_cast<const ze_record_replay_graph_exp_dump_desc_t *>(desc);
            switch (dumpDesc->mode) {
            case ZE_RECORD_REPLAY_GRAPH_EXP_DUMP_MODE_DETAILED:
                break;
            case ZE_RECORD_REPLAY_GRAPH_EXP_DUMP_MODE_SIMPLE:
                exportStyle = L0::GraphExportStyle::simple;
                break;
            case ZE_RECORD_REPLAY_GRAPH_EXP_DUMP_MODE_DETAILED_WITH_EVENT_NODES:
                exportEventNodes = L0::GraphExportEventNodes::show;
                break;
            case ZE_RECORD_REPLAY_GRAPH_EXP_DUMP_MODE_SIMPLE_WITH_EVENT_NODES:
                exportStyle = L0::GraphExportStyle::simple;
                exportEventNodes = L0::GraphExportEventNodes::show;
                break;
            default:
                PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Could not recognize provided graph EXP dump mode, mode: 0x%x.\n",
                             dumpDesc->mode);
                return ZE_RESULT_ERROR_INVALID_ARGUMENT;
            }
        } else if (desc->stype == ZE_STRUCTURE_TYPE_RECORD_REPLAY_GRAPH_EXT_DUMP_DESC) {
            const auto *dumpDesc = reinterpret_cast<const ze_record_replay_graph_ext_dump_desc_t *>(desc);
            switch (dumpDesc->mode) {
            case ZE_RECORD_REPLAY_GRAPH_EXT_DUMP_MODE_DETAILED:
                break;
            case ZE_RECORD_REPLAY_GRAPH_EXT_DUMP_MODE_SIMPLE:
                exportStyle = L0::GraphExportStyle::simple;
                break;
            case ZE_RECORD_REPLAY_GRAPH_EXT_DUMP_MODE_DETAILED_WITH_EVENT_NODES:
                exportEventNodes = L0::GraphExportEventNodes::show;
                break;
            case ZE_RECORD_REPLAY_GRAPH_EXT_DUMP_MODE_SIMPLE_WITH_EVENT_NODES:
                exportStyle = L0::GraphExportStyle::simple;
                exportEventNodes = L0::GraphExportEventNodes::show;
                break;
            default:
                PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Could not recognize provided graph dump mode, mode: 0x%x.\n",
                             dumpDesc->mode);
                return ZE_RESULT_ERROR_INVALID_ARGUMENT;
            }
        } else {
            PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Could not recognize provided extension, stype: 0x%x.\n",
                         desc->stype);
            return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
        }
    }
    return ZE_RESULT_SUCCESS;
}

void Graph::startCapturingFrom(L0::CommandList &captureSrc, bool isSubGraph) {
    this->captureSrc = &captureSrc;
    if (false == isSubGraph) {
        this->primaryCaptureSrc = &captureSrc;
    }
    this->captureSrc->setGraphCaptureTarget(this);
    this->topologySignatures.clear();
    captureSrc.getDeviceHandle(&this->captureTargetDesc.hDevice);
    if (this->launchKernelImplicitNodes) {
        this->recordedApiCommands.externalStorage.implicitGraphNodeFlags = getDeviceMutableGraphCapabilities(captureSrc) & ~ZE_MUTABLE_GRAPH_NODE_EXP_FLAG_KERNEL_INSTRUCTION;
    }
    this->captureTargetDesc.desc.stype = ZE_STRUCTURE_TYPE_COMMAND_LIST_DESC;
    this->captureTargetDesc.desc.pNext = nullptr;
    if (this->mutableGraph) {
        this->enableMutableCommandList();
    }
    this->captureTargetDesc.desc.flags = captureSrc.getCmdListFlags();
    if (this->captureTargetDesc.desc.flags & ZE_COMMAND_LIST_FLAG_IN_ORDER) {
        this->enableInOrderGraph();
    }
    this->captureTargetDesc.desc.commandQueueGroupOrdinal = captureSrc.getOrdinal();
    this->captureTargetDesc.priority = captureSrc.getImmediateQueuePriority();
    if (isSubGraph) {
        this->executionTarget = &captureSrc;
    }
    this->multiEngineGraph = captureSrc.getDevice()->getGfxCoreHelper().getContextGroupContextsCount() > 1;
}

void Graph::stopCapturing() {
    this->wasCapturingStopped = true;
    this->orderedCommands->close();
    if (nullptr == this->captureSrc) {
        return;
    }
    this->unregisterSignallingEvents();
    this->captureSrc->releaseGraphCaptureTarget();
    this->captureSrc = nullptr;
    StackVec<std::pair<L0::CommandList *, ForkInfo>, 1> neverJoinedForks; // should stay empty for valid graphs
    for (auto &unjFork : this->unjoinedForks) {
        auto potentialJoin = this->potentialJoins.find(unjFork.first);
        if (this->potentialJoins.end() == potentialJoin) {
            neverJoinedForks.push_back({unjFork.first, unjFork.second});
            continue; // no join-like sequences found
        }
        auto potentialJoinSignalId = potentialJoin->second.joinSignalCommandId;
        if (false == potentialJoin->second.forkDestiny->isValidJoinCommand(potentialJoinSignalId)) {
            neverJoinedForks.push_back({unjFork.first, unjFork.second});
            continue; // join-like sequence found but is succeeded by unjoined commands
        }
        resolvedJoins[potentialJoin->second.forkDestiny] = potentialJoin->second;
    }
    this->unjoinedForks.clear();
    this->unjoinedForks.insert(neverJoinedForks.begin(), neverJoinedForks.end());
    for (auto &segment : segments) {
        orderedCommands->registerSegment(segment);
    }
    GraphInstatiateSettings settings{nullptr, this->isMultiEngineGraph()};
    if (settings.forkPolicy != GraphInstatiateSettings::ForkPolicyFlat) {
        this->enablePatchPreambleCrossSync();
    }
    for (auto &subGraph : subGraphs) {
        subGraph->stopCapturing();
        if (subGraph->isMutableCommandList() && settings.forkPolicy == GraphInstatiateSettings::ForkPolicyFlat) {
            this->enableMutableCommandList();
        }
    }
}

ze_result_t Graph::pauseCapturing() {
    if (nullptr == this->captureSrc) {
        return ZE_RESULT_ERROR_COMMAND_LIST_NOT_CAPTURING;
    }

    if (this->captureSrc->getGraphCaptureTarget() != this) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    this->setCaptureTargetRecursively(false);
    this->setRecordedSignalsRecursively(false);

    return ZE_RESULT_SUCCESS;
}

ze_result_t Graph::resumeCapturing() {
    if (nullptr == this->captureSrc) {
        return ZE_RESULT_ERROR_COMMAND_LIST_NOT_CAPTURING;
    }

    if (this->captureSrc->getGraphCaptureTarget() != nullptr) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    this->setCaptureTargetRecursively(true);
    this->setRecordedSignalsRecursively(true);
    return ZE_RESULT_SUCCESS;
}

auto GraphNode::updateKernelArgument(const ClosureExternalStorage::KernelArguments &storedKernelArguments, const void *argValue, size_t argSize, uint32_t argIndex) -> ze_result_t {
    const auto &entry = this->getCurrentKernelEntry();
    UNRECOVERABLE_IF(nullptr == entry.kernel);
    if (ClosureExternalStorage::invalidKernelArgumentsId == entry.argumentsId) {
        return entry.kernel->setArgumentValue(argIndex, argSize, argValue);
    }
    const auto &explicitArgs = entry.kernel->getKernelDescriptor().payloadMappings.explicitArgs;
    if (argIndex >= explicitArgs.size()) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }
    return CommandList::setKernelStateArgument(explicitArgs[argIndex], storedKernelArguments[argIndex], argSize, argValue);
}

auto GraphNode::getCurrentKernelArguments() -> CurrentKernelArguments {
    auto &entry = this->getCurrentKernelEntry();
    UNRECOVERABLE_IF(nullptr == entry.kernel);
    const auto &explicitArgs = entry.kernel->getKernelDescriptor().payloadMappings.explicitArgs;
    const auto numKernelArguments = static_cast<uint32_t>(explicitArgs.size());
    CurrentKernelArguments currentArguments;
    currentArguments.reserve(numKernelArguments);
    if (ClosureExternalStorage::invalidKernelArgumentsId == entry.argumentsId) {
        if (entry.immediateValueBuffers.empty()) {
            entry.immediateValueBuffers.resize(numKernelArguments);
        }
        for (uint32_t argIndex = 0u; argIndex < numKernelArguments; ++argIndex) {
            currentArguments.push_back(entry.kernel->getArgumentValue(argIndex, entry.immediateValueBuffers[argIndex]));
        }
        return currentArguments;
    }
    const auto storedArguments = this->getStoredKernelArguments();
    for (uint32_t argIndex = 0u; argIndex < numKernelArguments; ++argIndex) {
        const auto &argDescriptor = explicitArgs[argIndex];
        if (L0::MCL::isSlmKernelArgument(argDescriptor)) {
            currentArguments.push_back({nullptr, *static_cast<const size_t *>(storedArguments[argIndex])});
        } else {
            currentArguments.push_back({storedArguments[argIndex], argDescriptor.getTraits().argByValSize});
        }
    }
    return currentArguments;
}

auto GraphNode::addKernelEntry(ze_kernel_handle_t userKernel, const ze_group_count_t &groupCount) -> void {
    auto &entry = this->kernelEntries.emplace_back();
    entry.userKernel = userKernel;
    entry.ownedKernel = static_cast<KernelImp *>(Kernel::fromHandle(userKernel))->makeDependentClone();
    entry.kernel = entry.ownedKernel.get();
    entry.groupCount = groupCount;
}

auto GraphNode::initializeGroupKernelEntriesWithArguments() -> void {
    UNRECOVERABLE_IF(nullptr == this->externalStorage);
    for (size_t entryIndex = appendedKernelEntryIndex + 1u; entryIndex < this->kernelEntries.size(); ++entryIndex) {
        auto &entry = this->kernelEntries[entryIndex];
        const auto &explicitArgs = entry.kernel->getKernelDescriptor().payloadMappings.explicitArgs;
        entry.argumentsId = this->externalStorage->registerKernelArguments(std::span(explicitArgs.begin(), explicitArgs.end()), nullptr);
        const auto kernelGroupSize = entry.kernel->getGroupSize();
        entry.groupSize = ze_group_size_t{kernelGroupSize[0], kernelGroupSize[1], kernelGroupSize[2]};
    }
}

auto GraphNode::getKernelEntryClones() const -> std::vector<ze_kernel_handle_t> {
    std::vector<ze_kernel_handle_t> clones;
    clones.reserve(this->kernelEntries.size());
    for (const auto &entry : this->kernelEntries) {
        clones.push_back(entry.kernel->toHandle());
    }
    return clones;
}

auto GraphNode::findKernelEntryIndex(ze_kernel_handle_t userKernel) const -> std::optional<uint32_t> {
    for (uint32_t entryIndex = 0u; entryIndex < this->kernelEntries.size(); ++entryIndex) {
        if (userKernel == this->kernelEntries[entryIndex].userKernel) {
            return entryIndex;
        }
    }
    return std::nullopt;
}

auto Graph::getNodes(uint32_t *pGraphNodesCount, ze_graph_node_handle_t *phGraphNodes) -> ze_result_t {
    if (false == this->mutableGraph) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }
    if (false == this->closed()) {
        return ZE_RESULT_NOT_READY;
    }

    const auto graphNodesCount = static_cast<uint32_t>(this->graphNodes->size());
    if (0U == *pGraphNodesCount) {
        *pGraphNodesCount = graphNodesCount;
        return ZE_RESULT_SUCCESS;
    }

    *pGraphNodesCount = std::min(*pGraphNodesCount, graphNodesCount);
    if (nullptr != phGraphNodes) {
        for (uint32_t i = 0U; i < *pGraphNodesCount; ++i) {
            phGraphNodes[i] = (*this->graphNodes)[i]->toHandle();
        }
    }
    return ZE_RESULT_SUCCESS;
}

auto Graph::updateNodes(uint32_t numNodes, ze_graph_node_handle_t *phNodes, const void **ppUpdateDescs) -> ze_result_t {
    if (false == this->mutableGraph) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }
    if (false == this->closed()) {
        return ZE_RESULT_NOT_READY;
    }

    const auto getNodeKernel = [](const GraphNode &graphNode) -> const KernelImp * {
        return graphNode.getKernel();
    };
    const auto validationResult = validateGraphNodesUpdate(this->getGraphNodes(), numNodes, phNodes, ppUpdateDescs, this->nodeUpdatePlans, getNodeKernel);
    if (ZE_RESULT_SUCCESS != validationResult) {
        return validationResult;
    }

    for (uint32_t i = 0U; i < numNodes; ++i) {
        auto result = applyGraphNodeUpdateDescriptors(*GraphNode::fromHandle(phNodes[i]), this->nodeUpdatePlans[i], ppUpdateDescs[i]);
        if (ZE_RESULT_SUCCESS != result) {
            return result;
        }
    }
    return ZE_RESULT_SUCCESS;
}

void Graph::tryJoinOnNextCommand(L0::CommandList &childCmdList, L0::Event &joinEvent) {
    // A fork is always registered in the direct parent graph of the forked (child) command list.
    // For a direct join, that parent is 'this'. Transitive joins additionally allow the join event
    // to be awaited by any other command list in the same capture session (an ancestor, or a
    // sibling that itself joins back towards the primary command list), so the fork is resolved on
    // its owning parent graph rather than assuming the awaiting graph 'this' is that parent.
    auto *childGraph = childCmdList.getGraphCaptureTarget();
    if (nullptr == childGraph) {
        return; // the signalling command list is no longer capturing, so it cannot be an unjoined fork
    }
    auto *forkOwner = (nullptr != childGraph->parentGraph) ? childGraph->parentGraph : this;

    auto forkInfo = forkOwner->unjoinedForks.find(&childCmdList);
    if (forkOwner->unjoinedForks.end() == forkInfo) {
        return;
    }

    ForkJoinInfo forkJoinInfo = {};
    forkJoinInfo.forkSignalCommandId = forkInfo->second.forkSignalCommandId;
    forkJoinInfo.forkEvent = forkInfo->second.forkEvent;
    forkJoinInfo.forkEventExternal = forkInfo->second.forkEventExternal;
    forkJoinInfo.joinWaitCommandId = static_cast<CapturedCommandId>(this->recordedApiCommands.size());
    forkJoinInfo.joinEvent = &joinEvent;
    forkJoinInfo.joinEventExternal = joinEvent.isExternalEvent();
    forkJoinInfo.joiningGraph = this;
    forkJoinInfo.forkDestiny = childGraph;
    auto joinRecordedSignal = forkJoinInfo.forkDestiny->recordedSignals.find(joinEvent.toHandle());
    UNRECOVERABLE_IF(forkJoinInfo.forkDestiny->recordedSignals.end() == joinRecordedSignal);
    forkJoinInfo.joinSignalCommandId = joinRecordedSignal->second;
    forkOwner->potentialJoins[&childCmdList] = forkJoinInfo;
}

void Graph::forkTo(L0::CommandList &childCmdList, Graph *&child, L0::Event &forkEvent) {
    UNRECOVERABLE_IF(child || childCmdList.getGraphCaptureTarget()); // should not be capturing already
    child = new Graph(this->ctx, {.preallocated = false, .mutableGraph = this->mutableGraph, .launchKernelImplicitNodes = this->launchKernelImplicitNodes}, this->orderedCommands.share(), this->graphNodes.share());
    child->parentGraph = this;
    child->startCapturingFrom(childCmdList, true);
    childCmdList.setGraphCaptureTarget(child);
    this->subGraphs.push_back(child);

    auto forkEventInfo = this->recordedSignals.find(forkEvent.toHandle());
    UNRECOVERABLE_IF(this->recordedSignals.end() == forkEventInfo);
    this->unjoinedForks[&childCmdList] = ForkInfo{.forkSignalCommandId = forkEventInfo->second,
                                                  .forkEvent = &forkEvent,
                                                  .forkEventExternal = forkEvent.isExternalEvent()};
}

ze_result_t Graph::addInternalEventForNextCommand(L0::Event &event) {
    return this->getInternalEvents().addInternalEvent(&event, this->ctx->toHandle());
}

void Graph::registerSignallingEventFromPreviousCommand(L0::Event &event) {
    const auto &rootInternalEvents = this->getRootGraph()->internalEvents;
    auto &entry = rootInternalEvents->getEntry(event.toHandle());
    entry.signalFrom = this->captureSrc;
    entry.paused = false;
    event.setRecordedSignalEntry(std::shared_ptr<const GraphInternalEventEntry>(rootInternalEvents, &entry));
    event.setIsSignalledAsGraphInternalEvent(true);
    this->recordedSignals[event.toHandle()] = static_cast<CapturedCommandId>(this->recordedApiCommands.size() - 1);
}

void Graph::unregisterSignallingEvents() {
    auto &internalEvents = this->getInternalEvents();
    for (const auto &recordedSignal : this->recordedSignals) {
        internalEvents.setSignalFrom(recordedSignal.first, nullptr);
    }
}

ze_result_t GraphInternalEvents::addInternalEvent(L0::Event *originalEvent, ze_context_handle_t hContext) {
    if (false == isInternalEventDependency(originalEvent)) {
        return ZE_RESULT_SUCCESS;
    }
    if (nullptr != getInternal(originalEvent)) {
        return ZE_RESULT_SUCCESS;
    }

    auto *device = originalEvent->getDevice();
    ze_event_counter_based_desc_t internalDesc = {
        .stype = ZE_STRUCTURE_TYPE_EVENT_COUNTER_BASED_DESC,
        .flags = originalEvent->getCounterBasedFlags()};
    if (originalEvent->hasKernelMappedTsCapability) {
        internalDesc.flags |= ZE_EVENT_COUNTER_BASED_FLAG_HOST_TIMESTAMP;
    } else if (originalEvent->isEventTimestampFlagSet()) {
        internalDesc.flags |= ZE_EVENT_COUNTER_BASED_FLAG_DEVICE_TIMESTAMP;
    }
    originalEvent->getSignalScope(&internalDesc.signal);
    originalEvent->getWaitScope(&internalDesc.wait);

    ze_event_handle_t hInternalEvent = nullptr;
    auto result = L0::Event::counterBasedCreate(hContext, device->toHandle(), &internalDesc, &hInternalEvent);
    if (ZE_RESULT_SUCCESS != result) {
        return result;
    }

    {
        std::lock_guard lock(entriesMutex);
        this->entries[originalEvent].internalEvent = L0::Event::fromHandle(hInternalEvent);
    }

    return ZE_RESULT_SUCCESS;
}

void handleExternalCbSignalEvent(L0::Event *event, ClosureInstantiateContext &instantiateContext) {
    if ((nullptr == instantiateContext.cbEventInfoContainer) || (nullptr == event)) {
        return;
    }

    if (event->isExternalForCurrentSignal()) {
        instantiateContext.cbEventInfoContainer->addSignalCbEventInfo(event, instantiateContext.executorCommandList, event->getApiRequiredGraphExternalEvent());
        instantiateContext.storedCbEventState.restoreToEvent(event);
    } else {
        instantiateContext.cbEventInfoContainer->retainTimestampNodes(event->getInOrderExecEventHelper());
    }
}

bool isExternalWaitEventPresent(uint32_t numWaitEvents,
                                ze_event_handle_t *phWaitEvents,
                                const ClosureInstantiateContext &instantiateContext,
                                bool apiRequiredExternalFlag) {
    if (nullptr == instantiateContext.cbEventInfoContainer) {
        return false;
    }

    bool isExternalEventPresent = apiRequiredExternalFlag;
    for (uint32_t i = 0; i < numWaitEvents; ++i) {
        auto event = L0::Event::fromHandle(phWaitEvents[i]);
        isExternalEventPresent |= event->isExternalEvent();
    }
    return isExternalEventPresent;
}

void registerExternalCbWaitEvents(uint32_t numWaitEvents,
                                  ze_event_handle_t *phWaitEvents,
                                  ClosureInstantiateContext &instantiateContext,
                                  L0::CommandList *executionTarget,
                                  bool externalWaitEventPresent,
                                  uint64_t commandId) {
    if ((false == externalWaitEventPresent) || (nullptr == instantiateContext.cbEventInfoContainer)) {
        return;
    }

    if (ExecutableGraphNodeCommand::invalidCommandId == commandId) {
        static_cast<L0::MCL::MutableCommandList *>(executionTarget->asMutable())->getNextCommandIdForGraphNode(ZE_MUTABLE_GRAPH_NODE_EXP_FLAG_WAIT_EVENTS, 0, nullptr, &commandId);
    }

    instantiateContext.cbEventInfoContainer->addWaitCbEventsInfo(numWaitEvents, phWaitEvents, commandId, executionTarget);
}

void handleExternalCbWaitEvents(uint32_t numWaitEvents,
                                ze_event_handle_t *phWaitEvents,
                                ClosureInstantiateContext &instantiateContext,
                                L0::CommandList *executionTarget,
                                bool apiRequiredExternalFlag) {
    const bool externalWaitEventPresent = isExternalWaitEventPresent(numWaitEvents, phWaitEvents, instantiateContext, apiRequiredExternalFlag);
    registerExternalCbWaitEvents(numWaitEvents, phWaitEvents, instantiateContext, executionTarget, externalWaitEventPresent, ExecutableGraphNodeCommand::invalidCommandId);
}

ze_result_t handleGraphNodeCommandWithExternalCbWaitEvents(ze_graph_node_handle_t graphNodeHandle,
                                                           uint32_t numWaitEvents,
                                                           ze_event_handle_t *phWaitEvents,
                                                           ClosureInstantiateContext &instantiateContext,
                                                           L0::CommandList *executionTarget) {
    const bool externalWaitEventPresent = isExternalWaitEventPresent(numWaitEvents, phWaitEvents, instantiateContext, false);
    uint64_t commandId = ExecutableGraphNodeCommand::invalidCommandId;
    if ((nullptr != graphNodeHandle) && (nullptr != instantiateContext.nodeCommands)) {
        const auto graphNode = GraphNode::fromHandle(graphNodeHandle);
        ze_mutable_graph_node_exp_flags_t nodeFlags = graphNode->getFlags();
        if ((0u != nodeFlags) && externalWaitEventPresent) {
            nodeFlags |= ZE_MUTABLE_GRAPH_NODE_EXP_FLAG_WAIT_EVENTS;
        }
        auto mutableCommandList = static_cast<L0::MCL::MutableCommandList *>(executionTarget->asMutable());
        std::vector<ze_kernel_handle_t> kernelGroupClones;
        if (0u != (graphNode->getEffectiveFlags() & ZE_MUTABLE_GRAPH_NODE_EXP_FLAG_KERNEL_INSTRUCTION)) {
            kernelGroupClones = graphNode->getKernelEntryClones();
        }
        if (auto ret = mutableCommandList->getNextCommandIdForGraphNode(nodeFlags, static_cast<uint32_t>(kernelGroupClones.size()), kernelGroupClones.data(), &commandId); ZE_RESULT_SUCCESS != ret) {
            return ret;
        }
        UNRECOVERABLE_IF(graphNode->getIndex() >= instantiateContext.nodeCommands->size());
        (*instantiateContext.nodeCommands)[graphNode->getIndex()] = {commandId, executionTarget};
    }
    registerExternalCbWaitEvents(numWaitEvents, phWaitEvents, instantiateContext, executionTarget, externalWaitEventPresent, commandId);
    return ZE_RESULT_SUCCESS;
}

ExternalCbEventInfoContainer::~ExternalCbEventInfoContainer() {
    for (auto &info : signalEventStorage) {
        info.inOrderExecEventHelper.takeTimestampNodes(info.previousAppendInstantiationNodes);
        for (auto node : info.previousAppendInstantiationNodes) {
            node->returnTag(); // drops graph's reference only, event's reference (if attached) is dropped on its re-signal/destroy
        }
        info.previousAppendInstantiationNodes.clear();
    }
    for (auto node : retainedTimestampNodes) {
        node->returnTag();
    }
}

void ExternalCbEventInfoContainer::retainTimestampNodes(const NEO::InOrderExecEventHelper &eventHelper) {
    for (size_t i = 0; i < eventHelper.getTimestampNodesCount(); i++) {
        auto node = eventHelper.getTimestampNode(i);
        node->incRefCount();
        retainedTimestampNodes.push_back(node);
    }
    for (size_t i = 0; i < eventHelper.getAdditionalTimestampNodesCount(); i++) {
        auto node = eventHelper.getAdditionalTimestampNode(i);
        node->incRefCount();
        retainedTimestampNodes.push_back(node);
    }
}

void ExternalCbEventInfoContainer::attachExternalCbSignalEventsToExecutableGraph() {
    for (auto &info : signalEventStorage) {
        auto &eventHelper = info.event->getInOrderExecEventHelper();
        // attach graph timestamp nodes, but only if the event changed its ownership from the graph
        if (false == hasSameTimestampNodes(eventHelper, info.inOrderExecEventHelper)) {
            info.event->resetInOrderTimestampNode(nullptr, 0);
            info.event->resetAdditionalTimestampNode(nullptr, 0, true);
            attachGraphTimestampNodes(eventHelper, info.inOrderExecEventHelper);
        }
        // attach to internal command lists (mcl) references
        info.event->updateInOrdeState(info.inOrderExecEventHelper);
        // attach to icl/queue patch preamble which is a part of external event
        auto &currentPreambleData = getPreambleData(info.executorCommandList);
        eventHelper.assignPatchPreambleData(currentPreambleData.counter(),
                                            currentPreambleData.hostAddress(),
                                            currentPreambleData.hostGpuAddress(),
                                            currentPreambleData.hostAllocation(),
                                            currentPreambleData.deviceGpuAddress(),
                                            currentPreambleData.deviceAllocation());
        info.event->setApiRequiredGraphExternalEvent(info.apiRequiredSignalEvent);
        info.event->setCbEventWithProfiling(info.cbEventWithProfiling);
        PRINT_STRING(NEO::debugManager.flags.PrintGraphData.get(), stderr,
                     "GRAPH attach signal event %p"
                     " cb devGpuAddr: %" PRIx64
                     " cb counter: %" PRIu64
                     " patch devGpuAddr: %" PRIx64
                     " patch counter: %" PRIu64
                     " patch host addr %p"
                     " external create %d,"
                     " external flag %d"
                     " cbEventWithProfiling %d\n",
                     info.event,
                     (eventHelper.getBaseDeviceAddress() + info.event->getInOrderAllocationOffset()),
                     eventHelper.getEventData()->counterValue,
                     currentPreambleData.deviceGpuAddress(),
                     currentPreambleData.counter(),
                     currentPreambleData.hostAddress(),
                     info.event->isExternalEvent(),
                     info.apiRequiredSignalEvent,
                     info.cbEventWithProfiling);
    }
}

void ExternalCbEventInfoContainer::finalizeExecutorContainer() {
    // this function prepares patch preamble storage for patch preamble data for a given signal event
    // later it is filled by updateExecutorContainer() and event is initialized in attachExternalCbSignalEventsToExecutableGraph()
    for (auto &info : signalEventStorage) {
        auto it = getExecutorInfo(info.executorCommandList);
        if (it != executorStorage.end()) {
            *it = {0, nullptr, 0, nullptr, 0, nullptr, info.executorCommandList};
        } else {
            executorStorage.push_back({0, nullptr, 0, nullptr, 0, nullptr, info.executorCommandList});
        }
        // also needs to clear the internal flags
        if (info.apiRequiredSignalEvent) {
            info.event->setIsSignalledAsGraphInternalEvent(false);
        }
    }
}

void ExternalCbEventInfoContainer::updateExecutorContainer(L0::CommandList *currentRoot, PatchPreambleDataContainer &patchPreambleCrossSyncs) {
    uint64_t *hostAddress = nullptr;
    uint64_t counter = 0;
    uint64_t hostGpuAddress = 0;
    uint64_t deviceGpuAddress = 0;
    NEO::GraphicsAllocation *hostAllocation = nullptr;
    NEO::GraphicsAllocation *deviceAllocation = nullptr;
    // for specific conditions, patch preamble data is gathered for all command list and should be delivered via dedicated container
    PatchPreambleDataContainer *container = nullptr;
    if (patchPreambleCrossSyncs.size() > 0) {
        container = &patchPreambleCrossSyncs;
    }

    // executors (immediate command lists) must be correlated with current execution and its patch preamble counter
    // read patch preamble counter from them into dedicated container
    for (auto &elem : executorStorage) {
        L0::CommandList *currentKey = elem.key;
        if (currentKey == nullptr) {
            if (container != nullptr) {
                auto it = getExecutorInfo(container, currentRoot);
                UNRECOVERABLE_IF(it == container->end());
                counter = it->counter();
                hostAddress = it->hostAddress();
                hostGpuAddress = it->hostGpuAddress();
                hostAllocation = it->hostAllocation();
                deviceGpuAddress = it->deviceGpuAddress();
                deviceAllocation = it->deviceAllocation();
            } else {
                currentRoot->getPatchPreambleFullData(counter, hostAddress, hostGpuAddress, hostAllocation, deviceGpuAddress, deviceAllocation);
            }
        } else {
            if (container != nullptr) {
                auto it = getExecutorInfo(container, currentKey);
                UNRECOVERABLE_IF(it == container->end());
                counter = it->counter();
                hostAddress = it->hostAddress();
                hostGpuAddress = it->hostGpuAddress();
                hostAllocation = it->hostAllocation();
                deviceGpuAddress = it->deviceGpuAddress();
                deviceAllocation = it->deviceAllocation();
            } else {
                currentKey->getPatchPreambleFullData(counter, hostAddress, hostGpuAddress, hostAllocation, deviceGpuAddress, deviceAllocation);
            }
        }
        elem = {counter, hostAddress, hostGpuAddress, hostAllocation, deviceGpuAddress, deviceAllocation, currentKey};
    }
}

void ExternalCbEventInfoContainer::refreshExternalCbWaitEvents() {
    for (auto &info : waitEventsContainer) {
        static_cast<L0::MCL::MutableCommandList *>(info.executor->asMutable())->updateMutableCommandWaitEvents(info.commandId, static_cast<uint32_t>(info.waitEvents.size()), info.waitEvents.data());
    }
}

void ExternalCbEventInfoContainer::commitMclForExternalCbWaitEvents() {
    for (auto &mcl : waitEventMclContainer) {
        mcl->close();
    }
}

ClosureExternalStorage::~ClosureExternalStorage() = default;

CapturedLaunchKernelState::~CapturedLaunchKernelState() {
    CommandList::freeClonedAppendKernelExtensions(this->clonedPNext);
}

void updateGraphNodeReferences(ze_graph_node_handle_t graphNodeHandle, ze_group_count_t *groupCounts, ze_group_size_t *groupSizes) {
    auto graphNode = GraphNode::fromHandle(graphNodeHandle);
    graphNode->setGroupCounts(groupCounts);
    graphNode->setGroupSizes(groupSizes);
}

ze_result_t Closure<CaptureApi::zeCommandListAppendMemoryCopy>::instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const {
    auto eventParams = getEffectiveEventParams<CaptureApi::zeCommandListAppendMemoryCopy>(apiArgs, indirectArgs, externalStorage, enforcedEvents, instantiateContext, {false, false});
    handleExternalCbWaitEvents(eventParams.numWaitEvents, eventParams.phWaitEvents, instantiateContext, executionTarget, false);
    auto result = zeCommandListAppendMemoryCopy(resolveExecutionTargetForInstantiate(executionTarget, apiArgs.hCommandList), apiArgs.dstptr, apiArgs.srcptr, apiArgs.size, eventParams.hSignalEvent, eventParams.numWaitEvents, eventParams.phWaitEvents);
    handleExternalCbSignalEvent(L0::Event::fromHandle(eventParams.hSignalEvent), instantiateContext);
    return result;
}

ze_result_t Closure<CaptureApi::zeCommandListAppendBarrier>::instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const {
    auto eventParams = getEffectiveEventParams<CaptureApi::zeCommandListAppendBarrier>(apiArgs, indirectArgs, externalStorage, enforcedEvents, instantiateContext, {false, false});
    handleExternalCbWaitEvents(eventParams.numWaitEvents, eventParams.phWaitEvents, instantiateContext, executionTarget, false);
    auto result = zeCommandListAppendBarrier(resolveExecutionTargetForInstantiate(executionTarget, apiArgs.hCommandList), eventParams.hSignalEvent, eventParams.numWaitEvents, eventParams.phWaitEvents);
    handleExternalCbSignalEvent(L0::Event::fromHandle(eventParams.hSignalEvent), instantiateContext);
    return result;
}

ze_result_t Closure<CaptureApi::zeCommandListAppendWaitOnEvents>::instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const {
    auto eventParams = getEffectiveEventParams<CaptureApi::zeCommandListAppendWaitOnEvents>(apiArgs, indirectArgs, externalStorage, enforcedEvents, instantiateContext, {false, false});
    handleExternalCbWaitEvents(eventParams.numWaitEvents, eventParams.phWaitEvents, instantiateContext, executionTarget, false);
    return zeCommandListAppendWaitOnEvents(resolveExecutionTargetForInstantiate(executionTarget, apiArgs.hCommandList), eventParams.numWaitEvents, eventParams.phWaitEvents);
}

Closure<CaptureApi::zeCommandListAppendWaitOnEventsWithParameters>::IndirectArgs::IndirectArgs(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : IndirectArgsWithWaitEvents(apiArgs, externalStorage) {
    externalStorage.lastResult = CommandList::cloneAppendEventExtensions(reinterpret_cast<const ze_base_desc_t *>(apiArgs.pNext), this->clonedPNext);

    CmdListWaitEventParameters waitEventParams{};
    L0::CommandList::obtainWaitEventParamsFromExtensions(static_cast<const ze_base_desc_t *>(apiArgs.pNext), waitEventParams);
    this->isGraphExternalFlagSet = waitEventParams.apiRequestForGraphExternal;
}

auto Closure<CaptureApi::zeCommandListAppendWaitOnEventsWithParameters>::IndirectArgs::operator=(IndirectArgs &&other) noexcept -> IndirectArgs & {
    if (this != &other) {
        IndirectArgsWithWaitEvents::operator=(std::move(static_cast<IndirectArgsWithWaitEvents &>(other)));
        CommandList::freeClonedAppendEventExtensions(this->clonedPNext);
        clonedPNext = std::exchange(other.clonedPNext, nullptr);
        isGraphExternalFlagSet = other.isGraphExternalFlagSet;
    }
    return *this;
}

Closure<CaptureApi::zeCommandListAppendWaitOnEventsWithParameters>::IndirectArgs::~IndirectArgs() {
    CommandList::freeClonedAppendEventExtensions(this->clonedPNext);
}

ze_result_t Closure<CaptureApi::zeCommandListAppendWaitOnEventsWithParameters>::instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const {
    auto eventParams = getEffectiveEventParams<CaptureApi::zeCommandListAppendWaitOnEventsWithParameters>(apiArgs, indirectArgs, externalStorage, enforcedEvents, instantiateContext, {false, indirectArgs.isGraphExternalFlagSet});

    handleExternalCbWaitEvents(eventParams.numWaitEvents, eventParams.phWaitEvents, instantiateContext, executionTarget, indirectArgs.isGraphExternalFlagSet);
    return zeCommandListAppendWaitOnEventsWithParameters(resolveExecutionTargetForInstantiate(executionTarget, apiArgs.hCommandList), indirectArgs.clonedPNext, eventParams.numWaitEvents, eventParams.phWaitEvents);
}

ze_result_t Closure<CaptureApi::zeCommandListAppendWriteGlobalTimestamp>::instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const {
    auto eventParams = getEffectiveEventParams<CaptureApi::zeCommandListAppendWriteGlobalTimestamp>(apiArgs, indirectArgs, externalStorage, enforcedEvents, instantiateContext, {false, false});
    handleExternalCbWaitEvents(eventParams.numWaitEvents, eventParams.phWaitEvents, instantiateContext, executionTarget, false);
    auto result = zeCommandListAppendWriteGlobalTimestamp(resolveExecutionTargetForInstantiate(executionTarget, apiArgs.hCommandList), apiArgs.dstptr, eventParams.hSignalEvent, eventParams.numWaitEvents, eventParams.phWaitEvents);
    handleExternalCbSignalEvent(L0::Event::fromHandle(eventParams.hSignalEvent), instantiateContext);
    return result;
}

ze_result_t Closure<CaptureApi::zeCommandListAppendMemoryRangesBarrier>::instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const {
    auto eventParams = getEffectiveEventParams<CaptureApi::zeCommandListAppendMemoryRangesBarrier>(apiArgs, indirectArgs, externalStorage, enforcedEvents, instantiateContext, {false, false});
    handleExternalCbWaitEvents(eventParams.numWaitEvents, eventParams.phWaitEvents, instantiateContext, executionTarget, false);
    auto result = zeCommandListAppendMemoryRangesBarrier(resolveExecutionTargetForInstantiate(executionTarget, apiArgs.hCommandList), apiArgs.numRanges, getOptionalData(indirectArgs.rangeSizes), const_cast<const void **>(getOptionalData(indirectArgs.ranges)),
                                                         eventParams.hSignalEvent, eventParams.numWaitEvents, eventParams.phWaitEvents);
    handleExternalCbSignalEvent(L0::Event::fromHandle(eventParams.hSignalEvent), instantiateContext);
    return result;
}

ze_result_t Closure<CaptureApi::zeCommandListAppendMemoryFill>::instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const {
    auto eventParams = getEffectiveEventParams<CaptureApi::zeCommandListAppendMemoryFill>(apiArgs, indirectArgs, externalStorage, enforcedEvents, instantiateContext, {false, false});
    handleExternalCbWaitEvents(eventParams.numWaitEvents, eventParams.phWaitEvents, instantiateContext, executionTarget, false);
    auto result = zeCommandListAppendMemoryFill(resolveExecutionTargetForInstantiate(executionTarget, apiArgs.hCommandList), apiArgs.ptr, getOptionalData(indirectArgs.pattern), apiArgs.patternSize, apiArgs.size,
                                                eventParams.hSignalEvent, eventParams.numWaitEvents, eventParams.phWaitEvents);
    handleExternalCbSignalEvent(L0::Event::fromHandle(eventParams.hSignalEvent), instantiateContext);
    return result;
}

ze_result_t Closure<CaptureApi::zeCommandListAppendMemoryCopyRegion>::instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const {
    auto eventParams = getEffectiveEventParams<CaptureApi::zeCommandListAppendMemoryCopyRegion>(apiArgs, indirectArgs, externalStorage, enforcedEvents, instantiateContext, {false, false});
    handleExternalCbWaitEvents(eventParams.numWaitEvents, eventParams.phWaitEvents, instantiateContext, executionTarget, false);
    auto result = zeCommandListAppendMemoryCopyRegion(resolveExecutionTargetForInstantiate(executionTarget, apiArgs.hCommandList), apiArgs.dstptr, externalStorage.getCopyRegion(indirectArgs.dstRegion), apiArgs.dstPitch, apiArgs.dstSlicePitch,
                                                      apiArgs.srcptr, externalStorage.getCopyRegion(indirectArgs.srcRegion), apiArgs.srcPitch, apiArgs.srcSlicePitch,
                                                      eventParams.hSignalEvent, eventParams.numWaitEvents, eventParams.phWaitEvents);
    handleExternalCbSignalEvent(L0::Event::fromHandle(eventParams.hSignalEvent), instantiateContext);
    return result;
}

ze_result_t Closure<CaptureApi::zeCommandListAppendMemoryCopyFromContext>::instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const {
    auto eventParams = getEffectiveEventParams<CaptureApi::zeCommandListAppendMemoryCopyFromContext>(apiArgs, indirectArgs, externalStorage, enforcedEvents, instantiateContext, {false, false});
    handleExternalCbWaitEvents(eventParams.numWaitEvents, eventParams.phWaitEvents, instantiateContext, executionTarget, false);
    auto result = zeCommandListAppendMemoryCopyFromContext(resolveExecutionTargetForInstantiate(executionTarget, apiArgs.hCommandList), apiArgs.dstptr, apiArgs.hContextSrc, apiArgs.srcptr, apiArgs.size,
                                                           eventParams.hSignalEvent, eventParams.numWaitEvents, eventParams.phWaitEvents);
    handleExternalCbSignalEvent(L0::Event::fromHandle(eventParams.hSignalEvent), instantiateContext);
    return result;
}

ze_result_t Closure<CaptureApi::zeCommandListAppendImageCopy>::instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const {
    auto eventParams = getEffectiveEventParams<CaptureApi::zeCommandListAppendImageCopy>(apiArgs, indirectArgs, externalStorage, enforcedEvents, instantiateContext, {false, false});
    handleExternalCbWaitEvents(eventParams.numWaitEvents, eventParams.phWaitEvents, instantiateContext, executionTarget, false);
    auto result = zeCommandListAppendImageCopy(resolveExecutionTargetForInstantiate(executionTarget, apiArgs.hCommandList), apiArgs.hDstImage, apiArgs.hSrcImage,
                                               eventParams.hSignalEvent, eventParams.numWaitEvents, eventParams.phWaitEvents);
    handleExternalCbSignalEvent(L0::Event::fromHandle(eventParams.hSignalEvent), instantiateContext);
    return result;
}

ze_result_t Closure<CaptureApi::zeCommandListAppendImageCopyRegion>::instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const {
    auto eventParams = getEffectiveEventParams<CaptureApi::zeCommandListAppendImageCopyRegion>(apiArgs, indirectArgs, externalStorage, enforcedEvents, instantiateContext, {false, false});
    handleExternalCbWaitEvents(eventParams.numWaitEvents, eventParams.phWaitEvents, instantiateContext, executionTarget, false);
    auto result = zeCommandListAppendImageCopyRegion(resolveExecutionTargetForInstantiate(executionTarget, apiArgs.hCommandList), apiArgs.hDstImage, apiArgs.hSrcImage, externalStorage.getImageRegion(indirectArgs.dstRegion), externalStorage.getImageRegion(indirectArgs.srcRegion),
                                                     eventParams.hSignalEvent, eventParams.numWaitEvents, eventParams.phWaitEvents);
    handleExternalCbSignalEvent(L0::Event::fromHandle(eventParams.hSignalEvent), instantiateContext);
    return result;
}

ze_result_t Closure<CaptureApi::zeCommandListAppendImageCopyToMemory>::instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const {
    auto eventParams = getEffectiveEventParams<CaptureApi::zeCommandListAppendImageCopyToMemory>(apiArgs, indirectArgs, externalStorage, enforcedEvents, instantiateContext, {false, false});
    handleExternalCbWaitEvents(eventParams.numWaitEvents, eventParams.phWaitEvents, instantiateContext, executionTarget, false);
    auto result = zeCommandListAppendImageCopyToMemory(resolveExecutionTargetForInstantiate(executionTarget, apiArgs.hCommandList),
                                                       apiArgs.dstptr,
                                                       apiArgs.hSrcImage,
                                                       externalStorage.getImageRegion(indirectArgs.srcRegion),
                                                       eventParams.hSignalEvent, eventParams.numWaitEvents, eventParams.phWaitEvents);
    handleExternalCbSignalEvent(L0::Event::fromHandle(eventParams.hSignalEvent), instantiateContext);
    return result;
}

ze_result_t Closure<CaptureApi::zeCommandListAppendImageCopyFromMemory>::instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const {
    auto eventParams = getEffectiveEventParams<CaptureApi::zeCommandListAppendImageCopyFromMemory>(apiArgs, indirectArgs, externalStorage, enforcedEvents, instantiateContext, {false, false});
    handleExternalCbWaitEvents(eventParams.numWaitEvents, eventParams.phWaitEvents, instantiateContext, executionTarget, false);
    auto result = zeCommandListAppendImageCopyFromMemory(resolveExecutionTargetForInstantiate(executionTarget, apiArgs.hCommandList),
                                                         apiArgs.hDstImage,
                                                         apiArgs.srcptr,
                                                         externalStorage.getImageRegion(indirectArgs.dstRegion),
                                                         eventParams.hSignalEvent, eventParams.numWaitEvents, eventParams.phWaitEvents);
    handleExternalCbSignalEvent(L0::Event::fromHandle(eventParams.hSignalEvent), instantiateContext);
    return result;
}

ze_result_t Closure<CaptureApi::zeCommandListAppendMemoryPrefetch>::instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &, ClosureInstantiateContext &, std::optional<EventParams>) const {
    return zeCommandListAppendMemoryPrefetch(resolveExecutionTargetForInstantiate(executionTarget, apiArgs.hCommandList),
                                             apiArgs.ptr,
                                             apiArgs.size);
}

ze_result_t Closure<CaptureApi::zeCommandListAppendMemAdvise>::instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &, ClosureInstantiateContext &, std::optional<EventParams>) const {
    return zeCommandListAppendMemAdvise(resolveExecutionTargetForInstantiate(executionTarget, apiArgs.hCommandList),
                                        apiArgs.hDevice,
                                        apiArgs.ptr,
                                        apiArgs.size,
                                        apiArgs.advice);
}

ze_result_t Closure<CaptureApi::zeCommandListAppendSignalEvent>::instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const {
    auto eventParams = getEffectiveEventParams<CaptureApi::zeCommandListAppendSignalEvent>(apiArgs, indirectArgs, externalStorage, enforcedEvents, instantiateContext, {false, false});
    auto result = zeCommandListAppendSignalEvent(resolveExecutionTargetForInstantiate(executionTarget, apiArgs.hCommandList), eventParams.hSignalEvent);
    handleExternalCbSignalEvent(L0::Event::fromHandle(eventParams.hSignalEvent), instantiateContext);
    return result;
}

Closure<CaptureApi::zeCommandListAppendSignalEventWithParameters>::IndirectArgs::IndirectArgs(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : EmptyIndirectArgs(apiArgs, externalStorage) {
    externalStorage.lastResult = CommandList::cloneAppendEventExtensions(static_cast<const ze_base_desc_t *>(apiArgs.pNext), this->clonedPNext);
    CmdListSignalEventParameters signalEventParams{};
    L0::CommandList::obtainSignalEventParamsFromExtensions(static_cast<const ze_base_desc_t *>(apiArgs.pNext), signalEventParams);
    this->isGraphExternalFlagSet = signalEventParams.apiRequestForGraphExternal;
}

auto Closure<CaptureApi::zeCommandListAppendSignalEventWithParameters>::IndirectArgs::operator=(IndirectArgs &&other) noexcept -> IndirectArgs & {
    if (this != &other) {
        EmptyIndirectArgs::operator=(std::move(static_cast<EmptyIndirectArgs &>(other)));
        CommandList::freeClonedAppendEventExtensions(this->clonedPNext);
        clonedPNext = std::exchange(other.clonedPNext, nullptr);
        isGraphExternalFlagSet = other.isGraphExternalFlagSet;
    }
    return *this;
}

Closure<CaptureApi::zeCommandListAppendSignalEventWithParameters>::IndirectArgs::~IndirectArgs() {
    CommandList::freeClonedAppendEventExtensions(this->clonedPNext);
}

ze_result_t Closure<CaptureApi::zeCommandListAppendSignalEventWithParameters>::instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const {
    auto eventParams = getEffectiveEventParams<CaptureApi::zeCommandListAppendSignalEventWithParameters>(apiArgs, indirectArgs, externalStorage, enforcedEvents, instantiateContext, {indirectArgs.isGraphExternalFlagSet, false});
    auto result = zeCommandListAppendSignalEventWithParameters(resolveExecutionTargetForInstantiate(executionTarget, apiArgs.hCommandList), indirectArgs.clonedPNext, eventParams.hSignalEvent);
    handleExternalCbSignalEvent(L0::Event::fromHandle(eventParams.hSignalEvent), instantiateContext);
    return result;
}

ze_result_t Closure<CaptureApi::zeCommandListAppendEventReset>::instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const {
    return zeCommandListAppendEventReset(resolveExecutionTargetForInstantiate(executionTarget, apiArgs.hCommandList), apiArgs.hEvent);
}

ze_result_t Closure<CaptureApi::zeCommandListAppendQueryKernelTimestamps>::instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const {
    auto eventParams = getEffectiveEventParams<CaptureApi::zeCommandListAppendQueryKernelTimestamps>(apiArgs, indirectArgs, externalStorage, enforcedEvents, instantiateContext, {false, false});
    handleExternalCbWaitEvents(eventParams.numWaitEvents, eventParams.phWaitEvents, instantiateContext, executionTarget, false);
    auto queryEvents = substituteEventList(indirectArgs.events, instantiateContext.internalEvents, false);
    auto result = zeCommandListAppendQueryKernelTimestamps(resolveExecutionTargetForInstantiate(executionTarget, apiArgs.hCommandList),
                                                           apiArgs.numEvents,
                                                           getOptionalData(queryEvents),
                                                           apiArgs.dstptr,
                                                           apiArgs.pOffsets,
                                                           eventParams.hSignalEvent, eventParams.numWaitEvents, eventParams.phWaitEvents);
    handleExternalCbSignalEvent(L0::Event::fromHandle(eventParams.hSignalEvent), instantiateContext);
    return result;
}

ze_result_t Closure<CaptureApi::zeCommandListAppendSignalExternalSemaphoreExt>::instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const {
    auto eventParams = getEffectiveEventParams<CaptureApi::zeCommandListAppendSignalExternalSemaphoreExt>(apiArgs, indirectArgs, externalStorage, enforcedEvents, instantiateContext, {false, false});
    handleExternalCbWaitEvents(eventParams.numWaitEvents, eventParams.phWaitEvents, instantiateContext, executionTarget, false);
    auto result = zeCommandListAppendSignalExternalSemaphoreExt(resolveExecutionTargetForInstantiate(executionTarget, apiArgs.hCommandList),
                                                                apiArgs.numSemaphores,
                                                                const_cast<ze_external_semaphore_ext_handle_t *>(getOptionalData(indirectArgs.semaphores)),
                                                                const_cast<ze_external_semaphore_signal_params_ext_t *>(&indirectArgs.signalParams),
                                                                eventParams.hSignalEvent, eventParams.numWaitEvents, eventParams.phWaitEvents);
    handleExternalCbSignalEvent(L0::Event::fromHandle(eventParams.hSignalEvent), instantiateContext);
    return result;
}

ze_result_t Closure<CaptureApi::zeCommandListAppendWaitExternalSemaphoreExt>::instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const {
    auto eventParams = getEffectiveEventParams<CaptureApi::zeCommandListAppendWaitExternalSemaphoreExt>(apiArgs, indirectArgs, externalStorage, enforcedEvents, instantiateContext, {false, false});
    handleExternalCbWaitEvents(eventParams.numWaitEvents, eventParams.phWaitEvents, instantiateContext, executionTarget, false);
    auto result = zeCommandListAppendWaitExternalSemaphoreExt(resolveExecutionTargetForInstantiate(executionTarget, apiArgs.hCommandList),
                                                              apiArgs.numSemaphores,
                                                              const_cast<ze_external_semaphore_ext_handle_t *>(getOptionalData(indirectArgs.semaphores)),
                                                              const_cast<ze_external_semaphore_wait_params_ext_t *>(&indirectArgs.waitParams),
                                                              eventParams.hSignalEvent, eventParams.numWaitEvents, eventParams.phWaitEvents);
    handleExternalCbSignalEvent(L0::Event::fromHandle(eventParams.hSignalEvent), instantiateContext);
    return result;
}

ze_result_t Closure<CaptureApi::zeCommandListAppendImageCopyToMemoryExt>::instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const {
    auto eventParams = getEffectiveEventParams<CaptureApi::zeCommandListAppendImageCopyToMemoryExt>(apiArgs, indirectArgs, externalStorage, enforcedEvents, instantiateContext, {false, false});
    handleExternalCbWaitEvents(eventParams.numWaitEvents, eventParams.phWaitEvents, instantiateContext, executionTarget, false);
    auto result = zeCommandListAppendImageCopyToMemoryExt(resolveExecutionTargetForInstantiate(executionTarget, apiArgs.hCommandList),
                                                          apiArgs.dstptr,
                                                          apiArgs.hSrcImage,
                                                          externalStorage.getImageRegion(indirectArgs.srcRegion),
                                                          apiArgs.destRowPitch,
                                                          apiArgs.destSlicePitch,
                                                          eventParams.hSignalEvent, eventParams.numWaitEvents, eventParams.phWaitEvents);
    handleExternalCbSignalEvent(L0::Event::fromHandle(eventParams.hSignalEvent), instantiateContext);
    return result;
}

ze_result_t Closure<CaptureApi::zeCommandListAppendImageCopyFromMemoryExt>::instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const {
    auto eventParams = getEffectiveEventParams<CaptureApi::zeCommandListAppendImageCopyFromMemoryExt>(apiArgs, indirectArgs, externalStorage, enforcedEvents, instantiateContext, {false, false});
    handleExternalCbWaitEvents(eventParams.numWaitEvents, eventParams.phWaitEvents, instantiateContext, executionTarget, false);
    auto result = zeCommandListAppendImageCopyFromMemoryExt(resolveExecutionTargetForInstantiate(executionTarget, apiArgs.hCommandList),
                                                            apiArgs.hDstImage,
                                                            apiArgs.srcptr,
                                                            externalStorage.getImageRegion(indirectArgs.dstRegion),
                                                            apiArgs.srcRowPitch,
                                                            apiArgs.srcSlicePitch,
                                                            eventParams.hSignalEvent, eventParams.numWaitEvents, eventParams.phWaitEvents);
    handleExternalCbSignalEvent(L0::Event::fromHandle(eventParams.hSignalEvent), instantiateContext);
    return result;
}

ze_result_t Closure<CaptureApi::zetCommandListAppendMetricStreamerMarker>::instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &, ClosureInstantiateContext &, std::optional<EventParams>) const {
    auto *target = resolveExecutionTargetForInstantiate(executionTarget, apiArgs.hCommandList);
    return target->appendMetricStreamerMarker(apiArgs.hMetricStreamer, apiArgs.value);
}

ze_result_t Closure<CaptureApi::zetCommandListAppendMetricQueryBegin>::instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &, ClosureInstantiateContext &, std::optional<EventParams>) const {
    auto *target = resolveExecutionTargetForInstantiate(executionTarget, apiArgs.hCommandList);
    return target->appendMetricQueryBegin(apiArgs.hMetricQuery);
}

ze_result_t Closure<CaptureApi::zetCommandListAppendMetricQueryEnd>::instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const {
    auto eventParams = getEffectiveEventParams<CaptureApi::zetCommandListAppendMetricQueryEnd>(apiArgs, indirectArgs, externalStorage, enforcedEvents, instantiateContext, {false, false});
    handleExternalCbWaitEvents(eventParams.numWaitEvents, eventParams.phWaitEvents, instantiateContext, executionTarget, false);
    auto *target = resolveExecutionTargetForInstantiate(executionTarget, apiArgs.hCommandList);
    auto result = target->appendMetricQueryEnd(apiArgs.hMetricQuery, eventParams.hSignalEvent, eventParams.numWaitEvents, eventParams.phWaitEvents);
    handleExternalCbSignalEvent(L0::Event::fromHandle(eventParams.hSignalEvent), instantiateContext);
    return result;
}

ze_result_t Closure<CaptureApi::zetCommandListAppendMetricMemoryBarrier>::instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &, ClosureInstantiateContext &, std::optional<EventParams>) const {
    auto *target = resolveExecutionTargetForInstantiate(executionTarget, apiArgs.hCommandList);
    return target->appendMetricMemoryBarrier();
}

ze_result_t Closure<CaptureApi::zetCommandListAppendMarkerExp>::instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &, ClosureInstantiateContext &, std::optional<EventParams>) const {
    return L0::metricAppendMarker(resolveExecutionTargetForInstantiate(executionTarget, apiArgs.hCommandList), apiArgs.hMetricGroup, apiArgs.value);
}

Closure<CaptureApi::zeCommandListAppendLaunchKernel>::IndirectArgs::IndirectArgs(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : IndirectArgsWithWaitEvents(apiArgs, externalStorage) {
    this->launchKernelArgs = *apiArgs.launchKernelArgs;
    auto kernel = static_cast<KernelImp *>(Kernel::fromHandle(apiArgs.kernelHandle));
    this->capturedKernel = kernel->makeDependentClone();
    externalStorage.lastResult = createImplicitLaunchKernelGraphNode(this->capturedLaunchKernelState, apiArgs.kernelHandle, this->capturedKernel.get(), this->launchKernelArgs, externalStorage);
}

ze_result_t Closure<CaptureApi::zeCommandListAppendLaunchKernel>::instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const {
    auto eventParams = getEffectiveEventParams<CaptureApi::zeCommandListAppendLaunchKernel>(apiArgs, indirectArgs, externalStorage, enforcedEvents, instantiateContext, {false, false});
    if (auto ret = handleGraphNodeCommandWithExternalCbWaitEvents(getGraphNodeHandle(this->indirectArgs.capturedLaunchKernelState.get()), eventParams.numWaitEvents, eventParams.phWaitEvents, instantiateContext, executionTarget); ZE_RESULT_SUCCESS != ret) {
        return ret;
    }
    auto *kernelHandle = this->indirectArgs.capturedKernel.get();
    auto result = zeCommandListAppendLaunchKernel(resolveExecutionTargetForInstantiate(executionTarget, this->apiArgs.hCommandList), kernelHandle, &this->getGroupCounts(), eventParams.hSignalEvent, eventParams.numWaitEvents, eventParams.phWaitEvents);
    handleExternalCbSignalEvent(L0::Event::fromHandle(eventParams.hSignalEvent), instantiateContext);
    return result;
}

Closure<CaptureApi::zeCommandListAppendLaunchCooperativeKernel>::IndirectArgs::IndirectArgs(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : IndirectArgsWithWaitEvents(apiArgs, externalStorage) {
    this->launchKernelArgs = *apiArgs.launchKernelArgs;
    auto kernel = static_cast<KernelImp *>(Kernel::fromHandle(apiArgs.kernelHandle));
    this->capturedKernel = kernel->makeDependentClone();
    externalStorage.lastResult = createImplicitLaunchKernelGraphNode(this->capturedLaunchKernelState, apiArgs.kernelHandle, this->capturedKernel.get(), this->launchKernelArgs, externalStorage);
}

ze_result_t Closure<CaptureApi::zeCommandListAppendLaunchCooperativeKernel>::instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const {
    auto eventParams = getEffectiveEventParams<CaptureApi::zeCommandListAppendLaunchCooperativeKernel>(apiArgs, indirectArgs, externalStorage, enforcedEvents, instantiateContext, {false, false});
    if (auto ret = handleGraphNodeCommandWithExternalCbWaitEvents(getGraphNodeHandle(this->indirectArgs.capturedLaunchKernelState.get()), eventParams.numWaitEvents, eventParams.phWaitEvents, instantiateContext, executionTarget); ZE_RESULT_SUCCESS != ret) {
        return ret;
    }
    auto *kernelHandle = this->indirectArgs.capturedKernel.get();
    auto result = zeCommandListAppendLaunchCooperativeKernel(resolveExecutionTargetForInstantiate(executionTarget, this->apiArgs.hCommandList), kernelHandle, &this->getGroupCounts(), eventParams.hSignalEvent, eventParams.numWaitEvents, eventParams.phWaitEvents);
    handleExternalCbSignalEvent(L0::Event::fromHandle(eventParams.hSignalEvent), instantiateContext);
    return result;
}

Closure<CaptureApi::zeCommandListAppendLaunchKernelIndirect>::IndirectArgs::IndirectArgs(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : IndirectArgsWithWaitEvents(apiArgs, externalStorage) {
    auto kernel = static_cast<KernelImp *>(Kernel::fromHandle(apiArgs.kernelHandle));
    this->capturedKernel = kernel->makeDependentClone();
}

ze_result_t Closure<CaptureApi::zeCommandListAppendLaunchKernelIndirect>::instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const {
    auto eventParams = getEffectiveEventParams<CaptureApi::zeCommandListAppendLaunchKernelIndirect>(apiArgs, indirectArgs, externalStorage, enforcedEvents, instantiateContext, {false, false});
    // Indirect launches reject mutable command IDs, so external waits keep their existing behavior.
    auto *kernelHandle = this->indirectArgs.capturedKernel.get();
    auto result = zeCommandListAppendLaunchKernelIndirect(resolveExecutionTargetForInstantiate(executionTarget, apiArgs.hCommandList), kernelHandle, apiArgs.launchArgsBuffer, eventParams.hSignalEvent, eventParams.numWaitEvents, eventParams.phWaitEvents);
    handleExternalCbSignalEvent(L0::Event::fromHandle(eventParams.hSignalEvent), instantiateContext);
    return result;
}

Closure<CaptureApi::zeCommandListAppendLaunchMultipleKernelsIndirect>::IndirectArgs::IndirectArgs(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : IndirectArgsWithWaitEvents(apiArgs, externalStorage) {
    this->capturedKernels.reserve(apiArgs.numKernels);
    for (uint32_t i{0U}; i < apiArgs.numKernels; ++i) {
        auto kernel = static_cast<KernelImp *>(Kernel::fromHandle(apiArgs.phKernels[i]));
        this->capturedKernels.emplace_back(kernel->makeDependentClone().release());
    }
}

ze_result_t Closure<CaptureApi::zeCommandListAppendLaunchMultipleKernelsIndirect>::instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const {
    auto eventParams = getEffectiveEventParams<CaptureApi::zeCommandListAppendLaunchMultipleKernelsIndirect>(apiArgs, indirectArgs, externalStorage, enforcedEvents, instantiateContext, {false, false});
    // Indirect launches reject mutable command IDs, so external waits keep their existing behavior.
    std::vector<ze_kernel_handle_t> phKernelClones(apiArgs.numKernels);
    for (uint32_t i{0U}; i < apiArgs.numKernels; ++i) {
        phKernelClones[i] = this->indirectArgs.capturedKernels[i].get();
    }
    auto result = zeCommandListAppendLaunchMultipleKernelsIndirect(resolveExecutionTargetForInstantiate(executionTarget, apiArgs.hCommandList), apiArgs.numKernels, phKernelClones.data(), apiArgs.pCountBuffer, apiArgs.launchArgsBuffer, eventParams.hSignalEvent, eventParams.numWaitEvents, eventParams.phWaitEvents);
    handleExternalCbSignalEvent(L0::Event::fromHandle(eventParams.hSignalEvent), instantiateContext);
    return result;
}

Closure<CaptureApi::zeCommandListAppendLaunchKernelWithParameters>::IndirectArgs::IndirectArgs(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : IndirectArgsWithWaitEvents(apiArgs, externalStorage), capturedLaunchKernelState(std::make_unique<CapturedLaunchKernelState>()) {
    this->groupCounts = *apiArgs.pGroupCounts;

    auto &state = *this->capturedLaunchKernelState;
    externalStorage.lastResult = CommandList::cloneAppendKernelExtensions(reinterpret_cast<const ze_base_desc_t *>(apiArgs.pNext), state.clonedPNext);
    if (externalStorage.lastResult == ZE_RESULT_SUCCESS) {
        copyKernelGroup(state);
        auto kernel = static_cast<KernelImp *>(Kernel::fromHandle(apiArgs.kernelHandle));
        this->capturedKernel = kernel->makeDependentClone();
        externalStorage.lastResult = createLaunchKernelGraphNode(apiArgs.pNext, state, apiArgs.kernelHandle, this->capturedKernel.get(), this->groupCounts, externalStorage);
    }
}

ze_result_t Closure<CaptureApi::zeCommandListAppendLaunchKernelWithParameters>::instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const {
    auto eventParams = getEffectiveEventParams<CaptureApi::zeCommandListAppendLaunchKernelWithParameters>(apiArgs, indirectArgs, externalStorage, enforcedEvents, instantiateContext, {false, false});
    if (auto ret = handleGraphNodeCommandWithExternalCbWaitEvents(this->indirectArgs.capturedLaunchKernelState->graphNodeHandle, eventParams.numWaitEvents, eventParams.phWaitEvents, instantiateContext, executionTarget); ZE_RESULT_SUCCESS != ret) {
        return ret;
    }
    const auto launchState = this->getCurrentLaunchState();
    auto result = zeCommandListAppendLaunchKernelWithParameters(resolveExecutionTargetForInstantiate(executionTarget, this->apiArgs.hCommandList), launchState.kernelHandle, &launchState.groupCounts, this->indirectArgs.capturedLaunchKernelState->clonedPNext, eventParams.hSignalEvent, eventParams.numWaitEvents, eventParams.phWaitEvents);
    handleExternalCbSignalEvent(L0::Event::fromHandle(eventParams.hSignalEvent), instantiateContext);
    return result;
}

auto Closure<CaptureApi::zeCommandListAppendLaunchKernelWithParameters>::getCurrentLaunchState() const -> CurrentLaunchState {
    if (const auto graphNodeHandle = this->indirectArgs.capturedLaunchKernelState->graphNodeHandle; nullptr != graphNodeHandle) {
        const auto graphNode = GraphNode::fromHandle(graphNodeHandle);
        return {graphNode->getKernel()->toHandle(), graphNode->getCurrentGroupCount()};
    }
    return {this->indirectArgs.capturedKernel.get(), this->indirectArgs.groupCounts};
}

Closure<CaptureApi::zeCommandListAppendLaunchKernelWithArguments>::IndirectArgs::IndirectArgs(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : IndirectArgsWithWaitEvents(apiArgs, externalStorage), capturedLaunchKernelState(std::make_unique<CapturedLaunchKernelState>()) {
    auto &state = *this->capturedLaunchKernelState;
    externalStorage.lastResult = CommandList::cloneAppendKernelExtensions(reinterpret_cast<const ze_base_desc_t *>(apiArgs.pNext), state.clonedPNext);
    if (externalStorage.lastResult == ZE_RESULT_SUCCESS) {
        copyKernelGroup(state);
        auto kernel = static_cast<KernelImp *>(Kernel::fromHandle(apiArgs.kernelHandle));
        externalStorage.lastResult = CommandList::setKernelState(kernel, apiArgs.groupSizes, apiArgs.pArguments);
        if (externalStorage.lastResult == ZE_RESULT_SUCCESS) {
            auto &explicitArgs = kernel->getKernelDescriptor().payloadMappings.explicitArgs;
            this->argumentsId = externalStorage.registerKernelArguments(std::span(explicitArgs.begin(), explicitArgs.end()), apiArgs.pArguments);

            this->capturedKernel = kernel->makeDependentClone();
            externalStorage.lastResult = createLaunchKernelGraphNode(apiArgs.pNext, state, apiArgs.kernelHandle, this->capturedKernel.get(), apiArgs.groupCounts, externalStorage);
            if (nullptr != state.graphNodeHandle) {
                auto graphNode = GraphNode::fromHandle(state.graphNodeHandle);
                graphNode->setArgumentsId(this->argumentsId);
                graphNode->setExternalStorage(&externalStorage);
                graphNode->initializeGroupKernelEntriesWithArguments();
            }
        }
    }
}

ze_result_t Closure<CaptureApi::zeCommandListAppendLaunchKernelWithArguments>::instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const {
    auto eventParams = getEffectiveEventParams<CaptureApi::zeCommandListAppendLaunchKernelWithArguments>(apiArgs, indirectArgs, externalStorage, enforcedEvents, instantiateContext, {false, false});
    if (auto ret = handleGraphNodeCommandWithExternalCbWaitEvents(this->indirectArgs.capturedLaunchKernelState->graphNodeHandle, eventParams.numWaitEvents, eventParams.phWaitEvents, instantiateContext, executionTarget); ZE_RESULT_SUCCESS != ret) {
        return ret;
    }
    auto launchState = this->getCurrentLaunchState(externalStorage);
    auto result = zeCommandListAppendLaunchKernelWithArguments(resolveExecutionTargetForInstantiate(executionTarget, this->apiArgs.hCommandList), launchState.kernelHandle, launchState.groupCounts, launchState.groupSizes, launchState.arguments.data(), this->indirectArgs.capturedLaunchKernelState->clonedPNext, eventParams.hSignalEvent, eventParams.numWaitEvents, eventParams.phWaitEvents);
    handleExternalCbSignalEvent(L0::Event::fromHandle(eventParams.hSignalEvent), instantiateContext);
    return result;
}

auto Closure<CaptureApi::zeCommandListAppendLaunchKernelWithArguments>::getCurrentLaunchState(ClosureExternalStorage &externalStorage) const -> CurrentLaunchState {
    if (const auto graphNodeHandle = this->indirectArgs.capturedLaunchKernelState->graphNodeHandle; nullptr != graphNodeHandle) {
        const auto graphNode = GraphNode::fromHandle(graphNodeHandle);
        return {graphNode->getKernel()->toHandle(), graphNode->getCurrentGroupCount(), graphNode->getCurrentGroupSize(), graphNode->getStoredKernelArguments()};
    }
    const auto &explicitArgs = this->indirectArgs.capturedKernel->getKernelDescriptor().payloadMappings.explicitArgs;
    return {this->indirectArgs.capturedKernel.get(), this->apiArgs.groupCounts, this->apiArgs.groupSizes, externalStorage.getKernelArguments(std::span(explicitArgs.begin(), explicitArgs.end()), this->indirectArgs.argumentsId)};
}

Closure<CaptureApi::zeCommandListAppendMemoryCopyWithParameters>::IndirectArgs::IndirectArgs(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : IndirectArgsWithWaitEvents(apiArgs, externalStorage) {
    externalStorage.lastResult = CommandList::cloneAppendMemoryCopyExtensions(reinterpret_cast<const ze_base_desc_t *>(apiArgs.pNext), this->clonedPNext);
}

auto Closure<CaptureApi::zeCommandListAppendMemoryCopyWithParameters>::IndirectArgs::operator=(IndirectArgs &&other) noexcept -> IndirectArgs & {
    if (this != &other) {
        IndirectArgsWithWaitEvents::operator=(std::move(static_cast<IndirectArgsWithWaitEvents &>(other)));
        CommandList::freeClonedAppendMemoryCopyExtensions(clonedPNext);
        clonedPNext = std::exchange(other.clonedPNext, nullptr);
    }
    return *this;
}

Closure<CaptureApi::zeCommandListAppendMemoryCopyWithParameters>::IndirectArgs::~IndirectArgs() {
    CommandList::freeClonedAppendMemoryCopyExtensions(this->clonedPNext);
}

ze_result_t Closure<CaptureApi::zeCommandListAppendMemoryCopyWithParameters>::instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const {
    auto eventParams = getEffectiveEventParams<CaptureApi::zeCommandListAppendMemoryCopyWithParameters>(apiArgs, indirectArgs, externalStorage, enforcedEvents, instantiateContext, {false, false});
    handleExternalCbWaitEvents(eventParams.numWaitEvents, eventParams.phWaitEvents, instantiateContext, executionTarget, false);
    auto result = zeCommandListAppendMemoryCopyWithParameters(resolveExecutionTargetForInstantiate(executionTarget, apiArgs.hCommandList), apiArgs.dstptr, apiArgs.srcptr, apiArgs.size, indirectArgs.clonedPNext, eventParams.hSignalEvent, eventParams.numWaitEvents, eventParams.phWaitEvents);
    handleExternalCbSignalEvent(L0::Event::fromHandle(eventParams.hSignalEvent), instantiateContext);
    return result;
}

Closure<CaptureApi::zeCommandListAppendMemoryFillWithParameters>::IndirectArgs::IndirectArgs(const ApiArgs &apiArgs, ClosureExternalStorage &externalStorage) : IndirectArgsWithWaitEvents(apiArgs, externalStorage) {
    pattern.resize(apiArgs.patternSize);
    memcpy_s(pattern.data(), pattern.size(), apiArgs.pattern, apiArgs.patternSize);

    externalStorage.lastResult = CommandList::cloneAppendMemoryCopyExtensions(reinterpret_cast<const ze_base_desc_t *>(apiArgs.pNext), this->clonedPNext);
}

auto Closure<CaptureApi::zeCommandListAppendMemoryFillWithParameters>::IndirectArgs::operator=(IndirectArgs &&other) noexcept -> IndirectArgs & {
    if (this != &other) {
        IndirectArgsWithWaitEvents::operator=(std::move(static_cast<IndirectArgsWithWaitEvents &>(other)));
        pattern = std::move(other.pattern);
        CommandList::freeClonedAppendMemoryCopyExtensions(clonedPNext);
        clonedPNext = std::exchange(other.clonedPNext, nullptr);
    }
    return *this;
}

Closure<CaptureApi::zeCommandListAppendMemoryFillWithParameters>::IndirectArgs::~IndirectArgs() {
    CommandList::freeClonedAppendMemoryCopyExtensions(this->clonedPNext);
}

ze_result_t Closure<CaptureApi::zeCommandListAppendMemoryFillWithParameters>::instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const {
    auto eventParams = getEffectiveEventParams<CaptureApi::zeCommandListAppendMemoryFillWithParameters>(apiArgs, indirectArgs, externalStorage, enforcedEvents, instantiateContext, {false, false});
    handleExternalCbWaitEvents(eventParams.numWaitEvents, eventParams.phWaitEvents, instantiateContext, executionTarget, false);
    auto result = zeCommandListAppendMemoryFillWithParameters(resolveExecutionTargetForInstantiate(executionTarget, apiArgs.hCommandList), apiArgs.ptr, getOptionalData(indirectArgs.pattern), apiArgs.patternSize, apiArgs.size, indirectArgs.clonedPNext, eventParams.hSignalEvent, eventParams.numWaitEvents, eventParams.phWaitEvents);
    handleExternalCbSignalEvent(L0::Event::fromHandle(eventParams.hSignalEvent), instantiateContext);
    return result;
}

ze_result_t Closure<CaptureApi::zeCommandListAppendHostFunction>::instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &instantiateContext, std::optional<EventParams> enforcedEvents) const {
    // if pNext exist, it must be cloned and stored in indirectArgs, IndirectArgs needs to have ctor cloning it, move ctor handling passing this raw pointer and dtor to free it
    UNRECOVERABLE_IF(apiArgs.pNext != nullptr);
    auto eventParams = getEffectiveEventParams<CaptureApi::zeCommandListAppendHostFunction>(apiArgs, indirectArgs, externalStorage, enforcedEvents, instantiateContext, {false, false});
    handleExternalCbWaitEvents(eventParams.numWaitEvents, eventParams.phWaitEvents, instantiateContext, executionTarget, false);
    auto result = L0::zeCommandListAppendHostFunction(resolveExecutionTargetForInstantiate(executionTarget, apiArgs.hCommandList), apiArgs.pHostFunction, apiArgs.pUserData, apiArgs.pNext, eventParams.hSignalEvent, eventParams.numWaitEvents, eventParams.phWaitEvents);
    handleExternalCbSignalEvent(L0::Event::fromHandle(eventParams.hSignalEvent), instantiateContext);
    return result;
}

ze_result_t Closure<CaptureApi::zeCommandListGetNextCommandIdExp>::instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &, std::optional<EventParams>) const {
    uint64_t commandId = indirectArgs.commandId;
    return zeCommandListGetNextCommandIdExp(resolveExecutionTargetForInstantiate(executionTarget, apiArgs.hCommandList), &indirectArgs.desc, &commandId);
}

ze_result_t Closure<CaptureApi::zeCommandListGetNextCommandIdWithKernelsExp>::instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &, std::optional<EventParams>) const {
    uint64_t commandId = indirectArgs.commandId;
    auto kernelHandles = indirectArgs.kernels.empty() ? nullptr : const_cast<ze_kernel_handle_t *>(indirectArgs.kernels.data());
    return zeCommandListGetNextCommandIdWithKernelsExp(resolveExecutionTargetForInstantiate(executionTarget, apiArgs.hCommandList), &indirectArgs.desc, static_cast<uint32_t>(indirectArgs.kernels.size()), kernelHandles, &commandId);
}

ze_result_t Closure<CaptureApi::zeCommandListGetNextCommandIdExt>::instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &, std::optional<EventParams>) const {
    uint64_t commandId = indirectArgs.commandId;
    return zeCommandListGetNextCommandIdExt(resolveExecutionTargetForInstantiate(executionTarget, apiArgs.hCommandList), &indirectArgs.desc, &commandId);
}

ze_result_t Closure<CaptureApi::zeCommandListGetNextCommandIdWithKernelsExt>::instantiateTo(L0::CommandList *executionTarget, ClosureExternalStorage &externalStorage, ClosureInstantiateContext &, std::optional<EventParams>) const {
    uint64_t commandId = indirectArgs.commandId;
    auto kernelHandles = indirectArgs.kernels.empty() ? nullptr : const_cast<ze_kernel_handle_t *>(indirectArgs.kernels.data());
    return zeCommandListGetNextCommandIdWithKernelsExt(resolveExecutionTargetForInstantiate(executionTarget, apiArgs.hCommandList), &indirectArgs.desc, static_cast<uint32_t>(indirectArgs.kernels.size()), kernelHandles, &commandId);
}

ze_result_t Closure<CaptureApi::zeCommandListAppendMemoryCopy>::invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const {
    auto cb = reinterpret_cast<ze_result_t(ZE_VISITOR_CCONV *)(ze_command_list_handle_t, void *, const void *, size_t, ze_event_handle_t, uint32_t, ze_event_handle_t *, void *)>(visitorCallback);
    auto waitEventsList = getClosureWaitEventsList<CaptureApi::zeCommandListAppendMemoryCopy>(apiArgs, indirectArgs, externalStorage);
    return cb(apiArgs.hCommandList, apiArgs.dstptr, apiArgs.srcptr, apiArgs.size, apiArgs.hSignalEvent, static_cast<uint32_t>(waitEventsList.size()), waitEventsList.empty() ? nullptr : waitEventsList.data(), userData);
}

ze_result_t Closure<CaptureApi::zeCommandListAppendBarrier>::invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const {
    auto cb = reinterpret_cast<ze_result_t(ZE_VISITOR_CCONV *)(ze_command_list_handle_t, ze_event_handle_t, uint32_t, ze_event_handle_t *, void *)>(visitorCallback);
    auto waitEventsList = getClosureWaitEventsList<CaptureApi::zeCommandListAppendBarrier>(apiArgs, indirectArgs, externalStorage);
    return cb(apiArgs.hCommandList, apiArgs.hSignalEvent, static_cast<uint32_t>(waitEventsList.size()), waitEventsList.empty() ? nullptr : waitEventsList.data(), userData);
}

ze_result_t Closure<CaptureApi::zeCommandListAppendWaitOnEvents>::invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const {
    auto cb = reinterpret_cast<ze_result_t(ZE_VISITOR_CCONV *)(ze_command_list_handle_t, uint32_t, ze_event_handle_t *, void *)>(visitorCallback);
    auto waitEventsList = getClosureWaitEventsList<CaptureApi::zeCommandListAppendWaitOnEvents>(apiArgs, indirectArgs, externalStorage);
    return cb(apiArgs.hCommandList, static_cast<uint32_t>(waitEventsList.size()), waitEventsList.empty() ? nullptr : waitEventsList.data(), userData);
}

ze_result_t Closure<CaptureApi::zeCommandListAppendWaitOnEventsWithParameters>::invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const {
    auto cb = reinterpret_cast<ze_result_t(ZE_VISITOR_CCONV *)(ze_command_list_handle_t, const void *, uint32_t, ze_event_handle_t *, void *)>(visitorCallback);
    auto waitEventsList = getClosureWaitEventsList<CaptureApi::zeCommandListAppendWaitOnEventsWithParameters>(apiArgs, indirectArgs, externalStorage);
    return cb(apiArgs.hCommandList, indirectArgs.clonedPNext, static_cast<uint32_t>(waitEventsList.size()), waitEventsList.empty() ? nullptr : waitEventsList.data(), userData);
}

ze_result_t Closure<CaptureApi::zeCommandListAppendWriteGlobalTimestamp>::invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const {
    auto cb = reinterpret_cast<ze_result_t(ZE_VISITOR_CCONV *)(ze_command_list_handle_t, uint64_t *, ze_event_handle_t, uint32_t, ze_event_handle_t *, void *)>(visitorCallback);
    auto waitEventsList = getClosureWaitEventsList<CaptureApi::zeCommandListAppendWriteGlobalTimestamp>(apiArgs, indirectArgs, externalStorage);
    return cb(apiArgs.hCommandList, apiArgs.dstptr, apiArgs.hSignalEvent, static_cast<uint32_t>(waitEventsList.size()), waitEventsList.empty() ? nullptr : waitEventsList.data(), userData);
}

ze_result_t Closure<CaptureApi::zeCommandListAppendMemoryRangesBarrier>::invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const {
    auto cb = reinterpret_cast<ze_result_t(ZE_VISITOR_CCONV *)(ze_command_list_handle_t, uint32_t, const size_t *, const void **, ze_event_handle_t, uint32_t, ze_event_handle_t *, void *)>(visitorCallback);
    auto waitEventsList = getClosureWaitEventsList<CaptureApi::zeCommandListAppendMemoryRangesBarrier>(apiArgs, indirectArgs, externalStorage);
    return cb(apiArgs.hCommandList, apiArgs.numRanges, getOptionalData(indirectArgs.rangeSizes), const_cast<const void **>(getOptionalData(indirectArgs.ranges)),
              apiArgs.hSignalEvent, static_cast<uint32_t>(waitEventsList.size()), waitEventsList.empty() ? nullptr : waitEventsList.data(), userData);
}

ze_result_t Closure<CaptureApi::zeCommandListAppendMemoryFill>::invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const {
    auto cb = reinterpret_cast<ze_result_t(ZE_VISITOR_CCONV *)(ze_command_list_handle_t, void *, const void *, size_t, size_t, ze_event_handle_t, uint32_t, ze_event_handle_t *, void *)>(visitorCallback);
    auto waitEventsList = getClosureWaitEventsList<CaptureApi::zeCommandListAppendMemoryFill>(apiArgs, indirectArgs, externalStorage);
    return cb(apiArgs.hCommandList, apiArgs.ptr, getOptionalData(indirectArgs.pattern), apiArgs.patternSize, apiArgs.size,
              apiArgs.hSignalEvent, static_cast<uint32_t>(waitEventsList.size()), waitEventsList.empty() ? nullptr : waitEventsList.data(), userData);
}

ze_result_t Closure<CaptureApi::zeCommandListAppendMemoryCopyRegion>::invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const {
    auto cb = reinterpret_cast<ze_result_t(ZE_VISITOR_CCONV *)(ze_command_list_handle_t, void *, const ze_copy_region_t *, uint32_t, uint32_t, const void *, const ze_copy_region_t *, uint32_t, uint32_t, ze_event_handle_t, uint32_t, ze_event_handle_t *, void *)>(visitorCallback);
    auto waitEventsList = getClosureWaitEventsList<CaptureApi::zeCommandListAppendMemoryCopyRegion>(apiArgs, indirectArgs, externalStorage);
    return cb(apiArgs.hCommandList, apiArgs.dstptr, externalStorage.getCopyRegion(indirectArgs.dstRegion), apiArgs.dstPitch, apiArgs.dstSlicePitch,
              apiArgs.srcptr, externalStorage.getCopyRegion(indirectArgs.srcRegion), apiArgs.srcPitch, apiArgs.srcSlicePitch,
              apiArgs.hSignalEvent, static_cast<uint32_t>(waitEventsList.size()), waitEventsList.empty() ? nullptr : waitEventsList.data(), userData);
}

ze_result_t Closure<CaptureApi::zeCommandListAppendMemoryCopyFromContext>::invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const {
    auto cb = reinterpret_cast<ze_result_t(ZE_VISITOR_CCONV *)(ze_command_list_handle_t, void *, ze_context_handle_t, const void *, size_t, ze_event_handle_t, uint32_t, ze_event_handle_t *, void *)>(visitorCallback);
    auto waitEventsList = getClosureWaitEventsList<CaptureApi::zeCommandListAppendMemoryCopyFromContext>(apiArgs, indirectArgs, externalStorage);
    return cb(apiArgs.hCommandList, apiArgs.dstptr, apiArgs.hContextSrc, apiArgs.srcptr, apiArgs.size,
              apiArgs.hSignalEvent, static_cast<uint32_t>(waitEventsList.size()), waitEventsList.empty() ? nullptr : waitEventsList.data(), userData);
}

ze_result_t Closure<CaptureApi::zeCommandListAppendImageCopy>::invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const {
    auto cb = reinterpret_cast<ze_result_t(ZE_VISITOR_CCONV *)(ze_command_list_handle_t, ze_image_handle_t, ze_image_handle_t, ze_event_handle_t, uint32_t, ze_event_handle_t *, void *)>(visitorCallback);
    auto waitEventsList = getClosureWaitEventsList<CaptureApi::zeCommandListAppendImageCopy>(apiArgs, indirectArgs, externalStorage);
    return cb(apiArgs.hCommandList, apiArgs.hDstImage, apiArgs.hSrcImage,
              apiArgs.hSignalEvent, static_cast<uint32_t>(waitEventsList.size()), waitEventsList.empty() ? nullptr : waitEventsList.data(), userData);
}

ze_result_t Closure<CaptureApi::zeCommandListAppendImageCopyRegion>::invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const {
    auto cb = reinterpret_cast<ze_result_t(ZE_VISITOR_CCONV *)(ze_command_list_handle_t, ze_image_handle_t, ze_image_handle_t, const ze_image_region_t *, const ze_image_region_t *, ze_event_handle_t, uint32_t, ze_event_handle_t *, void *)>(visitorCallback);
    auto waitEventsList = getClosureWaitEventsList<CaptureApi::zeCommandListAppendImageCopyRegion>(apiArgs, indirectArgs, externalStorage);
    return cb(apiArgs.hCommandList, apiArgs.hDstImage, apiArgs.hSrcImage,
              externalStorage.getImageRegion(indirectArgs.dstRegion), externalStorage.getImageRegion(indirectArgs.srcRegion),
              apiArgs.hSignalEvent, static_cast<uint32_t>(waitEventsList.size()), waitEventsList.empty() ? nullptr : waitEventsList.data(), userData);
}

ze_result_t Closure<CaptureApi::zeCommandListAppendImageCopyToMemory>::invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const {
    auto cb = reinterpret_cast<ze_result_t(ZE_VISITOR_CCONV *)(ze_command_list_handle_t, void *, ze_image_handle_t, const ze_image_region_t *, ze_event_handle_t, uint32_t, ze_event_handle_t *, void *)>(visitorCallback);
    auto waitEventsList = getClosureWaitEventsList<CaptureApi::zeCommandListAppendImageCopyToMemory>(apiArgs, indirectArgs, externalStorage);
    return cb(apiArgs.hCommandList, apiArgs.dstptr, apiArgs.hSrcImage, externalStorage.getImageRegion(indirectArgs.srcRegion),
              apiArgs.hSignalEvent, static_cast<uint32_t>(waitEventsList.size()), waitEventsList.empty() ? nullptr : waitEventsList.data(), userData);
}

ze_result_t Closure<CaptureApi::zeCommandListAppendImageCopyFromMemory>::invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const {
    auto cb = reinterpret_cast<ze_result_t(ZE_VISITOR_CCONV *)(ze_command_list_handle_t, ze_image_handle_t, const void *, const ze_image_region_t *, ze_event_handle_t, uint32_t, ze_event_handle_t *, void *)>(visitorCallback);
    auto waitEventsList = getClosureWaitEventsList<CaptureApi::zeCommandListAppendImageCopyFromMemory>(apiArgs, indirectArgs, externalStorage);
    return cb(apiArgs.hCommandList, apiArgs.hDstImage, apiArgs.srcptr, externalStorage.getImageRegion(indirectArgs.dstRegion),
              apiArgs.hSignalEvent, static_cast<uint32_t>(waitEventsList.size()), waitEventsList.empty() ? nullptr : waitEventsList.data(), userData);
}

ze_result_t Closure<CaptureApi::zeCommandListAppendMemoryPrefetch>::invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const {
    auto cb = reinterpret_cast<ze_result_t(ZE_VISITOR_CCONV *)(ze_command_list_handle_t, const void *, size_t, void *)>(visitorCallback);
    return cb(apiArgs.hCommandList, apiArgs.ptr, apiArgs.size, userData);
}

ze_result_t Closure<CaptureApi::zeCommandListAppendMemAdvise>::invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const {
    auto cb = reinterpret_cast<ze_result_t(ZE_VISITOR_CCONV *)(ze_command_list_handle_t, ze_device_handle_t, const void *, size_t, ze_memory_advice_t, void *)>(visitorCallback);
    return cb(apiArgs.hCommandList, apiArgs.hDevice, apiArgs.ptr, apiArgs.size, apiArgs.advice, userData);
}

ze_result_t Closure<CaptureApi::zeCommandListAppendSignalEvent>::invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const {
    auto cb = reinterpret_cast<ze_result_t(ZE_VISITOR_CCONV *)(ze_command_list_handle_t, ze_event_handle_t, void *)>(visitorCallback);
    return cb(apiArgs.hCommandList, apiArgs.hEvent, userData);
}

ze_result_t Closure<CaptureApi::zeCommandListAppendSignalEventWithParameters>::invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const {
    auto cb = reinterpret_cast<ze_result_t(ZE_VISITOR_CCONV *)(ze_command_list_handle_t, const void *, ze_event_handle_t, void *)>(visitorCallback);
    return cb(apiArgs.hCommandList, indirectArgs.clonedPNext, apiArgs.hEvent, userData);
}

ze_result_t Closure<CaptureApi::zeCommandListAppendEventReset>::invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const {
    auto cb = reinterpret_cast<ze_result_t(ZE_VISITOR_CCONV *)(ze_command_list_handle_t, ze_event_handle_t, void *)>(visitorCallback);
    return cb(apiArgs.hCommandList, apiArgs.hEvent, userData);
}

ze_result_t Closure<CaptureApi::zeCommandListAppendQueryKernelTimestamps>::invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const {
    auto cb = reinterpret_cast<ze_result_t(ZE_VISITOR_CCONV *)(ze_command_list_handle_t, uint32_t, ze_event_handle_t *, void *, const size_t *, ze_event_handle_t, uint32_t, ze_event_handle_t *, void *)>(visitorCallback);
    auto waitEventsList = getClosureWaitEventsList<CaptureApi::zeCommandListAppendQueryKernelTimestamps>(apiArgs, indirectArgs, externalStorage);
    return cb(apiArgs.hCommandList, apiArgs.numEvents,
              const_cast<ze_event_handle_t *>(getOptionalData(indirectArgs.events)),
              apiArgs.dstptr, apiArgs.pOffsets,
              apiArgs.hSignalEvent, static_cast<uint32_t>(waitEventsList.size()), waitEventsList.empty() ? nullptr : waitEventsList.data(), userData);
}

ze_result_t Closure<CaptureApi::zeCommandListAppendSignalExternalSemaphoreExt>::invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const {
    auto cb = reinterpret_cast<ze_result_t(ZE_VISITOR_CCONV *)(ze_command_list_handle_t, uint32_t, ze_external_semaphore_ext_handle_t *, ze_external_semaphore_signal_params_ext_t *, ze_event_handle_t, uint32_t, ze_event_handle_t *, void *)>(visitorCallback);
    auto waitEventsList = getClosureWaitEventsList<CaptureApi::zeCommandListAppendSignalExternalSemaphoreExt>(apiArgs, indirectArgs, externalStorage);
    return cb(apiArgs.hCommandList, apiArgs.numSemaphores,
              const_cast<ze_external_semaphore_ext_handle_t *>(getOptionalData(indirectArgs.semaphores)),
              const_cast<ze_external_semaphore_signal_params_ext_t *>(&indirectArgs.signalParams),
              apiArgs.hSignalEvent, static_cast<uint32_t>(waitEventsList.size()), waitEventsList.empty() ? nullptr : waitEventsList.data(), userData);
}

ze_result_t Closure<CaptureApi::zeCommandListAppendWaitExternalSemaphoreExt>::invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const {
    auto cb = reinterpret_cast<ze_result_t(ZE_VISITOR_CCONV *)(ze_command_list_handle_t, uint32_t, ze_external_semaphore_ext_handle_t *, ze_external_semaphore_wait_params_ext_t *, ze_event_handle_t, uint32_t, ze_event_handle_t *, void *)>(visitorCallback);
    auto waitEventsList = getClosureWaitEventsList<CaptureApi::zeCommandListAppendWaitExternalSemaphoreExt>(apiArgs, indirectArgs, externalStorage);
    return cb(apiArgs.hCommandList, apiArgs.numSemaphores,
              const_cast<ze_external_semaphore_ext_handle_t *>(getOptionalData(indirectArgs.semaphores)),
              const_cast<ze_external_semaphore_wait_params_ext_t *>(&indirectArgs.waitParams),
              apiArgs.hSignalEvent, static_cast<uint32_t>(waitEventsList.size()), waitEventsList.empty() ? nullptr : waitEventsList.data(), userData);
}

ze_result_t Closure<CaptureApi::zeCommandListAppendImageCopyToMemoryExt>::invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const {
    auto cb = reinterpret_cast<ze_result_t(ZE_VISITOR_CCONV *)(ze_command_list_handle_t, void *, ze_image_handle_t, const ze_image_region_t *, uint32_t, uint32_t, ze_event_handle_t, uint32_t, ze_event_handle_t *, void *)>(visitorCallback);
    auto waitEventsList = getClosureWaitEventsList<CaptureApi::zeCommandListAppendImageCopyToMemoryExt>(apiArgs, indirectArgs, externalStorage);
    return cb(apiArgs.hCommandList, apiArgs.dstptr, apiArgs.hSrcImage, externalStorage.getImageRegion(indirectArgs.srcRegion),
              apiArgs.destRowPitch, apiArgs.destSlicePitch,
              apiArgs.hSignalEvent, static_cast<uint32_t>(waitEventsList.size()), waitEventsList.empty() ? nullptr : waitEventsList.data(), userData);
}

ze_result_t Closure<CaptureApi::zeCommandListAppendImageCopyFromMemoryExt>::invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const {
    auto cb = reinterpret_cast<ze_result_t(ZE_VISITOR_CCONV *)(ze_command_list_handle_t, ze_image_handle_t, const void *, const ze_image_region_t *, uint32_t, uint32_t, ze_event_handle_t, uint32_t, ze_event_handle_t *, void *)>(visitorCallback);
    auto waitEventsList = getClosureWaitEventsList<CaptureApi::zeCommandListAppendImageCopyFromMemoryExt>(apiArgs, indirectArgs, externalStorage);
    return cb(apiArgs.hCommandList, apiArgs.hDstImage, apiArgs.srcptr, externalStorage.getImageRegion(indirectArgs.dstRegion),
              apiArgs.srcRowPitch, apiArgs.srcSlicePitch,
              apiArgs.hSignalEvent, static_cast<uint32_t>(waitEventsList.size()), waitEventsList.empty() ? nullptr : waitEventsList.data(), userData);
}

ze_result_t Closure<CaptureApi::zeCommandListAppendLaunchKernel>::invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const {
    auto cb = reinterpret_cast<ze_result_t(ZE_VISITOR_CCONV *)(ze_command_list_handle_t, ze_kernel_handle_t, const ze_group_count_t *, ze_event_handle_t, uint32_t, ze_event_handle_t *, void *)>(visitorCallback);
    auto waitEventsList = getClosureWaitEventsList<CaptureApi::zeCommandListAppendLaunchKernel>(apiArgs, indirectArgs, externalStorage);
    return cb(this->apiArgs.hCommandList, this->indirectArgs.capturedKernel.get(), &this->getGroupCounts(),
              this->apiArgs.hSignalEvent, static_cast<uint32_t>(waitEventsList.size()), waitEventsList.empty() ? nullptr : waitEventsList.data(), userData);
}

ze_result_t Closure<CaptureApi::zeCommandListAppendLaunchCooperativeKernel>::invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const {
    auto cb = reinterpret_cast<ze_result_t(ZE_VISITOR_CCONV *)(ze_command_list_handle_t, ze_kernel_handle_t, const ze_group_count_t *, ze_event_handle_t, uint32_t, ze_event_handle_t *, void *)>(visitorCallback);
    auto waitEventsList = getClosureWaitEventsList<CaptureApi::zeCommandListAppendLaunchCooperativeKernel>(apiArgs, indirectArgs, externalStorage);
    return cb(this->apiArgs.hCommandList, this->indirectArgs.capturedKernel.get(), &this->getGroupCounts(),
              this->apiArgs.hSignalEvent, static_cast<uint32_t>(waitEventsList.size()), waitEventsList.empty() ? nullptr : waitEventsList.data(), userData);
}

ze_result_t Closure<CaptureApi::zeCommandListAppendLaunchKernelIndirect>::invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const {
    auto cb = reinterpret_cast<ze_result_t(ZE_VISITOR_CCONV *)(ze_command_list_handle_t, ze_kernel_handle_t, const ze_group_count_t *, ze_event_handle_t, uint32_t, ze_event_handle_t *, void *)>(visitorCallback);
    auto waitEventsList = getClosureWaitEventsList<CaptureApi::zeCommandListAppendLaunchKernelIndirect>(apiArgs, indirectArgs, externalStorage);
    return cb(apiArgs.hCommandList, indirectArgs.capturedKernel.get(), apiArgs.launchArgsBuffer,
              apiArgs.hSignalEvent, static_cast<uint32_t>(waitEventsList.size()), waitEventsList.empty() ? nullptr : waitEventsList.data(), userData);
}

ze_result_t Closure<CaptureApi::zeCommandListAppendLaunchMultipleKernelsIndirect>::invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const {
    auto cb = reinterpret_cast<ze_result_t(ZE_VISITOR_CCONV *)(ze_command_list_handle_t, uint32_t, ze_kernel_handle_t *, const uint32_t *, const ze_group_count_t *, ze_event_handle_t, uint32_t, ze_event_handle_t *, void *)>(visitorCallback);
    auto waitEventsList = getClosureWaitEventsList<CaptureApi::zeCommandListAppendLaunchMultipleKernelsIndirect>(apiArgs, indirectArgs, externalStorage);
    std::vector<ze_kernel_handle_t> phKernelClones(apiArgs.numKernels);
    for (uint32_t i{0U}; i < apiArgs.numKernels; ++i) {
        phKernelClones[i] = indirectArgs.capturedKernels[i].get();
    }
    return cb(apiArgs.hCommandList, apiArgs.numKernels, phKernelClones.data(), apiArgs.pCountBuffer, apiArgs.launchArgsBuffer,
              apiArgs.hSignalEvent, static_cast<uint32_t>(waitEventsList.size()), waitEventsList.empty() ? nullptr : waitEventsList.data(), userData);
}

ze_result_t Closure<CaptureApi::zeCommandListAppendLaunchKernelWithParameters>::invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const {
    auto cb = reinterpret_cast<ze_result_t(ZE_VISITOR_CCONV *)(ze_command_list_handle_t, ze_kernel_handle_t, const ze_group_count_t *, const void *, ze_event_handle_t, uint32_t, ze_event_handle_t *, void *)>(visitorCallback);
    auto waitEventsList = getClosureWaitEventsList<CaptureApi::zeCommandListAppendLaunchKernelWithParameters>(apiArgs, indirectArgs, externalStorage);
    const auto launchState = this->getCurrentLaunchState();
    return cb(this->apiArgs.hCommandList, launchState.kernelHandle, &launchState.groupCounts, this->indirectArgs.capturedLaunchKernelState->clonedPNext,
              apiArgs.hSignalEvent, static_cast<uint32_t>(waitEventsList.size()), waitEventsList.empty() ? nullptr : waitEventsList.data(), userData);
}

ze_result_t Closure<CaptureApi::zeCommandListAppendLaunchKernelWithArguments>::invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const {
    auto cb = reinterpret_cast<ze_result_t(ZE_VISITOR_CCONV *)(ze_command_list_handle_t, ze_kernel_handle_t, const ze_group_count_t, const ze_group_size_t, void **, const void *, ze_event_handle_t, uint32_t, ze_event_handle_t *, void *)>(visitorCallback);
    auto waitEventsList = getClosureWaitEventsList<CaptureApi::zeCommandListAppendLaunchKernelWithArguments>(apiArgs, indirectArgs, externalStorage);
    auto launchState = this->getCurrentLaunchState(externalStorage);
    return cb(this->apiArgs.hCommandList, launchState.kernelHandle, launchState.groupCounts, launchState.groupSizes, launchState.arguments.data(), this->indirectArgs.capturedLaunchKernelState->clonedPNext,
              apiArgs.hSignalEvent, static_cast<uint32_t>(waitEventsList.size()), waitEventsList.empty() ? nullptr : waitEventsList.data(), userData);
}

ze_result_t Closure<CaptureApi::zetCommandListAppendMetricStreamerMarker>::invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const {
    auto cb = reinterpret_cast<ze_result_t(ZE_VISITOR_CCONV *)(zet_command_list_handle_t, zet_metric_streamer_handle_t, uint32_t, void *)>(visitorCallback);
    return cb(apiArgs.hCommandList, apiArgs.hMetricStreamer, apiArgs.value, userData);
}

ze_result_t Closure<CaptureApi::zetCommandListAppendMetricQueryBegin>::invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const {
    auto cb = reinterpret_cast<ze_result_t(ZE_VISITOR_CCONV *)(zet_command_list_handle_t, zet_metric_query_handle_t, void *)>(visitorCallback);
    return cb(apiArgs.hCommandList, apiArgs.hMetricQuery, userData);
}

ze_result_t Closure<CaptureApi::zetCommandListAppendMetricQueryEnd>::invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const {
    auto cb = reinterpret_cast<ze_result_t(ZE_VISITOR_CCONV *)(zet_command_list_handle_t, zet_metric_query_handle_t, ze_event_handle_t, uint32_t, ze_event_handle_t *, void *)>(visitorCallback);
    auto waitEventsList = getClosureWaitEventsList<CaptureApi::zetCommandListAppendMetricQueryEnd>(apiArgs, indirectArgs, externalStorage);
    return cb(apiArgs.hCommandList, apiArgs.hMetricQuery,
              apiArgs.hSignalEvent, static_cast<uint32_t>(waitEventsList.size()), waitEventsList.empty() ? nullptr : waitEventsList.data(), userData);
}

ze_result_t Closure<CaptureApi::zetCommandListAppendMetricMemoryBarrier>::invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const {
    auto cb = reinterpret_cast<ze_result_t(ZE_VISITOR_CCONV *)(zet_command_list_handle_t, void *)>(visitorCallback);
    return cb(apiArgs.hCommandList, userData);
}

ze_result_t Closure<CaptureApi::zetCommandListAppendMarkerExp>::invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const {
    auto cb = reinterpret_cast<ze_result_t(ZE_VISITOR_CCONV *)(zet_command_list_handle_t, zet_metric_group_handle_t, uint32_t, void *)>(visitorCallback);
    return cb(apiArgs.hCommandList, apiArgs.hMetricGroup, apiArgs.value, userData);
}

ze_result_t Closure<CaptureApi::zeCommandListAppendMemoryCopyWithParameters>::invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const {
    auto cb = reinterpret_cast<ze_result_t(ZE_VISITOR_CCONV *)(ze_command_list_handle_t, void *, const void *, size_t, const void *, ze_event_handle_t, uint32_t, ze_event_handle_t *, void *)>(visitorCallback);
    auto waitEventsList = getClosureWaitEventsList<CaptureApi::zeCommandListAppendMemoryCopyWithParameters>(apiArgs, indirectArgs, externalStorage);
    return cb(apiArgs.hCommandList, apiArgs.dstptr, apiArgs.srcptr, apiArgs.size, indirectArgs.clonedPNext,
              apiArgs.hSignalEvent, static_cast<uint32_t>(waitEventsList.size()), waitEventsList.empty() ? nullptr : waitEventsList.data(), userData);
}

ze_result_t Closure<CaptureApi::zeCommandListAppendMemoryFillWithParameters>::invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const {
    auto cb = reinterpret_cast<ze_result_t(ZE_VISITOR_CCONV *)(ze_command_list_handle_t, void *, const void *, size_t, size_t, const void *, ze_event_handle_t, uint32_t, ze_event_handle_t *, void *)>(visitorCallback);
    auto waitEventsList = getClosureWaitEventsList<CaptureApi::zeCommandListAppendMemoryFillWithParameters>(apiArgs, indirectArgs, externalStorage);
    return cb(apiArgs.hCommandList, apiArgs.ptr, getOptionalData(indirectArgs.pattern), apiArgs.patternSize, apiArgs.size, indirectArgs.clonedPNext,
              apiArgs.hSignalEvent, static_cast<uint32_t>(waitEventsList.size()), waitEventsList.empty() ? nullptr : waitEventsList.data(), userData);
}

ze_result_t Closure<CaptureApi::zeCommandListAppendHostFunction>::invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &externalStorage) const {
    auto cb = reinterpret_cast<ze_result_t(ZE_VISITOR_CCONV *)(ze_command_list_handle_t, ze_host_function_callback_t, void *, const void *, ze_event_handle_t, uint32_t, ze_event_handle_t *, void *)>(visitorCallback);
    auto waitEventsList = getClosureWaitEventsList<CaptureApi::zeCommandListAppendHostFunction>(apiArgs, indirectArgs, externalStorage);
    return cb(apiArgs.hCommandList, apiArgs.pHostFunction, apiArgs.pUserData, apiArgs.pNext,
              apiArgs.hSignalEvent, static_cast<uint32_t>(waitEventsList.size()), waitEventsList.empty() ? nullptr : waitEventsList.data(), userData);
}

ze_result_t Closure<CaptureApi::zeCommandListGetNextCommandIdExp>::invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &) const {
    auto cb = reinterpret_cast<ze_result_t(ZE_VISITOR_CCONV *)(ze_command_list_handle_t, const ze_mutable_command_id_exp_desc_t *, uint64_t *, void *)>(visitorCallback);
    uint64_t commandId = indirectArgs.commandId;
    return cb(apiArgs.hCommandList, &indirectArgs.desc, &commandId, userData);
}

ze_result_t Closure<CaptureApi::zeCommandListGetNextCommandIdWithKernelsExp>::invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &) const {
    auto cb = reinterpret_cast<ze_result_t(ZE_VISITOR_CCONV *)(ze_command_list_handle_t, const ze_mutable_command_id_exp_desc_t *, uint32_t, ze_kernel_handle_t *, uint64_t *, void *)>(visitorCallback);
    uint64_t commandId = indirectArgs.commandId;
    auto kernelHandles = indirectArgs.kernels.empty() ? nullptr : const_cast<ze_kernel_handle_t *>(indirectArgs.kernels.data());
    return cb(apiArgs.hCommandList, &indirectArgs.desc, static_cast<uint32_t>(indirectArgs.kernels.size()), kernelHandles, &commandId, userData);
}

ze_result_t Closure<CaptureApi::zeCommandListGetNextCommandIdExt>::invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &) const {
    auto cb = reinterpret_cast<ze_result_t(ZE_VISITOR_CCONV *)(ze_command_list_handle_t, const ze_mutable_command_id_ext_desc_t *, uint64_t *, void *)>(visitorCallback);
    uint64_t commandId = indirectArgs.commandId;
    return cb(apiArgs.hCommandList, &indirectArgs.desc, &commandId, userData);
}

ze_result_t Closure<CaptureApi::zeCommandListGetNextCommandIdWithKernelsExt>::invokeVisitor(void *visitorCallback, void *userData, ClosureExternalStorage &) const {
    auto cb = reinterpret_cast<ze_result_t(ZE_VISITOR_CCONV *)(ze_command_list_handle_t, const ze_mutable_command_id_ext_desc_t *, uint32_t, ze_kernel_handle_t *, uint64_t *, void *)>(visitorCallback);
    uint64_t commandId = indirectArgs.commandId;
    auto kernelHandles = indirectArgs.kernels.empty() ? nullptr : const_cast<ze_kernel_handle_t *>(indirectArgs.kernels.data());
    return cb(apiArgs.hCommandList, &indirectArgs.desc, static_cast<uint32_t>(indirectArgs.kernels.size()), kernelHandles, &commandId, userData);
}

ExecutableGraph::ExecutableGraph(WeaklyShared<OrderedExecutableSegmentsList> &&orderedCommands,
                                 WeaklyShared<ExternalCbEventInfoContainer> &&externalCbEvent,
                                 WeaklyShared<ExecutableGraphNodeCommands> &&nodeCommands) : orderedCommands(std::move(orderedCommands)),
                                                                                             externalCbEventStorage(std::move(externalCbEvent)),
                                                                                             nodeCommands(std::move(nodeCommands)) {
    int32_t overrideDisablePatchingPreamble = NEO::debugManager.flags.ForceDisableGraphPatchPreamble.get();
    if (overrideDisablePatchingPreamble != -1) {
        this->usePatchingPreamble = (overrideDisablePatchingPreamble == 0);
    }
    const int32_t overrideImplicitSyncMutation = NEO::debugManager.flags.ForceGraphImplicitSyncMutation.get();
    if (overrideImplicitSyncMutation != -1) {
        this->implicitSyncMutation = (overrideImplicitSyncMutation == 1);
    }
}

ExecutableGraph::~ExecutableGraph() {
    for (auto hEvent : trailingEvents) {
        Event::fromHandle(hEvent)->destroy();
    }
    if (trailingEventsPool) {
        trailingEventsPool->destroy();
    }
}

L0::CommandList *ExecutableGraph::allocateAndAddCommandListSubmissionNode(uint32_t estimatedNumberOfCommands) {
    ze_command_list_handle_t newCmdListHandle = nullptr;
    src->getContext()->createCommandList(src->getCaptureTargetDesc().hDevice, &src->getCaptureTargetDesc().desc, &newCmdListHandle, estimatedNumberOfCommands);
    L0::CommandList *newCmdList = L0::CommandList::fromHandle(newCmdListHandle);
    UNRECOVERABLE_IF(nullptr == newCmdList);
    newCmdList->disableFlatCapture();
    newCmdList->setIsGraphInstantiationTarget(true);
    newCmdList->setupPatchPreambleEnabled(this->usePatchingPreamble);
    this->myCommandLists.emplace_back(newCmdList);
    return newCmdList;
}

ExecGraphBuilder::ExecGraphBuilder(Graph &rootSrc, ExecutableGraph &rootDst) : rootSrc(rootSrc), rootDst(rootDst) {
    this->subgraphs[&rootSrc] = {&rootDst};

    for (auto &child : rootSrc.getSubgraphs()) {
        prepareExecSubGraphs(*child, rootDst, this->subgraphs);
    }
}

ExecGraphBuilder::~ExecGraphBuilder() {
    for (auto hEvent : trailingEvents) {
        Event::fromHandle(hEvent)->destroy();
    }
    if (trailingEventsPool) {
        trailingEventsPool->destroy();
    }
}

void ExecGraphBuilder::createEventPoolForTrailingEvents(size_t numEvents) {
    ze_event_pool_desc_t eventPoolDesc = {};
    eventPoolDesc.stype = ZE_STRUCTURE_TYPE_EVENT_POOL_DESC;
    eventPoolDesc.count = static_cast<uint32_t>(numEvents);

    ze_device_handle_t hDevice = rootSrc.getCaptureTargetDesc().hDevice;
    uint32_t numDevices = hDevice ? 1u : 0u;
    ze_result_t result = ZE_RESULT_SUCCESS;
    this->trailingEventsPool = EventPool::create(rootSrc.getContext()->getDriverHandle(), rootSrc.getContext(), numDevices, &hDevice, &eventPoolDesc, result);
    UNRECOVERABLE_IF(result != ZE_RESULT_SUCCESS);
    trailingEvents.reserve(numEvents);
}

L0::Event *ExecGraphBuilder::createTrailingEvent() {
    UNRECOVERABLE_IF(nullptr == this->trailingEventsPool);

    ze_event_desc_t eventDesc = {ZE_STRUCTURE_TYPE_EVENT_DESC};
    eventDesc.index = static_cast<uint32_t>(this->trailingEvents.size());
    eventDesc.signal = ZE_EVENT_SCOPE_FLAG_DEVICE;

    ze_event_handle_t hEvent = nullptr;
    auto result = this->trailingEventsPool->createEvent(&eventDesc, &hEvent);
    UNRECOVERABLE_IF(result != ZE_RESULT_SUCCESS);

    auto *event = L0::Event::fromHandle(hEvent);
    this->trailingEvents.push_back(event);
    return event;
}

void ExecGraphBuilder::finalize(const GraphInstatiateSettings &settings) {
    std::unordered_set<const Graph *> subgraphsWithPostJoinCommands;
    if (settings.forkPolicy == GraphInstatiateSettings::ForkPolicyMonolythicLevels) {
        getSubgraphsWithPostJoinCommands(this->rootSrc, subgraphsWithPostJoinCommands);
        if (false == subgraphsWithPostJoinCommands.empty()) {
            createEventPoolForTrailingEvents(subgraphsWithPostJoinCommands.size());
        }
    }
    if (this->flatCommandList) {
        this->flatCommandList->close();
    } else if (this->subgraphs[&rootSrc].currCmdList != nullptr) {
        for (auto &subgraph : this->subgraphs) {
            if (subgraph.first == &rootSrc) {
                continue; // finalize root level as last
            }
            if (subgraph.second.currCmdList) {
                if (subgraphsWithPostJoinCommands.contains(subgraph.first)) {
                    auto *event = this->createTrailingEvent();
                    CmdListSignalEventParameters signalEventParameters = {
                        .relaxedOrderingDispatch = false,
                    };
                    subgraph.second.currCmdList->appendSignalEvent(event->toHandle(), signalEventParameters);
                }
                subgraph.second.currCmdList->close();
            }
        }
        if (this->trailingEvents.size() > 0) {
            CmdListWaitEventParameters waitEventsParameters{
                .outWaitCmds = nullptr,
                .relaxedOrderingAllowed = false,
                .trackDependencies = true,
                .waitForImplicitInOrderDependency = false,
                .skipAddingWaitEventsToResidency = false,
                .dualStreamCopyOffloadOperation = false,
                .apiRequest = true};
            this->subgraphs[&rootSrc].currCmdList->appendWaitOnEvents(static_cast<uint32_t>(this->trailingEvents.size()), this->trailingEvents.data(), waitEventsParameters);
            for (auto &ev : this->trailingEvents) {
                this->subgraphs[&rootSrc].currCmdList->appendEventReset(ev);
            }
        }
        this->subgraphs[&rootSrc].currCmdList->close(); // finalize root level
    }

    auto orderedExecutableCommands = rootDst.getOrderedCommands();
    for (const auto &segment : this->rootSrc.getOrderedCommands()) {
        if (this->subgraphs[segment.subgraph].dst->segmentRequiresSeperateSubmission(segment.begin)) {
            orderedExecutableCommands->push_back(OrderedCommandsExecutableSegment{.dst = this->subgraphs[segment.subgraph].dst,
                                                                                  .segmentStart = segment.begin});
        }
    }
}

ze_result_t ExecutableGraph::instantiateFrom(Graph &rootSrc, const GraphInstatiateSettings &settings) {
    this->src = &rootSrc;
    this->patchPreambleBarrierSupported = L0::Device::fromHandle(rootSrc.getCaptureTargetDesc().hDevice)->getL0GfxCoreHelper().isGraphPatchPreambleBarrierSupported(rootSrc.getPatchPreambleCrossSync());
    rootSrc.getInternalEvents().unbindInternalEvents();
    ExecGraphBuilder builder{rootSrc, *this};
    this->nodeCommands->resize(rootSrc.getGraphNodes().size());
    const auto &allCommands = rootSrc.getOrderedCommands();
    for (const auto &segment : allCommands) {
        auto err = builder.getSubGraphBuilder(segment.subgraph).dst->instantiateFrom(segment, builder, settings);
        if (ZE_RESULT_SUCCESS != err) {
            return err;
        }
    }
    for (const auto &nodeCommand : *this->nodeCommands) {
        UNRECOVERABLE_IF(nullptr == nodeCommand.commandList);
    }
    builder.finalize(settings);
    this->trailingEventsPool = builder.releaseTrailingEventsPool();
    this->trailingEvents = builder.releaseTrailingEvents();
    if (this->getExternalCbEventInfoContainer()->externalCbSignalEventsPresent()) {
        // prepare storage for command list and signal events
        this->getExternalCbEventInfoContainer()->finalizeExecutorContainer();
    }

    if (NEO::debugManager.flags.DumpGraphOnInstantiate.get()) {
        dumpGraphOnInstantiate(rootSrc, *this);
    }

    return ZE_RESULT_SUCCESS;
}

ze_result_t ExecutableGraph::instantiateFrom(const OrderedCommandsSegment &segment, ExecGraphBuilder &builder, const GraphInstatiateSettings &settings) {
    ze_result_t err = ZE_RESULT_SUCCESS;
    this->src = segment.subgraph;
    this->mutableExecGraph |= this->src->isMutableCommandList();

    this->executionTarget = this->src->getExecutionTarget();
    auto &segmentBuilder = builder.getSubGraphBuilder(segment.subgraph);

    ClosureInstantiateContext instantiateContext{this->getExternalCbEventInfoContainer().get(),
                                                 this->executionTarget,
                                                 &builder.getRootSrc().getInternalEvents(),
                                                 this->getNodeCommands().get()};

    if (segment.empty() == false) {
        const auto &allCommands = src->getCapturedCommands();
        for (CapturedCommandId cmdId = segment.subBegin; cmdId < segment.subBegin + segment.numCommands; ++cmdId) {
            auto &cmd = allCommands[cmdId];
            if (nullptr == segmentBuilder.currCmdList) {
                if (settings.forkPolicy == GraphInstatiateSettings::ForkPolicyFlat) {
                    segmentBuilder.currCmdList = builder.getFlatCommandList();
                    if (nullptr == segmentBuilder.currCmdList) {
                        segmentBuilder.currCmdList = this->allocateAndAddCommandListSubmissionNode(getRecordedCommandsCountWithSubgraphs(builder.getRootSrc()));
                        this->mutableExecGraph |= builder.getRootSrc().isMutableCommandList();
                        this->myOrderedSegments[segment.begin] = segmentBuilder.currCmdList;
                        builder.setFlatCommandList(segmentBuilder.currCmdList);
                    }
                } else {
                    auto estimatedNumberOfCommands = (settings.forkPolicy == GraphInstatiateSettings::ForkPolicySplitLevels)
                                                         ? segment.numCommands
                                                         : static_cast<uint32_t>(src->getCapturedCommands().size());
                    segmentBuilder.currCmdList = this->allocateAndAddCommandListSubmissionNode(estimatedNumberOfCommands);
                    this->myOrderedSegments[segment.begin] = segmentBuilder.currCmdList;
                }
            }
            switch (static_cast<CaptureApi>(cmd.index())) {
            default:
                break;
#define RR_CAPTURED_API(X)                                                                                                          \
    case CaptureApi::X: {                                                                                                           \
        const auto &closure = std::get<static_cast<size_t>(CaptureApi::X)>(cmd);                                                    \
        err = closure.instantiateTo(segmentBuilder.currCmdList, this->src->getExternalStorage(), instantiateContext, std::nullopt); \
    } break;
                RR_CAPTURED_APIS()
#undef RR_CAPTURED_API
            }
            if (err != ZE_RESULT_SUCCESS) {
                return err;
            }
        }
    }
    if ((settings.forkPolicy == GraphInstatiateSettings::ForkPolicySplitLevels) && segmentBuilder.currCmdList) {
        segmentBuilder.currCmdList->close();
        segmentBuilder.currCmdList = nullptr;
    }
    return ZE_RESULT_SUCCESS;
}

auto ExecutableGraph::updateNodes(uint32_t numNodes, ze_graph_node_handle_t *phNodes, const void **ppUpdateDescs) -> ze_result_t {
    const auto getCommandKernel = [this](const GraphNode &graphNode) -> const KernelImp * {
        if (0u == (graphNode.getEffectiveFlags() & ZE_MUTABLE_GRAPH_NODE_EXP_FLAG_KERNEL_INSTRUCTION)) {
            return graphNode.getKernel();
        }
        const auto &nodeCommand = (*this->nodeCommands)[graphNode.getIndex()];
        auto mutableCommandList = static_cast<L0::MCL::MutableCommandList *>(nodeCommand.commandList->asMutable());
        return static_cast<const KernelImp *>(mutableCommandList->getCurrentGroupKernel(nodeCommand.commandId));
    };
    const auto validationResult = validateGraphNodesUpdate(this->src->getGraphNodes(), numNodes, phNodes, ppUpdateDescs, this->nodeUpdatePlans, getCommandKernel);
    if (ZE_RESULT_SUCCESS != validationResult) {
        return validationResult;
    }

    if (this->implicitSyncMutation) {
        const auto waitResult = this->waitForLastExecution();
        if (ZE_RESULT_SUCCESS != waitResult) {
            return waitResult;
        }
    }

    for (uint32_t i = 0U; i < numNodes; ++i) {
        const auto graphNode = GraphNode::fromHandle(phNodes[i]);
        const auto &nodeCommand = (*this->nodeCommands)[graphNode->getIndex()];
        auto mutableCommandList = static_cast<L0::MCL::MutableCommandList *>(nodeCommand.commandList->asMutable());
        this->addUpdatedNodeCommandList(nodeCommand.commandList);
        if (this->nodeUpdatePlans[i].kernelEntryIndex.has_value()) {
            auto commandId = nodeCommand.commandId;
            auto cloneKernel = graphNode->getKernelEntryKernel(*this->nodeUpdatePlans[i].kernelEntryIndex)->toHandle();
            const auto switchResult = mutableCommandList->updateMutableCommandKernels(1u, &commandId, &cloneKernel);
            if (ZE_RESULT_SUCCESS != switchResult) {
                return switchResult;
            }
        }
        auto result = mutableCommandList->updateMutableCommandForGraphNode(nodeCommand.commandId, graphNode->getFlags(), ppUpdateDescs[i]);
        if (ZE_RESULT_SUCCESS != result) {
            return result;
        }
    }
    return ZE_RESULT_SUCCESS;
}

auto ExecutableGraph::update(const Graph &sourceGraph) -> ze_result_t {
    if (&sourceGraph != this->src) {
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }
    if (this->implicitSyncMutation) {
        const auto waitResult = this->waitForLastExecution();
        if (ZE_RESULT_SUCCESS != waitResult) {
            return waitResult;
        }
    }
    for (const auto &graphNode : sourceGraph.getGraphNodes()) {
        auto result = this->applyCurrentNodeState(*graphNode);
        if (ZE_RESULT_SUCCESS != result) {
            return result;
        }
    }
    return ZE_RESULT_SUCCESS;
}

auto ExecutableGraph::applyCurrentNodeState(GraphNode &graphNode) -> ze_result_t {
    const auto &nodeCommand = (*this->nodeCommands)[graphNode.getIndex()];
    auto mutableCommandList = static_cast<L0::MCL::MutableCommandList *>(nodeCommand.commandList->asMutable());
    const auto nodeFlags = graphNode.getEffectiveFlags();
    this->addUpdatedNodeCommandList(nodeCommand.commandList);

    if (0u != (nodeFlags & ZE_MUTABLE_GRAPH_NODE_EXP_FLAG_KERNEL_ARGUMENT)) {
        const auto &explicitArgs = graphNode.getKernel()->getKernelDescriptor().payloadMappings.explicitArgs;
        const auto currentArguments = graphNode.getCurrentKernelArguments();
        for (uint32_t argIndex = 0u; argIndex < static_cast<uint32_t>(explicitArgs.size()); ++argIndex) {
            if (false == L0::MCL::isMutableKernelArgument(explicitArgs[argIndex])) {
                continue;
            }
            auto result = mutableCommandList->applyGraphNodeMutation(L0::MCL::KernelArgumentMutationDescriptor{
                .commandId = nodeCommand.commandId,
                .argIndex = argIndex,
                .argSize = currentArguments[argIndex].argSize,
                .argValue = currentArguments[argIndex].argValue,
            });
            if (ZE_RESULT_SUCCESS != result) {
                return result;
            }
        }
    }
    if (0u != (nodeFlags & ZE_MUTABLE_GRAPH_NODE_EXP_FLAG_GROUP_COUNT)) {
        auto result = mutableCommandList->applyGraphNodeMutation(L0::MCL::GroupCountMutationDescriptor{
            .commandId = nodeCommand.commandId,
            .groupCount = graphNode.getCurrentGroupCount(),
        });
        if (ZE_RESULT_SUCCESS != result) {
            return result;
        }
    }
    if (0u != (nodeFlags & ZE_MUTABLE_GRAPH_NODE_EXP_FLAG_GROUP_SIZE)) {
        const auto groupSize = graphNode.getCurrentGroupSize();
        auto result = mutableCommandList->applyGraphNodeMutation(L0::MCL::GroupSizeMutationDescriptor{
            .commandId = nodeCommand.commandId,
            .groupSize = {groupSize.groupSizeX, groupSize.groupSizeY, groupSize.groupSizeZ},
        });
        if (ZE_RESULT_SUCCESS != result) {
            return result;
        }
    }
    if (0u != (nodeFlags & ZE_MUTABLE_GRAPH_NODE_EXP_FLAG_GLOBAL_OFFSET)) {
        const auto globalOffset = graphNode.getCurrentGlobalOffset();
        auto result = mutableCommandList->applyGraphNodeMutation(L0::MCL::GlobalOffsetMutationDescriptor{
            .commandId = nodeCommand.commandId,
            .globalOffset = {globalOffset[0], globalOffset[1], globalOffset[2]},
        });
        if (ZE_RESULT_SUCCESS != result) {
            return result;
        }
    }
    return ZE_RESULT_SUCCESS;
}

auto ExecutableGraph::addUpdatedNodeCommandList(L0::CommandList *commandList) -> void {
    if (this->updatedNodeCommandLists.end() == std::find(this->updatedNodeCommandLists.begin(), this->updatedNodeCommandLists.end(), commandList)) {
        this->updatedNodeCommandLists.push_back(commandList);
    }
}

auto ExecutableGraph::commitUpdatedNodeCommandLists() -> void {
    for (auto *updatedCommandList : this->updatedNodeCommandLists) {
        updatedCommandList->close();
    }
    this->updatedNodeCommandLists.clear();
}

ze_result_t ExecutableGraph::execute(L0::CommandList *executionTarget, const void *pNext, ze_event_handle_t hSignalEvent, uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents) {
    if (nullptr == executionTarget) {
        executionTarget = this->executionTarget;
    }
    UNRECOVERABLE_IF(nullptr == executionTarget);
    const auto result = this->executeOnTarget(executionTarget, hSignalEvent, numWaitEvents, phWaitEvents);
    if ((ZE_RESULT_SUCCESS == result) && this->implicitSyncMutation) {
        this->lastExecutionCsr = executionTarget->getCsr(false);
        this->lastExecutionTaskCount = executionTarget->getTaskCount(false);
    }
    return result;
}

auto ExecutableGraph::waitForLastExecution() -> ze_result_t {
    if (nullptr == this->lastExecutionCsr) {
        return ZE_RESULT_SUCCESS;
    }
    const auto waitStatus = this->lastExecutionCsr->waitForCompletionWithTimeout(NEO::WaitParams{false, false, false, NEO::TimeoutControls::maxTimeout}, this->lastExecutionTaskCount);
    if (NEO::WaitStatus::gpuHang == waitStatus) {
        return ZE_RESULT_ERROR_DEVICE_LOST;
    }
    if (NEO::WaitStatus::ready != waitStatus) {
        return ZE_RESULT_NOT_READY;
    }
    this->lastExecutionCsr = nullptr;
    return ZE_RESULT_SUCCESS;
}

auto ExecutableGraph::executeOnTarget(L0::CommandList *executionTarget, ze_event_handle_t hSignalEvent, uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents) -> ze_result_t {
    if (this->empty()) {
        CmdListWaitEventParameters waitEventsParameters = {
            .outWaitCmds = nullptr,
            .relaxedOrderingAllowed = false,
            .trackDependencies = true,
            .waitForImplicitInOrderDependency = true,
            .skipAddingWaitEventsToResidency = false,
            .dualStreamCopyOffloadOperation = false,
        };
        CmdListSignalEventParameters signalEventParams = {
            .relaxedOrderingDispatch = false,
        };
        return executionTarget->appendBarrier(hSignalEvent, numWaitEvents, phWaitEvents, waitEventsParameters, signalEventParams);
    }

    UNRECOVERABLE_IF(this->orderedCommands->empty());

    auto result = executionTarget->ensureImmediateResourcesInitialized();
    if (result != ZE_RESULT_SUCCESS) {
        return result;
    }

    bool monolithicMode = myOrderedSegments.size() == 1;
    bool splitMode = (false == monolithicMode);

    graphWidePatchPreambleCrossSync.clear();

    bool multipleSegmentInOrderGraph = this->getSourceGraph()->getPatchPreambleCrossSync() && this->getSourceGraph()->isInOrderGraph() && this->getOrderedCommands()->size() > 1;
    GraphSegmentsCrossSync *segmentsCrossSyncForExecution = nullptr;
    if (multipleSegmentInOrderGraph) {
        // we will use internal queues before executing segments, ensure initialized
        for (const auto &segment : *this->getOrderedCommands()) {
            auto executionCmdList = segment.dst->getExecutionTarget();
            if (executionCmdList != nullptr) {
                result = executionCmdList->ensureImmediateResourcesInitialized();
                if (result != ZE_RESULT_SUCCESS) {
                    return result;
                }
            }
        }

        segmentsCrossSyncForExecution = &this->segmentsCrossSync;
        prepareSegmentsCrossSync(executionTarget);
    }

    // first the driver needs to perform refresh of external wait events (mutate),
    // so when they income into a graph, mutation refreshes the outer state inside mcls
    if (this->externalCbEventStorage->externalCbWaitEventsPresent()) {
        if (false == this->usePatchingPreamble) {
            const auto waitResult = this->waitForLastExecution();
            if (ZE_RESULT_SUCCESS != waitResult) {
                return waitResult;
            }
        }
        this->externalCbEventStorage->refreshExternalCbWaitEvents();
        this->externalCbEventStorage->commitMclForExternalCbWaitEvents();
    }

    this->commitUpdatedNodeCommandLists();

    // signal is an outgoing state, so attaching inside state of segments (executors/icl - patch preamble)/(commands/mcl - in order exec info) to show it to the outside world
    if (this->externalCbEventStorage->externalCbSignalEventsPresent()) {
        // if the graphWidePatchPreambleCrossSync is already populated, then pass its patch preamble post sync data to external signal events
        // as there is no need to retrieve it again - it would be an conflict of counter values - different for patch preamble x-sync vs external signal events
        this->externalCbEventStorage->updateExecutorContainer(executionTarget, graphWidePatchPreambleCrossSync);
        this->externalCbEventStorage->attachExternalCbSignalEventsToExecutableGraph();
    }

    auto segmentIt = this->getOrderedCommands()->begin();
    auto lastSegment = this->getOrderedCommands()->end() - 1;
    if (this->orderedCommands->size() == 1) {
        return segmentIt->dst->executeSegment(executionTarget, segmentIt->segmentStart, hSignalEvent, numWaitEvents, phWaitEvents, nullptr);
    }

    result = segmentIt->dst->executeSegment(executionTarget, segmentIt->segmentStart,
                                            monolithicMode ? hSignalEvent : nullptr,
                                            numWaitEvents, phWaitEvents, segmentsCrossSyncForExecution);
    if (result != ZE_RESULT_SUCCESS) {
        return result;
    }
    ++segmentIt;
    while (segmentIt != lastSegment) {
        result = segmentIt->dst->executeSegment(executionTarget, segmentIt->segmentStart, nullptr, 0, nullptr, segmentsCrossSyncForExecution);
        if (result != ZE_RESULT_SUCCESS) {
            return result;
        }
        ++segmentIt;
    }
    DEBUG_BREAK_IF(segmentIt != lastSegment);
    result = segmentIt->dst->executeSegment(executionTarget, segmentIt->segmentStart,
                                            splitMode ? hSignalEvent : nullptr,
                                            0, nullptr, segmentsCrossSyncForExecution);
    if (result != ZE_RESULT_SUCCESS) {
        return result;
    }

    if (multipleSegmentInOrderGraph && this->segmentsCrossSync.barrier.counterAllocation != nullptr) {
        this->patchPreambleBarrierCounter.commitExecution(this->segmentsCrossSync.barrier);
    }

    // add new (1st execution) or replace previous immediate command list completions for a given executable graph (root/branch segment)
    // and save fresh ones of recent from executeSegment
    if (multipleSegmentInOrderGraph && this->segmentsCrossSync.useBarrier == false) {
        segmentIt = this->getOrderedCommands()->begin();
        lastSegment = this->getOrderedCommands()->end();
        while (segmentIt != lastSegment) {
            auto segmentExecutableGraph = segmentIt->dst;
            auto executionCmdList = segmentExecutableGraph->getExecutionTarget();
            // null is for root level graph, get the current command list being executed
            if (executionCmdList == nullptr) {
                executionCmdList = executionTarget;
            }
            auto &cmdListInOrderData = executionCmdList->getInOrderExecInfo();
            UNRECOVERABLE_IF(cmdListInOrderData.get() == nullptr);

            auto immediateCrossSyncIt = std::find_if(graphWideImmediateCountersCrossSyncs.begin(),
                                                     graphWideImmediateCountersCrossSyncs.end(),
                                                     [segmentExecutableGraph](const auto &immediateCompletion) { return immediateCompletion.segmentIdentifier == segmentExecutableGraph; });
            if (immediateCrossSyncIt == graphWideImmediateCountersCrossSyncs.end()) {
                immediateCrossSyncIt = graphWideImmediateCountersCrossSyncs.emplace(graphWideImmediateCountersCrossSyncs.end());
                immediateCrossSyncIt->segmentIdentifier = segmentExecutableGraph;
            }
            immediateCrossSyncIt->counter = cmdListInOrderData->getCounterValue();
            immediateCrossSyncIt->deviceGpuAddress = cmdListInOrderData->getBaseDeviceAddress() + cmdListInOrderData->getAllocationOffset();
            immediateCrossSyncIt->deviceGraphicsAllocation = cmdListInOrderData->getDeviceCounterAllocation();
            immediateCrossSyncIt->devicePartitionCount = cmdListInOrderData->getNumDevicePartitionsToWait();

            ++segmentIt;
        }
    }

    return result;
}

void ExecutableGraph::prepareSegmentsCrossSync(L0::CommandList *executionTarget) {
    auto &crossSync = this->segmentsCrossSync;
    crossSync.patchPreambleCounters = &this->graphWidePatchPreambleCrossSync;
    crossSync.previousCompletions = &this->graphWideImmediateCountersCrossSyncs;
    crossSync.barrier = {};
    crossSync.useBarrier = this->patchPreambleBarrierSupported &&
                           executionTarget->isImmediateQueueWaitForPreambleSaved();

    // without patch preamble counters are not reset, so no synchronization is required
    if (this->usePatchingPreamble == false) {
        return;
    }

    if (crossSync.useBarrier == false) {
        collectPatchPreambleCounters(executionTarget);
        return;
    }

    uint32_t participantsWeight = 0;
    for (const auto &segment : *this->getOrderedCommands()) {
        // every partition of the executor increments barrier counter
        participantsWeight += getSegmentExecutor(segment, executionTarget)->getImmediateQueuePartitionCount();
    }
    this->patchPreambleBarrierCounter.prepareExecution(*executionTarget->getDevice(), participantsWeight, crossSync.barrier);
}

L0::CommandList *ExecutableGraph::getSegmentExecutor(const OrderedCommandsExecutableSegment &segment, L0::CommandList *executionTarget) {
    auto executor = segment.dst->getExecutionTarget();
    return executor != nullptr ? executor : executionTarget;
}

void ExecutableGraph::collectPatchPreambleCounters(L0::CommandList *executionTarget) {
    // retrieve patch preamble counters into graph wide storage to use it for external signal events and cross sync between segments
    auto &rootPatchPreambleCrossSyncItem = this->graphWidePatchPreambleCrossSync.emplace_back();
    executionTarget->getPatchPreambleFullData(rootPatchPreambleCrossSyncItem.counter(), rootPatchPreambleCrossSyncItem.hostAddress(),
                                              rootPatchPreambleCrossSyncItem.hostGpuAddress(), rootPatchPreambleCrossSyncItem.hostAllocation(),
                                              rootPatchPreambleCrossSyncItem.deviceGpuAddress(), rootPatchPreambleCrossSyncItem.deviceAllocation());
    rootPatchPreambleCrossSyncItem.key = executionTarget;

    for (const auto &segment : *this->getOrderedCommands()) {
        auto executionCmdList = segment.dst->getExecutionTarget();
        if (executionCmdList != nullptr) {
            auto &forkPatchPreambleCrossSyncItem = this->graphWidePatchPreambleCrossSync.emplace_back();
            executionCmdList->getPatchPreambleFullData(forkPatchPreambleCrossSyncItem.counter(), forkPatchPreambleCrossSyncItem.hostAddress(),
                                                       forkPatchPreambleCrossSyncItem.hostGpuAddress(), forkPatchPreambleCrossSyncItem.hostAllocation(),
                                                       forkPatchPreambleCrossSyncItem.deviceGpuAddress(), forkPatchPreambleCrossSyncItem.deviceAllocation());
            forkPatchPreambleCrossSyncItem.key = executionCmdList;
        }
    }
}

GraphPatchPreambleBarrierCounter::~GraphPatchPreambleBarrierCounter() {
    if (this->counterNode != nullptr) {
        this->counterNode->returnTag();
    }
}

void GraphPatchPreambleBarrierCounter::prepareExecution(L0::Device &device, uint32_t participantsWeight, PatchPreambleBarrier &outBarrier) {
    UNRECOVERABLE_IF(participantsWeight == 0);

    if (this->counterNode == nullptr) {
        this->counterNode = device.getDeviceInOrderCounterAllocator()->getTag();
        this->counterAllocation = this->counterNode->getBaseGraphicsAllocation()->getGraphicsAllocation(device.getRootDeviceIndex());
        memset(this->counterNode->getCpuBase(), 0x0, sizeof(uint64_t));
        device.getDeviceInOrderCounterAllocator()->notifyTagNodeUpdated(*this->counterNode, 0, sizeof(uint64_t));
        this->counterGpuAddress = this->counterNode->getGpuAddress();
    }

    outBarrier.counterGpuAddress = this->counterGpuAddress;
    outBarrier.counterAllocation = this->counterAllocation;
    outBarrier.arriveValue = this->counterValue + participantsWeight;
    outBarrier.releaseValue = this->counterValue + 2 * participantsWeight;
}

void GraphPatchPreambleBarrierCounter::commitExecution(const PatchPreambleBarrier &barrier) {
    this->counterValue = barrier.releaseValue;
}

ze_result_t ExecutableGraph::executeSegment(L0::CommandList *executionTarget, GraphCommandId segmentStart, ze_event_handle_t hSignalEvent, uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents,
                                            GraphSegmentsCrossSync *segmentsCrossSync) {
    if (nullptr != this->executionTarget) {
        executionTarget = this->executionTarget;
    }
    auto res = executionTarget->ensureImmediateResourcesInitialized();
    if (res != ZE_RESULT_SUCCESS) {
        return res;
    }

    auto segmentIt = this->myOrderedSegments.find(segmentStart);
    if (segmentIt == this->myOrderedSegments.end()) {
        return ZE_RESULT_SUCCESS; // part of preceeding segment
    }

    this->internalCountersCrossSyncs.patchPreambleCrossSyncList.clear();
    this->internalCountersCrossSyncs.immediateCompletionCrossSyncList.clear();
    this->internalCountersCrossSyncs.barrier = {};
    CommandListExecutionInternalOptions internalOptions = {};

    bool countersCrossSyncRequired = false;
    if (segmentsCrossSync != nullptr && segmentsCrossSync->useBarrier) {
        if (segmentsCrossSync->barrier.counterAllocation != nullptr) {
            this->internalCountersCrossSyncs.barrier = segmentsCrossSync->barrier;
            internalOptions.countersCrossSyncContainer = &this->internalCountersCrossSyncs;
        }
    } else if (segmentsCrossSync != nullptr) {
        for (auto &patchPreambleCrossSyncData : *segmentsCrossSync->patchPreambleCounters) {
            if (patchPreambleCrossSyncData.key != executionTarget) {
                countersCrossSyncRequired = true;
                // other command list should be added to sync list
                this->internalCountersCrossSyncs.patchPreambleCrossSyncList.emplace_back(patchPreambleCrossSyncData.counter(),
                                                                                         patchPreambleCrossSyncData.deviceGpuAddress(),
                                                                                         patchPreambleCrossSyncData.deviceAllocation(),
                                                                                         segmentIt->second);
            } else {
                // current command list should add required counter - trigger post sync patch preamble
                internalOptions.patchPreambleRequiredCounter = patchPreambleCrossSyncData.counter();
                internalOptions.patchPreambleRequiredDevicePostSyncGpuAddress = patchPreambleCrossSyncData.deviceGpuAddress();
            }
        }

        if (countersCrossSyncRequired) {
            for (auto &immediateCrossSyncData : *segmentsCrossSync->previousCompletions) {
                // no need to add current segment to the immediate completions
                // these are guarded either by pipe control (same engine) or by patch preamble wait sync operation in a queue
                if (immediateCrossSyncData.segmentIdentifier != this) {
                    this->internalCountersCrossSyncs.immediateCompletionCrossSyncList.emplace_back(immediateCrossSyncData.counter,
                                                                                                   immediateCrossSyncData.deviceGpuAddress,
                                                                                                   immediateCrossSyncData.deviceGraphicsAllocation,
                                                                                                   immediateCrossSyncData.devicePartitionCount);
                }
            }
            internalOptions.countersCrossSyncContainer = &this->internalCountersCrossSyncs;
            UNRECOVERABLE_IF(internalOptions.patchPreambleRequiredCounter == 0 || internalOptions.patchPreambleRequiredDevicePostSyncGpuAddress == 0);
        }
    }
    if (this->externalCbEventStorage->externalCbSignalEventsPresent() && countersCrossSyncRequired == false) {
        // here read patch preamble counter from attached signal cb events into immediate command list execution parameters -> passing to actual patch preamble post sync ops
        // no need to get the patch preamble counter if counters cross sync is used - it is already being passed to the command list execution
        this->externalCbEventStorage->getPreambleCounterAndDeviceGpuAddress(this->executionTarget,
                                                                            internalOptions.patchPreambleRequiredCounter,
                                                                            internalOptions.patchPreambleRequiredDevicePostSyncGpuAddress);
    }

    ze_command_list_handle_t hCmdList = segmentIt->second->toHandle();
    executionTarget->setPatchingPreamble(this->usePatchingPreamble);
    res = executionTarget->appendCommandLists(1, &hCmdList, hSignalEvent, numWaitEvents, phWaitEvents, internalOptions);
    executionTarget->setPatchingPreamble(false);
    return res;
}

void recordHandleWaitEventsFromNextCommand(L0::CommandList &srcCmdList, Graph *&captureTarget, std::span<ze_event_handle_t> events) {
    if (captureTarget) {
        // already recording, look for joins
        for (auto evh : events) {
            auto *potentialJoinEvent = L0::Event::fromHandle(evh);
            auto signalFromCmdList = potentialJoinEvent->getRecordedSignalFrom();
            if (nullptr == signalFromCmdList) {
                continue;
            }
            captureTarget->tryJoinOnNextCommand(*signalFromCmdList, *potentialJoinEvent);
        }
    } else {
        // not recording yet, look for forks
        for (auto evh : events) {
            auto *potentialForkEvent = L0::Event::fromHandle(evh);
            auto signalFromCmdList = potentialForkEvent->getRecordedSignalFrom();
            if (nullptr == signalFromCmdList) {
                continue;
            }

            signalFromCmdList->getGraphCaptureTarget()->forkTo(srcCmdList, captureTarget, *potentialForkEvent);
        }
    }
}

void recordHandleSignalEventFromPreviousCommand(L0::CommandList &srcCmdList, Graph &captureTarget, ze_event_handle_t event) {
    if (nullptr == event) {
        return;
    }

    captureTarget.registerSignallingEventFromPreviousCommand(*L0::Event::fromHandle(event));
}

void releaseRecordedSignalForEagerCommand(ze_event_handle_t event) {
    if (nullptr == event) {
        return;
    }

    auto *signalEvent = L0::Event::fromHandle(event);
    if (signalEvent->isCounterBasedExplicitlyEnabled() && (false == L0::Event::isAggregatedEvent(signalEvent))) {
        // released in assignInOrderExecInfoToEvent once the eager append binds the event
        return;
    }
    signalEvent->setRecordedSignalEntry({});
}

bool isGraphCapturingAllowed(const L0::CommandList &srcCmdList) {
    return srcCmdList.isImmediateType() && (false == srcCmdList.isInSynchronousMode());
}

bool isGraphInstantiationTarget(const L0::CommandList &srcCmdList) {
    return srcCmdList.getIsGraphInstantiationTarget();
}

const Graph *getCaptureSessionGraph(const Graph *captureTarget, std::span<ze_event_handle_t> waitEvents) {
    if (nullptr != captureTarget) {
        return captureTarget;
    }
    for (const auto &event : waitEvents) {
        if (const auto *signalFromCmdList = L0::Event::fromHandle(event)->getRecordedSignalFrom()) {
            return signalFromCmdList->getGraphCaptureTarget();
        }
    }
    return nullptr;
}

bool usesForkEvents(std::span<ze_event_handle_t> events) {
    for (const auto &event : events) {
        if (L0::Event::fromHandle(event)->getRecordedSignalFrom()) {
            return true;
        }
    }
    return false;
}

bool waitsOnGraphInternalEvents(std::span<ze_event_handle_t> waitEvents) {
    for (const auto &hEvent : waitEvents) {
        const auto *event = L0::Event::fromHandle(hEvent);
        if (event->isCapturedGraphInternalEvent() || event->getIsSignalledAsGraphInternalEvent()) {
            return true;
        }
    }
    return false;
}

bool waitsOnCbEventSignalledOutsideGraph(std::span<ze_event_handle_t> waitEvents, bool apiRequiredCurrentFlag) {
    for (const auto &hEvent : waitEvents) {
        auto *event = L0::Event::fromHandle(hEvent);
        if ((false == event->isCounterBasedExplicitlyEnabled()) || event->isExternalForCurrentSignal() || apiRequiredCurrentFlag ||
            L0::Event::isAggregatedEvent(event) || (nullptr != event->getRecordedSignalFrom())) {
            continue;
        }
        if (event->getInOrderExecEventHelper().isDataAssigned() || event->getIsSignalledAsGraphInternalEvent()) {
            return true;
        }
    }
    return false;
}

bool usesForkEventsFromOtherSession(const Graph *session, std::span<ze_event_handle_t> events) {
    for (const auto &event : events) {
        const auto *signalFromCmdList = L0::Event::fromHandle(event)->getRecordedSignalFrom();
        if (nullptr == signalFromCmdList) {
            continue; // not a fork/join event
        }
        const auto *eventSession = signalFromCmdList->getGraphCaptureTarget();
        if (nullptr == eventSession) {
            continue; // that command list is no longer capturing, so the event belongs to no session
        }
        if (session != eventSession->getRootGraph()) {
            return true;
        }
    }
    return false;
}

bool getGraphExternalWaitEventFlagFromPNext(const void *pNext) {
    CmdListWaitEventParameters waitEventsParameters = {};
    [[maybe_unused]] auto ret = L0::CommandList::obtainWaitEventParamsFromExtensions(static_cast<const ze_base_desc_t *>(pNext), waitEventsParameters);
    DEBUG_BREAK_IF(ret != ZE_RESULT_SUCCESS);
    return waitEventsParameters.apiRequestForGraphExternal;
}

bool getGraphExternalSignalEventFlagFromPNext(const void *pNext) {
    CmdListSignalEventParameters signalEventParameters = {};
    [[maybe_unused]] auto ret = L0::CommandList::obtainSignalEventParamsFromExtensions(static_cast<const ze_base_desc_t *>(pNext), signalEventParameters);
    DEBUG_BREAK_IF(ret != ZE_RESULT_SUCCESS);
    return signalEventParameters.apiRequestForGraphExternal;
}

bool isGraphNodeDescriptorPresent(const void *pNext) {
    return nullptr != findGraphNodeDescriptor(pNext);
}

bool areGraphNodeDescriptorFlagsSupported(ze_command_list_handle_t hCommandList, const void *pNext) {
    auto graphNodeDesc = findGraphNodeDescriptor(pNext);
    if (nullptr == graphNodeDesc) {
        return true;
    }
    const auto requestedFlags = resolveGraphNodeFlags(graphNodeDesc->flags);
    const auto supportedFlags = getDeviceMutableGraphCapabilities(*CommandList::fromHandle(hCommandList));
    return 0u == (requestedFlags & ~supportedFlags);
}

struct VisitContext {
    explicit VisitContext(const ze_command_visit_ext_desc_t *desc)
        : desc(desc),
          userData(desc->userData),
          hReappendTargetCommandList(desc->hReappendTargetCommandList),
          preAction(desc->beforeDefaultOpClb),
          defaultOp(desc->defaultOp),
          postAction(desc->afterDefaultOpClb) {
    }

    ze_result_t initialize() {
        L0::PNextRange pnexts{desc->pNext};
        for (auto &pnext : pnexts) {
            if ((pnext.stype != ZE_STRUCTURE_TYPE_CONCRETE_VISITOR_EXT_DESC) && (pnext.stype != ZEX_STRUCTURE_TYPE_CONCRETE_VISITOR_EXT_DESC)) {
                return ZE_RESULT_ERROR_INVALID_ENUMERATION;
            }
            const auto &concreteVisitor = reinterpret_cast<const ze_concrete_visitor_ext_desc_t &>(pnext);
            if (nullptr == concreteVisitor.fname) {
                return ZE_RESULT_ERROR_INVALID_NULL_POINTER;
            }
            do {
#define RR_CAPTURED_API(X)                                                                   \
    {                                                                                        \
        constexpr std::string_view apiName = #X;                                             \
        if (apiName == concreteVisitor.fname) {                                              \
            visitorCallbacks[static_cast<size_t>(CaptureApi::X)] = concreteVisitor.callback; \
            break;                                                                           \
        }                                                                                    \
    }
                RR_CAPTURED_APIS()
#undef RR_CAPTURED_API
            } while (false);
        }

        return ZE_RESULT_SUCCESS;
    }

    const ze_command_visit_ext_desc_t *desc = nullptr;
    void *userData = nullptr;
    ze_command_list_handle_t hReappendTargetCommandList = nullptr;
    ze_command_visit_ext_default_op_callback_t preAction = nullptr;
    ze_command_visit_ext_default_op_t defaultOp = ZE_COMMAND_VISIT_EXT_DEFAULT_OP_IGNORE;
    ze_command_visit_ext_default_op_callback_t postAction = nullptr;
    void *visitorCallbacks[numCapturedApis] = {};
};

ze_result_t Graph::visit(const ze_command_visit_ext_desc_t *desc) {
    if (nullptr == desc) {
        return ZE_RESULT_ERROR_INVALID_NULL_POINTER;
    }

    VisitContext visitContext{desc};
    auto visitCtxInitResult = visitContext.initialize();
    if (ZE_RESULT_SUCCESS != visitCtxInitResult) {
        return visitCtxInitResult;
    }

    for (auto &seg : *orderedCommands) {
        // explicit reappend target applies only to root level recording, forks reappend to their original command lists
        bool isRootLevelSegment = (seg.subgraph->getRootGraph() == seg.subgraph);
        visitContext.hReappendTargetCommandList = isRootLevelSegment ? desc->hReappendTargetCommandList : nullptr;

        auto &allCommands = seg.subgraph->recordedApiCommands;
        for (CapturedCommandId cmdId = seg.subBegin; cmdId < seg.subBegin + seg.numCommands; ++cmdId) {
            auto result = allCommands.visit(cmdId, visitContext);
            if (ZE_RESULT_SUCCESS != result) {
                return result;
            }
        }
    }

    return ZE_RESULT_SUCCESS;
}

ze_result_t RecordedApiCommands::visit(const ze_command_visit_ext_desc_t *desc) {
    VisitContext visitContext{desc};
    auto visitCtxInitResult = visitContext.initialize();
    if (ZE_RESULT_SUCCESS != visitCtxInitResult) {
        return visitCtxInitResult;
    }

    for (CapturedCommandId id = 0; id < this->commands.size(); ++id) {
        auto result = this->visit(id, visitContext);
        if (ZE_RESULT_SUCCESS != result) {
            return result;
        }
    }

    return ZE_RESULT_SUCCESS;
}

ze_result_t RecordedApiCommands::visit(CapturedCommandId id, VisitContext &visitContext) {
    if (id >= this->commands.size()) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    ClosureInstantiateContext instantiateContext{};

    auto &cmdIt = this->commands[id];
    switch (static_cast<CaptureApi>(cmdIt.index())) {
#define RR_CAPTURED_API(X)                                                                                                                                       \
    case CaptureApi::X: {                                                                                                                                        \
        auto &cmd = std::get<static_cast<size_t>(CaptureApi::X)>(cmdIt);                                                                                         \
        const char *apiName = #X;                                                                                                                                \
        if (visitContext.visitorCallbacks[static_cast<size_t>(CaptureApi::X)]) {                                                                                 \
            auto ret = cmd.invokeVisitor(visitContext.visitorCallbacks[static_cast<size_t>(CaptureApi::X)], visitContext.userData, externalStorage);             \
            if (ZE_RESULT_SUCCESS != ret) {                                                                                                                      \
                return ret;                                                                                                                                      \
            }                                                                                                                                                    \
        } else {                                                                                                                                                 \
            auto signalEvent = getClosureSignalEvent<CaptureApi::X>(cmd.apiArgs);                                                                                \
            auto waitEventsList = getClosureWaitEventsList<CaptureApi::X>(cmd.apiArgs, cmd.indirectArgs, externalStorage);                                       \
            ze_event_handle_t *waitEvents = waitEventsList.empty() ? nullptr : waitEventsList.data();                                                            \
            uint32_t numWaitEvents = static_cast<uint32_t>(waitEventsList.size());                                                                               \
            if (visitContext.preAction) {                                                                                                                        \
                visitContext.preAction(apiName, visitContext.userData, &numWaitEvents, &waitEvents, &signalEvent);                                               \
            }                                                                                                                                                    \
            if (ZE_COMMAND_VISIT_EXT_DEFAULT_OP_REAPPEND == visitContext.defaultOp) {                                                                            \
                EventParams events{.hSignalEvent = signalEvent, .numWaitEvents = numWaitEvents, .phWaitEvents = waitEvents};                                     \
                auto ret = cmd.instantiateTo(L0::CommandList::fromHandle(visitContext.hReappendTargetCommandList), externalStorage, instantiateContext, events); \
                if (ZE_RESULT_SUCCESS != ret) {                                                                                                                  \
                    return ret;                                                                                                                                  \
                }                                                                                                                                                \
            }                                                                                                                                                    \
            if (visitContext.postAction) {                                                                                                                       \
                visitContext.postAction(apiName, visitContext.userData, &numWaitEvents, &waitEvents, &signalEvent);                                              \
            }                                                                                                                                                    \
        }                                                                                                                                                        \
    } break;

        RR_CAPTURED_APIS()
#undef RR_CAPTURED_API

    default:
        UNREACHABLE();
    }

    return ZE_RESULT_SUCCESS;
}

} // namespace L0
