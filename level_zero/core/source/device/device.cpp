/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/core/source/device/device.h"

#include "shared/source/assert_handler/assert_handler.h"
#include "shared/source/built_ins/built_ins.h"
#include "shared/source/built_ins/sip.h"
#include "shared/source/command_container/implicit_scaling.h"
#include "shared/source/command_stream/command_stream_receiver.h"
#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/debug_settings/debugger_logging.h"
#include "shared/source/device/device.h"
#include "shared/source/device/device_info.h"
#include "shared/source/device/sub_device.h"
#include "shared/source/execution_environment/execution_environment.h"
#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/source/helpers/aligned_memory.h"
#include "shared/source/helpers/bindless_heaps_helper.h"
#include "shared/source/helpers/bit_helpers.h"
#include "shared/source/helpers/compiler_product_helper.h"
#include "shared/source/helpers/constants.h"
#include "shared/source/helpers/driver_model_type.h"
#include "shared/source/helpers/engine_node_helper.h"
#include "shared/source/helpers/file_io.h"
#include "shared/source/helpers/fill_pattern_tag_node.h"
#include "shared/source/helpers/gfx_core_helper.h"
#include "shared/source/helpers/hw_info.h"
#include "shared/source/helpers/image_implicit_args_tag_node.h"
#include "shared/source/helpers/in_order_cmd_helpers.h"
#include "shared/source/helpers/path.h"
#include "shared/source/helpers/product_config_helper.h"
#include "shared/source/helpers/queue_priority.h"
#include "shared/source/helpers/ray_tracing_helper.h"
#include "shared/source/helpers/required_libs_helpers.h"
#include "shared/source/helpers/surface_format_info.h"
#include "shared/source/helpers/topology_map.h"
#include "shared/source/host_function/host_function_allocator.h"
#include "shared/source/indirect_heap/indirect_heap.h"
#include "shared/source/kernel/kernel_properties.h"
#include "shared/source/memory_manager/allocation_properties.h"
#include "shared/source/memory_manager/allocations_list.h"
#include "shared/source/memory_manager/memory_manager.h"
#include "shared/source/memory_manager/memory_operations_status.h"
#include "shared/source/memory_manager/unified_memory_manager.h"
#include "shared/source/memory_manager/unified_memory_properties.h"
#include "shared/source/os_interface/driver_info.h"
#include "shared/source/os_interface/os_context.h"
#include "shared/source/os_interface/os_interface.h"
#include "shared/source/os_interface/os_time.h"
#include "shared/source/os_interface/product_helper.h"
#include "shared/source/release_helpers/release_helper/release_helper.h"
#include "shared/source/utilities/io_functions.h"
#include "shared/source/utilities/tag_allocator.h"

#include "level_zero/core/source/builtin/builtin_functions_lib.h"
#include "level_zero/core/source/cache/cache_reservation.h"
#include "level_zero/core/source/cmdlist/cmdlist.h"
#include "level_zero/core/source/cmdqueue/cmdqueue.h"
#include "level_zero/core/source/context/context.h"
#include "level_zero/core/source/device/bcs_split.h"
#include "level_zero/core/source/driver/driver_handle.h"
#include "level_zero/core/source/fabric/fabric.h"
#include "level_zero/core/source/gfx_core_helpers/l0_gfx_core_helper.h"
#include "level_zero/core/source/helpers/properties_parser.h"
#include "level_zero/core/source/image/image.h"
#include "level_zero/core/source/image/image_implicit_args.h"
#include "level_zero/core/source/module/module.h"
#include "level_zero/core/source/module/module_build_log.h"
#include "level_zero/core/source/mutable_cmdlist/mutable_cmdlist.h"
#include "level_zero/core/source/sampler/sampler.h"
#include "level_zero/driver_experimental/zex_graph.h"
#include "level_zero/driver_experimental/zex_memory.h"
#include "level_zero/driver_experimental/zex_module.h"
#include "level_zero/tools/source/debug/debug_session.h"
#include "level_zero/tools/source/metrics/metric.h"
#include "level_zero/tools/source/sysman/sysman.h"
#include "level_zero/ze_api.h"

#include "encode_surface_state_args.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <numeric>
#include <ranges>
#include <string_view>
#include <unordered_map>

namespace L0 {

Device::Device() {
    bcsSplit = std::make_unique<BcsSplit>(*this);
};

void Device::bcsSplitReleaseResources() {
    bcsSplit->releaseResources(true);
}

void Device::setDriverHandle(DriverHandle *driverHandle) {
    this->driverHandle = driverHandle;
}

ze_result_t Device::getStatus() {
    if (this->resourcesReleased) {
        return ZE_RESULT_ERROR_DEVICE_LOST;
    }
    auto engines = neoDevice->getAllEngines();
    for (auto &engine : engines) {
        auto csr = engine.commandStreamReceiver;
        if (csr->isGpuHangDetected()) {
            return ZE_RESULT_ERROR_DEVICE_LOST;
        }
    }
    return ZE_RESULT_SUCCESS;
}

ze_result_t Device::canAccessPeer(ze_device_handle_t hPeerDevice, ze_bool_t *value) {
    *value = neoDevice->canAccessPeer(fromHandle(hPeerDevice)->getNEODevice());

    return ZE_RESULT_SUCCESS;
}

ze_result_t Device::createCommandList(const ze_command_list_desc_t *desc,
                                      ze_command_list_handle_t *commandList,
                                      uint32_t estimatedNumberOfCommands) {
    if (!this->isQueueGroupOrdinalValid(desc->commandQueueGroupOrdinal)) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    uint32_t index = 0;
    uint32_t commandQueueGroupOrdinal = desc->commandQueueGroupOrdinal;
    NEO::SynchronizedDispatchMode syncDispatchMode = NEO::SynchronizedDispatchMode::disabled;
    bool copyOffloadHint = NEO::isValueSet(desc->flags, ZE_COMMAND_LIST_FLAG_COPY_OFFLOAD_HINT);
    adjustCommandQueueDesc(commandQueueGroupOrdinal, index);

    NEO::EngineGroupType engineGroupType = getEngineGroupTypeForOrdinal(commandQueueGroupOrdinal);

    ze_result_t returnValue = ZE_RESULT_SUCCESS;

    Device::CmdListCreateFunPtrT createCommandList = &CommandList::create;

    auto pNext = reinterpret_cast<const ze_base_desc_t *>(desc->pNext);

    while (pNext) {
        auto syncDispatchModeVal = getSyncDispatchMode(pNext);
        if (syncDispatchModeVal.has_value()) {
            syncDispatchMode = syncDispatchModeVal.value();
        }

        auto newCreateFunc = getCmdListCreateFunc(pNext);
        if (newCreateFunc) {
            createCommandList = newCreateFunc;
        }

        if (static_cast<uint32_t>(pNext->stype) == ZEX_INTEL_STRUCTURE_TYPE_QUEUE_COPY_OPERATIONS_OFFLOAD_HINT_EXP_PROPERTIES) {
            copyOffloadHint = reinterpret_cast<const zex_intel_queue_copy_operations_offload_hint_exp_desc_t *>(pNext)->copyOffloadEnabled;
        }

        pNext = reinterpret_cast<const ze_base_desc_t *>(pNext->pNext);
    }

    *commandList = createCommandList(this, engineGroupType, desc->flags, returnValue, false, estimatedNumberOfCommands);

    if (returnValue != ZE_RESULT_SUCCESS) {
        return returnValue;
    }

    auto cmdList = CommandList::fromHandle(*commandList);
    UNRECOVERABLE_IF(cmdList == nullptr);

    cmdList->setOrdinal(desc->commandQueueGroupOrdinal);

    if (syncDispatchMode != NEO::SynchronizedDispatchMode::disabled) {
        if (cmdList->isInOrderExecutionEnabled()) {
            cmdList->enableSynchronizedDispatch(syncDispatchMode);
        } else {
            returnValue = ZE_RESULT_ERROR_INVALID_ARGUMENT;
        }
    }

    auto &productHelper = getProductHelper();
    auto isBcsPreferredForCopyOffload = NEO::debugManager.flags.EnableBlitterForEnqueueOperations.getIfNotDefault(productHelper.blitEnqueuePreferred(false));
    const bool copyOffloadModeSupported = (getL0GfxCoreHelper().getDefaultCopyOffloadMode(productHelper.useAdditionalBlitProperties()) != CopyOffloadModes::dualStream) ||
                                          productHelper.isDualStreamCopyOffloadForRegularCmdListSupported();
    const bool copyOffloadAllowed = cmdList->isInOrderExecutionEnabled() && !getGfxCoreHelper().crossEngineCacheFlushRequired() && isBcsPreferredForCopyOffload && copyOffloadModeSupported;

    if (copyOffloadHint && copyOffloadAllowed) {
        cmdList->enableCopyOperationOffload();
        cmdList->enableBcsSplit();
    }

    if (returnValue != ZE_RESULT_SUCCESS) {
        cmdList->destroy();
        cmdList = nullptr;
        *commandList = nullptr;
    }

    return returnValue;
}

ze_result_t Device::createCommandListImmediate(const ze_command_queue_desc_t *desc,
                                               ze_command_list_handle_t *phCommandList,
                                               uint8_t powerHint) {

    ze_command_queue_desc_t commandQueueDesc = *desc;

    if (!this->isQueueGroupOrdinalValid(commandQueueDesc.ordinal)) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    adjustCommandQueueDesc(commandQueueDesc.ordinal, commandQueueDesc.index);

    NEO::EngineGroupType engineGroupType = getEngineGroupTypeForOrdinal(commandQueueDesc.ordinal);

    ze_result_t returnValue = ZE_RESULT_SUCCESS;
    *phCommandList = CommandList::createImmediate(this, &commandQueueDesc, false, engineGroupType, returnValue, powerHint);
    if (returnValue == ZE_RESULT_SUCCESS) {
        CommandList::fromHandle(*phCommandList)->setOrdinal(commandQueueDesc.ordinal);
    }

    return returnValue;
}

void Device::adjustCommandQueueDesc(uint32_t &ordinal, uint32_t &index) {
    auto nodeOrdinal = NEO::debugManager.flags.NodeOrdinal.get();
    if (nodeOrdinal != -1) {
        const NEO::HardwareInfo &hwInfo = neoDevice->getHardwareInfo();
        const NEO::GfxCoreHelper &gfxCoreHelper = neoDevice->getGfxCoreHelper();
        auto &engineGroups = getActiveDevice()->getRegularEngineGroups();

        auto engineType = NEO::EngineHelpers::remapEngineTypeToHwSpecific(static_cast<aub_stream::EngineType>(nodeOrdinal), neoDevice->getRootDeviceEnvironment());

        auto engineGroupType = gfxCoreHelper.getEngineGroupType(engineType, NEO::EngineUsage::regular, hwInfo);
        uint32_t currentEngineIndex = 0u;
        for (const auto &engine : engineGroups) {
            if (engine.engineGroupType == engineGroupType) {
                ordinal = currentEngineIndex;
                break;
            }
            currentEngineIndex++;
        }
        currentEngineIndex = 0u;
        for (const auto &engine : engineGroups[ordinal].engines) {
            if (engine.getEngineType() == static_cast<aub_stream::EngineType>(nodeOrdinal)) {
                index = currentEngineIndex;
                break;
            }
            currentEngineIndex++;
        }
    }
}

ze_result_t Device::createCommandQueue(const ze_command_queue_desc_t *desc,
                                       ze_command_queue_handle_t *commandQueue,
                                       uint8_t powerHint) {
    NEO::CommandStreamReceiver *csr = nullptr;

    ze_command_queue_desc_t commandQueueDesc = *desc;
    adjustCommandQueueDesc(commandQueueDesc.ordinal, commandQueueDesc.index);

    if (!this->isQueueGroupOrdinalValid(commandQueueDesc.ordinal)) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    bool isCopyOnly = NEO::EngineHelper::isCopyOnlyEngineType(getEngineGroupTypeForOrdinal(commandQueueDesc.ordinal));

    auto queueProperties = CommandQueue::extractQueueProperties(*desc);

    bool queueOwnershipTaken = false;
    auto ret = getCsrForOrdinalAndIndex(&csr, commandQueueDesc.ordinal, commandQueueDesc.index, commandQueueDesc.priority, queueProperties.priorityLevel, powerHint, &queueOwnershipTaken);
    if (ret != ZE_RESULT_SUCCESS) {
        return ret;
    }

    UNRECOVERABLE_IF(csr == nullptr);

    ze_result_t returnValue = ZE_RESULT_SUCCESS;
    *commandQueue = CommandQueue::create(this, csr, &commandQueueDesc, isCopyOnly, false, false, returnValue);
    if (*commandQueue != nullptr) {
        CommandQueue::fromHandle(*commandQueue)->setQueueThrottle(queueProperties.throttle);
    }
    if (queueOwnershipTaken) {
        if (*commandQueue != nullptr) {
            CommandQueue::fromHandle(*commandQueue)->takeCsrQueueOwnership(queueProperties.priorityLevel, powerHint);
        } else {
            csr->releaseQueueOwnership();
        }
    }
    return returnValue;
}

void Device::populateSubDeviceCopyEngineGroups() {
    NEO::Device *activeDevice = this->getActiveDevice();
    if (this->isImplicitScalingCapable() == false || activeDevice->getNumSubDevices() == 0) {
        return;
    }

    for (auto &subDevice : activeDevice->getSubDevices()) {
        if (subDevice) {

            NEO::Device *activeSubDevice = subDevice;

            auto &subDeviceEngineGroups = activeSubDevice->getRegularEngineGroups();
            uint32_t numSubDeviceEngineGroups = static_cast<uint32_t>(subDeviceEngineGroups.size());

            for (uint32_t subDeviceQueueGroupsIter = 0; subDeviceQueueGroupsIter < numSubDeviceEngineGroups; subDeviceQueueGroupsIter++) {
                if (NEO::EngineHelper::isCopyOnlyEngineType(subDeviceEngineGroups[subDeviceQueueGroupsIter].engineGroupType)) {
                    subDeviceCopyEngineGroups.push_back(subDeviceEngineGroups[subDeviceQueueGroupsIter]);
                }
            }

            if (!activeDevice->getRootDeviceEnvironment().isExposeSingleDeviceMode()) {
                break;
            }
        }
    }
}

uint32_t Device::getCopyQueueGroupsFromSubDevice(uint32_t numberOfSubDeviceCopyEngineGroupsRequested,
                                                 ze_command_queue_group_properties_t *pCommandQueueGroupProperties) {
    uint32_t numSubDeviceCopyEngineGroups = static_cast<uint32_t>(this->subDeviceCopyEngineGroups.size());

    if (pCommandQueueGroupProperties == nullptr) {
        return numSubDeviceCopyEngineGroups;
    }

    auto &rootDeviceEnv = this->neoDevice->getRootDeviceEnvironment();
    auto &l0GfxCoreHelper = rootDeviceEnv.getHelper<L0GfxCoreHelper>();

    uint32_t subDeviceQueueGroupsIter = 0;
    for (; subDeviceQueueGroupsIter < std::min(numSubDeviceCopyEngineGroups, numberOfSubDeviceCopyEngineGroupsRequested); subDeviceQueueGroupsIter++) {
        pCommandQueueGroupProperties[subDeviceQueueGroupsIter].flags = ZE_COMMAND_QUEUE_GROUP_PROPERTY_FLAG_COPY;
        pCommandQueueGroupProperties[subDeviceQueueGroupsIter].maxMemoryFillPatternSize = l0GfxCoreHelper.getMaxFillPatternSizeForCopyEngine();
        pCommandQueueGroupProperties[subDeviceQueueGroupsIter].numQueues = static_cast<uint32_t>(this->subDeviceCopyEngineGroups[subDeviceQueueGroupsIter].engines.size());
    }

    return subDeviceQueueGroupsIter;
}

uint32_t Device::getCopyEngineOrdinal() const {
    auto retVal = tryGetCopyEngineOrdinal();
    UNRECOVERABLE_IF(!retVal.has_value());
    return retVal.value();
}

std::optional<uint32_t> Device::tryGetCopyEngineOrdinal() const {
    auto &engineGroups = neoDevice->getRegularEngineGroups();
    uint32_t i = 0;
    for (; i < static_cast<uint32_t>(engineGroups.size()); i++) {
        if (engineGroups[i].engineGroupType == NEO::EngineGroupType::copy) {
            return i;
        }
    }

    if (this->subDeviceCopyEngineGroups.size() != 0) {
        return i;
    }
    return std::nullopt;
}

ze_result_t Device::getCommandQueueGroupProperties(uint32_t *pCount,
                                                   ze_command_queue_group_properties_t *pCommandQueueGroupProperties) {
    NEO::Device *activeDevice = getActiveDevice();
    auto &engineGroups = activeDevice->getRegularEngineGroups();
    uint32_t numEngineGroups = static_cast<uint32_t>(engineGroups.size());

    uint32_t numSubDeviceCopyEngineGroups = getCopyQueueGroupsFromSubDevice(std::numeric_limits<uint32_t>::max(), nullptr);

    uint32_t totalEngineGroups = numEngineGroups + numSubDeviceCopyEngineGroups;

    uint32_t additionalEngines = getAdditionalEngines(std::numeric_limits<uint32_t>::max(), nullptr);
    totalEngineGroups += additionalEngines;

    if (*pCount == 0) {
        *pCount = totalEngineGroups;
        return ZE_RESULT_SUCCESS;
    }

    auto &rootDeviceEnv = this->neoDevice->getRootDeviceEnvironment();
    auto &l0GfxCoreHelper = rootDeviceEnv.getHelper<L0GfxCoreHelper>();

    *pCount = std::min(totalEngineGroups, *pCount);
    for (uint32_t i = 0; i < std::min(numEngineGroups, *pCount); i++) {
        if (engineGroups[i].engineGroupType == NEO::EngineGroupType::renderCompute) {
            pCommandQueueGroupProperties[i].flags = ZE_COMMAND_QUEUE_GROUP_PROPERTY_FLAG_COMPUTE |
                                                    ZE_COMMAND_QUEUE_GROUP_PROPERTY_FLAG_COPY |
                                                    ZE_COMMAND_QUEUE_GROUP_PROPERTY_FLAG_METRICS |
                                                    ZE_COMMAND_QUEUE_GROUP_PROPERTY_FLAG_COOPERATIVE_KERNELS;
            pCommandQueueGroupProperties[i].maxMemoryFillPatternSize = std::numeric_limits<size_t>::max();
        }
        if (engineGroups[i].engineGroupType == NEO::EngineGroupType::compute) {
            pCommandQueueGroupProperties[i].flags = ZE_COMMAND_QUEUE_GROUP_PROPERTY_FLAG_COMPUTE |
                                                    ZE_COMMAND_QUEUE_GROUP_PROPERTY_FLAG_COPY |
                                                    ZE_COMMAND_QUEUE_GROUP_PROPERTY_FLAG_COOPERATIVE_KERNELS;
            pCommandQueueGroupProperties[i].maxMemoryFillPatternSize = std::numeric_limits<size_t>::max();
        }
        if (engineGroups[i].engineGroupType == NEO::EngineGroupType::copy || engineGroups[i].engineGroupType == NEO::EngineGroupType::linkedCopy) {
            pCommandQueueGroupProperties[i].flags = ZE_COMMAND_QUEUE_GROUP_PROPERTY_FLAG_COPY;
            pCommandQueueGroupProperties[i].maxMemoryFillPatternSize = l0GfxCoreHelper.getMaxFillPatternSizeForCopyEngine();
        }

        pCommandQueueGroupProperties[i].numQueues = static_cast<uint32_t>(engineGroups[i].engines.size());
    }

    if (*pCount > numEngineGroups) {
        uint32_t remainingCopyEngineGroups = *pCount - numEngineGroups - additionalEngines;
        getCopyQueueGroupsFromSubDevice(remainingCopyEngineGroups, &pCommandQueueGroupProperties[numEngineGroups]);
    }

    if (*pCount > (numEngineGroups + numSubDeviceCopyEngineGroups)) {
        getAdditionalEngines(additionalEngines, &pCommandQueueGroupProperties[numEngineGroups + numSubDeviceCopyEngineGroups]);
    }

    return ZE_RESULT_SUCCESS;
}

ze_result_t Device::createImage(const ze_image_desc_t *desc, ze_image_handle_t *phImage) {
    Image *pImage = nullptr;

    if (neoDevice->getDeviceInfo().imageSupport == false) {
        *phImage = nullptr;
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }

    auto result = Image::create(this, desc, &pImage);
    if (result == ZE_RESULT_SUCCESS) {
        *phImage = pImage->toHandle();
    }

    return result;
}

ze_result_t Device::createSampler(const ze_sampler_desc_t *desc,
                                  ze_sampler_handle_t *sampler) {
    *sampler = Sampler::create(this, desc);
    if (*sampler == nullptr) {
        return ZE_RESULT_ERROR_UNINITIALIZED;
    } else {
        return ZE_RESULT_SUCCESS;
    }
}

ze_result_t Device::createModule(const ze_module_desc_t *desc, ze_module_handle_t *module,
                                 ze_module_build_log_handle_t *buildLog, ModuleType type) {
    ModuleBuildLog *moduleBuildLog = nullptr;

    if (buildLog) {
        moduleBuildLog = ModuleBuildLog::create();
        *buildLog = moduleBuildLog->toHandle();
    }

    ze_result_t result = ZE_RESULT_SUCCESS;
    auto modulePtr = Module::create(this, desc, moduleBuildLog, type, &result);
    if (modulePtr != nullptr) {
        *module = modulePtr;
    }

    return result;
}

ze_result_t Device::getComputeProperties(ze_device_compute_properties_t *pComputeProperties) {
    const auto &deviceInfo = this->neoDevice->getDeviceInfo();

    pComputeProperties->maxTotalGroupSize = static_cast<uint32_t>(deviceInfo.maxWorkGroupSize);

    pComputeProperties->maxGroupSizeX = static_cast<uint32_t>(deviceInfo.maxWorkItemSizes[0]);
    pComputeProperties->maxGroupSizeY = static_cast<uint32_t>(deviceInfo.maxWorkItemSizes[1]);
    pComputeProperties->maxGroupSizeZ = static_cast<uint32_t>(deviceInfo.maxWorkItemSizes[2]);

    pComputeProperties->maxGroupCountX = std::numeric_limits<uint32_t>::max();
    pComputeProperties->maxGroupCountY = std::numeric_limits<uint32_t>::max();
    pComputeProperties->maxGroupCountZ = std::numeric_limits<uint32_t>::max();

    pComputeProperties->maxSharedLocalMemory = static_cast<uint32_t>(deviceInfo.localMemSize);

    pComputeProperties->numSubGroupSizes = static_cast<uint32_t>(deviceInfo.maxSubGroups.size());

    for (uint32_t i = 0; i < pComputeProperties->numSubGroupSizes; ++i) {
        pComputeProperties->subGroupSizes[i] = static_cast<uint32_t>(deviceInfo.maxSubGroups[i]);
    }

    void *pNext = pComputeProperties->pNext;
    while (pNext) {
        auto extendedProperties = reinterpret_cast<ze_base_properties_t *>(pNext);
        if (extendedProperties->stype == ZE_STRUCTURE_TYPE_DEVICE_COMPUTE_DOTPRODUCT_EXT_PROPERTIES) {
            getDotProductProperties(extendedProperties);
        } else {
            return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
        }
        pNext = extendedProperties->pNext;
    }

    return ZE_RESULT_SUCCESS;
}

NEO::EngineGroupType Device::getInternalEngineGroupType() {
    auto &gfxCoreHelper = neoDevice->getGfxCoreHelper();
    auto internalEngine = this->getActiveDevice()->getInternalEngine();
    auto internalEngineType = internalEngine.getEngineType();
    auto internalEngineUsage = internalEngine.getEngineUsage();
    return gfxCoreHelper.getEngineGroupType(internalEngineType, internalEngineUsage, getHwInfo());
}

CommandList *Device::getPageFaultCommandList() {
    std::lock_guard<std::mutex> lock(this->pageFaultCommandListMutex);
    if (this->pageFaultCommandList == nullptr && this->pageFaultDevice != nullptr) {
        ze_command_queue_desc_t cmdQueueDesc = {};
        cmdQueueDesc.stype = ZE_STRUCTURE_TYPE_COMMAND_QUEUE_DESC;
        cmdQueueDesc.mode = ZE_COMMAND_QUEUE_MODE_SYNCHRONOUS;
        ze_result_t resultValue = ZE_RESULT_SUCCESS;
        this->pageFaultCommandList = CommandList::createImmediate(this->pageFaultDevice, &cmdQueueDesc, true, NEO::EngineGroupType::copy, resultValue, 0u);
    }
    return this->pageFaultCommandList;
}

bool Device::getP2PPropertiesDirectFabricConnection(Device *peerDevice,
                                                    ze_device_p2p_bandwidth_exp_properties_t *bandwidthPropertiesDesc) {

    auto driverHandle = getDriverHandle();
    if (driverHandle->fabricVertices.empty()) {
        driverHandle->initializeVertexes();
    }

    if (this->fabricVertex != nullptr && peerDevice->fabricVertex != nullptr) {
        uint32_t directEdgeCount = 0;

        driverHandle->fabricEdgeGetExp(this->fabricVertex,
                                       peerDevice->fabricVertex,
                                       &directEdgeCount,
                                       nullptr);
        if (directEdgeCount > 0) {
            std::vector<ze_fabric_edge_handle_t> edges(directEdgeCount);
            driverHandle->fabricEdgeGetExp(this->fabricVertex,
                                           peerDevice->fabricVertex,
                                           &directEdgeCount,
                                           edges.data());

            for (const auto &edge : edges) {
                auto fabricEdge = FabricEdge::fromHandle(edge);
                ze_fabric_edge_exp_properties_t edgeProperties{};
                fabricEdge->getProperties(&edgeProperties);

                if (fabricEdgeSupportsBandwidthAndLatency(*fabricEdge)) {
                    bandwidthPropertiesDesc->logicalBandwidth = edgeProperties.bandwidth;
                    bandwidthPropertiesDesc->physicalBandwidth = edgeProperties.bandwidth;
                    bandwidthPropertiesDesc->bandwidthUnit = edgeProperties.bandwidthUnit;

                    bandwidthPropertiesDesc->logicalLatency = edgeProperties.latency;
                    bandwidthPropertiesDesc->physicalLatency = edgeProperties.latency;
                    bandwidthPropertiesDesc->latencyUnit = edgeProperties.latencyUnit;
                    return fabricEdgeSupportsAtomics(*fabricEdge);
                }
            }
        }
    }
    return false;
}

ze_result_t Device::getP2PProperties(ze_device_handle_t hPeerDevice,
                                     ze_device_p2p_properties_t *pP2PProperties) {

    Device *peerDevice = Device::fromHandle(hPeerDevice);
    if (this->getNEODevice()->getRootDeviceIndex() == peerDevice->getNEODevice()->getRootDeviceIndex()) {
        pP2PProperties->flags = ZE_DEVICE_P2P_PROPERTY_FLAG_ACCESS;
        const bool atomicsSupported = peerDevice == this || !this->getHwInfo().capabilityTable.hasMultiplePhysicalAdapters();
        if (atomicsSupported) {
            pP2PProperties->flags |= ZE_DEVICE_P2P_PROPERTY_FLAG_ATOMICS;
        }
    } else {
        ze_bool_t peerAccessAvaiable = false;
        canAccessPeer(hPeerDevice, &peerAccessAvaiable);
        if (peerAccessAvaiable) {
            pP2PProperties->flags = ZE_DEVICE_P2P_PROPERTY_FLAG_ACCESS;
            ze_device_p2p_bandwidth_exp_properties_t p2pBandwidthProperties{};
            const bool directEdgeSupportsAtomics = getP2PPropertiesDirectFabricConnection(peerDevice, &p2pBandwidthProperties);
            if (directEdgeSupportsAtomics && std::max(p2pBandwidthProperties.physicalBandwidth, p2pBandwidthProperties.logicalBandwidth) > 0u) {
                pP2PProperties->flags |= ZE_DEVICE_P2P_PROPERTY_FLAG_ATOMICS;
            }
        }
    }

    if (pP2PProperties->pNext) {
        ze_base_desc_t *extendedDesc = reinterpret_cast<ze_base_desc_t *>(pP2PProperties->pNext);
        if (extendedDesc->stype == ZE_STRUCTURE_TYPE_DEVICE_P2P_BANDWIDTH_EXP_PROPERTIES) {
            ze_device_p2p_bandwidth_exp_properties_t *bandwidthPropertiesDesc =
                reinterpret_cast<ze_device_p2p_bandwidth_exp_properties_t *>(extendedDesc);

            bandwidthPropertiesDesc->logicalBandwidth = 0;
            bandwidthPropertiesDesc->physicalBandwidth = 0;
            bandwidthPropertiesDesc->bandwidthUnit = ZE_BANDWIDTH_UNIT_UNKNOWN;

            bandwidthPropertiesDesc->logicalLatency = 0;
            bandwidthPropertiesDesc->physicalLatency = 0;
            bandwidthPropertiesDesc->latencyUnit = ZE_LATENCY_UNIT_UNKNOWN;

            getP2PPropertiesDirectFabricConnection(peerDevice, bandwidthPropertiesDesc);
        }
    }

    return ZE_RESULT_SUCCESS;
}

ze_result_t Device::getRootDevice(ze_device_handle_t *phRootDevice) {
    // Given FLAT device Hierarchy mode, then nullptr is returned for the root device since no traversal is allowed.
    if (this->neoDevice->getExecutionEnvironment()->getDeviceHierarchyMode() == NEO::DeviceHierarchyMode::flat) {
        *phRootDevice = nullptr;
        return ZE_RESULT_SUCCESS;
    }
    *phRootDevice = this->rootDevice;
    return ZE_RESULT_SUCCESS;
}

Device *Device::getPeerAllocationsOwner() {
    if (this->isSubdevice && this->rootDevice != nullptr) {
        return this->rootDevice;
    }
    return this;
}

ze_result_t Device::getPciProperties(ze_pci_ext_properties_t *pPciProperties) {
    if (!driverInfo) {
        return ZE_RESULT_ERROR_UNINITIALIZED;
    }
    auto pciBusInfo = driverInfo->getPciBusInfo();
    if (!pciBusInfo.isValid()) {
        return ZE_RESULT_ERROR_UNINITIALIZED;
    }
    pPciProperties->address = {pciBusInfo.pciDomain, pciBusInfo.pciBus,
                               pciBusInfo.pciDevice, pciBusInfo.pciFunction};
    pPciProperties->maxSpeed = pciMaxSpeed;
    return ZE_RESULT_SUCCESS;
}

static const std::map<uint32_t, const char *> memoryTypeNames = {
    {0, "DDR"},
    {1, "DDR"},
    {2, "HBM"},
    {3, "HBM"},
    {4, "DDR"},
    {5, "HBM"},
    {6, "DDR"},
    {7, "DDR"},
    {8, "HBM"},
    {9, "HBM"},
    {10, "DDR"},
};

const char *Device::getDeviceMemoryName() {
    auto it = memoryTypeNames.find(getHwInfo().gtSystemInfo.MemoryType);
    if (it != memoryTypeNames.end()) {
        return it->second;
    }
    PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Unknown memory type: %u\n", getHwInfo().gtSystemInfo.MemoryType);
    UNRECOVERABLE_IF(true);
    return "unknown memory type";
}

uint32_t Device::getEnabledSubDeviceCount() const {
    if (this->isImplicitScalingCapable() == false) {
        return 1u;
    }
    return static_cast<uint32_t>(this->neoDevice->getDeviceBitfield().count());
}

uint64_t Device::getDeviceMemoryPhysicalSizeInBytes() const {
    const auto osInterface = this->neoDevice->getRootDeviceEnvironment().osInterface.get();
    if (osInterface == nullptr) {
        return 0u;
    }
    return osInterface->getDriverModel()->getDeviceMemoryPhysicalSizeInBytes(0) * this->getEnabledSubDeviceCount();
}

ze_result_t Device::getMemoryProperties(uint32_t *pCount, ze_device_memory_properties_t *pMemProperties) {
    if (*pCount == 0) {
        *pCount = 1;
        return ZE_RESULT_SUCCESS;
    }

    if (*pCount > 1) {
        *pCount = 1;
    }

    if (nullptr == pMemProperties) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    const auto &deviceInfo = this->neoDevice->getDeviceInfo();
    auto &hwInfo = this->getHwInfo();
    auto &productHelper = this->getProductHelper();
    strcpy_s(pMemProperties->name, ZE_MAX_DEVICE_NAME, getDeviceMemoryName());
    auto osInterface = neoDevice->getRootDeviceEnvironment().osInterface.get();
    pMemProperties->maxClockRate = productHelper.getDeviceMemoryMaxClkRate(hwInfo, osInterface, 0);
    const auto memoryBusWidthInBits = productHelper.getDeviceMemoryMaxBusWidthInBits(hwInfo, osInterface) * this->getEnabledSubDeviceCount();
    pMemProperties->maxBusWidth = (memoryBusWidthInBits > 0u) ? memoryBusWidthInBits : deviceInfo.addressBits;

    if (this->isImplicitScalingCapable() ||
        this->getNEODevice()->getNumGenericSubDevices() == 0) {
        pMemProperties->totalSize = deviceInfo.globalMemSize;
    } else {
        pMemProperties->totalSize = deviceInfo.globalMemSize / this->numSubDevices;
    }

    pMemProperties->flags = 0;

    ze_base_properties_t *pNext = static_cast<ze_base_properties_t *>(pMemProperties->pNext);
    while (pNext) {

        if (pNext->stype == ZE_STRUCTURE_TYPE_DEVICE_MEMORY_EXT_PROPERTIES) {
            auto extendedProperties = reinterpret_cast<ze_device_memory_ext_properties_t *>(pNext);

            // GT_MEMORY_TYPES map to ze_device_memory_ext_type_t
            const std::array<ze_device_memory_ext_type_t, 11> sysInfoMemType = {
                ZE_DEVICE_MEMORY_EXT_TYPE_LPDDR4,
                ZE_DEVICE_MEMORY_EXT_TYPE_LPDDR5,
                ZE_DEVICE_MEMORY_EXT_TYPE_HBM2,
                ZE_DEVICE_MEMORY_EXT_TYPE_HBM2E,
                ZE_DEVICE_MEMORY_EXT_TYPE_GDDR6,
                ZE_DEVICE_MEMORY_EXT_TYPE_HBM3,
                ZE_DEVICE_MEMORY_EXT_TYPE_DDR5,
                ZE_DEVICE_MEMORY_EXT_TYPE_GDDR7,
                ZE_DEVICE_MEMORY_EXT_TYPE_HBM3E,
                ZE_DEVICE_MEMORY_EXT_TYPE_HBM4,
                ZE_DEVICE_MEMORY_EXT_TYPE_LPDDR6,
            };

            UNRECOVERABLE_IF(hwInfo.gtSystemInfo.MemoryType >= sysInfoMemType.size());
            extendedProperties->type = sysInfoMemType[hwInfo.gtSystemInfo.MemoryType];
            static_assert(ZE_DEVICE_MEMORY_EXT_TYPE_LPDDR5X == DeviceMemoryTypeConstants::lpddr5x, "Mismatch between internal and API - specific memory type.");
            if (hwInfo.caps.forcedDeviceMemoryExtType != std::nullopt) {
                extendedProperties->type = static_cast<ze_device_memory_ext_type_t>(*hwInfo.caps.forcedDeviceMemoryExtType);
            }

            extendedProperties->physicalSize = this->getDeviceMemoryPhysicalSizeInBytes();
            const uint64_t bandwidthInBytesPerSecond = productHelper.getDeviceMemoryMaxBandWidthInBytesPerSecond(hwInfo, osInterface, 0) * this->getEnabledSubDeviceCount();

            // Convert to nano-seconds range
            extendedProperties->readBandwidth = static_cast<uint32_t>(bandwidthInBytesPerSecond * 1e-9);
            extendedProperties->writeBandwidth = extendedProperties->readBandwidth;
            extendedProperties->bandwidthUnit = (bandwidthInBytesPerSecond == 0) ? ZE_BANDWIDTH_UNIT_UNKNOWN : ZE_BANDWIDTH_UNIT_BYTES_PER_NANOSEC;
        }
        pNext = static_cast<ze_base_properties_t *>(pNext->pNext);
    }

    return ZE_RESULT_SUCCESS;
}

ze_result_t Device::getMemoryAccessProperties(ze_device_memory_access_properties_t *pMemAccessProperties) {
    auto &hwInfo = this->getHwInfo();
    auto &productHelper = this->getProductHelper();

    pMemAccessProperties->hostAllocCapabilities =
        static_cast<ze_memory_access_cap_flags_t>(productHelper.getHostMemCapabilities());

    pMemAccessProperties->deviceAllocCapabilities =
        static_cast<ze_memory_access_cap_flags_t>(productHelper.getDeviceMemCapabilities());

    auto memoryManager{this->getDriverHandle()->getMemoryManager()};
    const bool isKmdMigrationAvailable{memoryManager->isKmdMigrationAvailable(this->getRootDeviceIndex())};
    pMemAccessProperties->sharedSingleDeviceAllocCapabilities =
        static_cast<ze_memory_access_cap_flags_t>(productHelper.getSingleDeviceSharedMemCapabilities(isKmdMigrationAvailable));

    auto defaultContext = Context::fromHandle(getDriverHandle()->getDefaultContext());
    auto multiDeviceWithSingleRoot = defaultContext->rootDeviceIndices.size() == 1 && (defaultContext->getNumDevices() > 1 || isSubdevice);

    pMemAccessProperties->sharedCrossDeviceAllocCapabilities = {};
    if (multiDeviceWithSingleRoot || (isKmdMigrationAvailable &&
                                      memoryManager->hasPageFaultsEnabled(*this->getNEODevice()) &&
                                      NEO::debugManager.flags.EnableConcurrentSharedCrossP2PDeviceAccess.get() == 1)) {
        pMemAccessProperties->sharedCrossDeviceAllocCapabilities = ZE_MEMORY_ACCESS_CAP_FLAG_RW |
                                                                   ZE_MEMORY_ACCESS_CAP_FLAG_CONCURRENT;
        if (!hwInfo.capabilityTable.hasMultiplePhysicalAdapters()) {
            pMemAccessProperties->sharedCrossDeviceAllocCapabilities |= ZE_MEMORY_ACCESS_CAP_FLAG_ATOMIC |
                                                                        ZE_MEMORY_ACCESS_CAP_FLAG_CONCURRENT_ATOMIC;
        }
    }

    pMemAccessProperties->sharedSystemAllocCapabilities =
        static_cast<ze_memory_access_cap_flags_t>(productHelper.getSharedSystemMemCapabilities(&hwInfo));

    return ZE_RESULT_SUCCESS;
}

ze_result_t Device::getCompilerInfo(ze_device_compiler_info_t paramName, const void *pNext, size_t *pSize, void *pData) {
    if (paramName < ZE_DEVICE_COMPILER_INFO_SPIRV_CAPABILITIES || paramName > ZE_DEVICE_COMPILER_INFO_DRIVER_OPTIONS) {
        return ZE_RESULT_ERROR_INVALID_ENUMERATION;
    }
    if (paramName != ZE_DEVICE_COMPILER_INFO_SPIRV_CAPABILITIES && paramName != ZE_DEVICE_COMPILER_INFO_SPIRV_EXTENSIONS) {
        return ZE_RESULT_ERROR_UNSUPPORTED_ENUMERATION;
    }
    if (pNext != nullptr) {
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }
    if (pSize == nullptr) {
        return ZE_RESULT_ERROR_INVALID_NULL_POINTER;
    }

    this->neoDevice->initializeSpirvQueries();
    const auto &deviceInfo = this->neoDevice->getDeviceInfo();
    const bool queryCapabilities = paramName == ZE_DEVICE_COMPILER_INFO_SPIRV_CAPABILITIES;
    const size_t requiredSize = queryCapabilities ? deviceInfo.spirvCapabilities.size() * sizeof(uint32_t)
                                                  : deviceInfo.spirvExtensions.size() * ZE_MAX_EXTENSION_NAME;

    const size_t providedSize = *pSize;
    *pSize = requiredSize;
    if (pData == nullptr || providedSize < requiredSize || requiredSize == 0) {
        return ZE_RESULT_SUCCESS;
    }

    if (queryCapabilities) {
        memcpy_s(pData, providedSize, deviceInfo.spirvCapabilities.data(), requiredSize);
    } else {
        for (const auto &extension : deviceInfo.spirvExtensions) {
            if (extension.size() >= ZE_MAX_EXTENSION_NAME) {
                return ZE_RESULT_ERROR_UNKNOWN;
            }
        }
        memset(pData, 0, requiredSize);
        auto *names = static_cast<char *>(pData);
        for (const auto &extension : deviceInfo.spirvExtensions) {
            memcpy_s(names, ZE_MAX_EXTENSION_NAME, extension.data(), extension.size());
            names += ZE_MAX_EXTENSION_NAME;
        }
    }
    return ZE_RESULT_SUCCESS;
}

static constexpr ze_device_fp_flags_t defaultFpFlags = static_cast<ze_device_fp_flags_t>(ZE_DEVICE_FP_FLAG_ROUND_TO_NEAREST |
                                                                                         ZE_DEVICE_FP_FLAG_ROUND_TO_ZERO |
                                                                                         ZE_DEVICE_FP_FLAG_ROUND_TO_INF |
                                                                                         ZE_DEVICE_FP_FLAG_INF_NAN |
                                                                                         ZE_DEVICE_FP_FLAG_DENORM |
                                                                                         ZE_DEVICE_FP_FLAG_FMA);

ze_result_t Device::getKernelProperties(ze_device_module_properties_t *pKernelProperties) {
    const auto &hardwareInfo = this->neoDevice->getHardwareInfo();
    auto &compilerProductHelper = this->neoDevice->getCompilerProductHelper();
    const auto &deviceInfo = this->getDeviceInfo();
    const auto &productHelper = this->getProductHelper();
    const auto &releaseHelper = this->neoDevice->getReleaseHelper();

    std::string ilVersion = deviceInfo.ilVersion;
    size_t majorVersionPos = ilVersion.find('_');
    size_t minorVersionPos = ilVersion.find('.');

    if (majorVersionPos != std::string::npos && minorVersionPos != std::string::npos) {
        uint32_t majorSpirvVersion = static_cast<uint32_t>(std::stoul(ilVersion.substr(majorVersionPos + 1)));
        uint32_t minorSpirvVersion = static_cast<uint32_t>(std::stoul(ilVersion.substr(minorVersionPos + 1)));
        pKernelProperties->spirvVersionSupported = ZE_MAKE_VERSION(majorSpirvVersion, minorSpirvVersion);
    } else {
        DEBUG_BREAK_IF(true);
        return ZE_RESULT_ERROR_UNKNOWN;
    }

    pKernelProperties->flags = ZE_DEVICE_MODULE_FLAG_FP16 | ZE_DEVICE_MODULE_FLAG_INT64_ATOMICS;
    pKernelProperties->fp16flags = defaultFpFlags;
    pKernelProperties->fp32flags = defaultFpFlags;

    pKernelProperties->fp64flags = 0;
    const auto fp64Support = NEO::CompilerProductHelper::getFp64Support(hardwareInfo);
    if (fp64Support == NEO::Fp64Support::native) {
        pKernelProperties->flags |= ZE_DEVICE_MODULE_FLAG_FP64;
        pKernelProperties->fp64flags = defaultFpFlags;
        if (NEO::debugManager.flags.OverrideDefaultFP64Settings.get() == 1 || hardwareInfo.capabilityTable.ftrSupports64BitMath) {
            pKernelProperties->fp64flags |= ZE_DEVICE_FP_FLAG_ROUNDED_DIVIDE_SQRT;
            pKernelProperties->fp32flags |= ZE_DEVICE_FP_FLAG_ROUNDED_DIVIDE_SQRT;
        }
    } else if (fp64Support == NEO::Fp64Support::emulated) {
        pKernelProperties->flags |= ZE_DEVICE_MODULE_FLAG_FP64;
        pKernelProperties->fp64flags = defaultFpFlags | ZE_DEVICE_FP_FLAG_SOFT_FLOAT;
    }

    pKernelProperties->nativeKernelSupported.id[0] = 0;
    pKernelProperties->flags |= ZE_DEVICE_MODULE_FLAG_DP4A;
    pKernelProperties->maxArgumentsSize = static_cast<uint32_t>(this->neoDevice->getDeviceInfo().maxParameterSize);
    pKernelProperties->printfBufferSize = static_cast<uint32_t>(this->neoDevice->getDeviceInfo().printfBufferSize);

    void *pNext = pKernelProperties->pNext;
    while (pNext) {
        ze_base_desc_t *extendedProperties = reinterpret_cast<ze_base_desc_t *>(pNext);
        if (extendedProperties->stype == ZE_STRUCTURE_TYPE_FLOAT_ATOMIC_EXT_PROPERTIES) {
            ze_float_atomic_ext_properties_t *floatProperties =
                reinterpret_cast<ze_float_atomic_ext_properties_t *>(extendedProperties);
            floatProperties->fp16Flags = hardwareInfo.caps.kernelFp16AtomicCapabilities;
            compilerProductHelper.getKernelFp32AtomicCapabilities(floatProperties->fp32Flags);
            compilerProductHelper.getKernelFp64AtomicCapabilities(floatProperties->fp64Flags);
            static_assert(ZE_DEVICE_FP_ATOMIC_EXT_FLAG_GLOBAL_LOAD_STORE == FpAtomicExtFlags::globalLoadStore, "Mismatch between internal and API - specific capabilities.");
            static_assert(ZE_DEVICE_FP_ATOMIC_EXT_FLAG_GLOBAL_ADD == FpAtomicExtFlags::globalAdd, "Mismatch between internal and API - specific capabilities.");
            static_assert(ZE_DEVICE_FP_ATOMIC_EXT_FLAG_GLOBAL_MIN_MAX == FpAtomicExtFlags::globalMinMax, "Mismatch between internal and API - specific capabilities.");
            static_assert(ZE_DEVICE_FP_ATOMIC_EXT_FLAG_LOCAL_LOAD_STORE == FpAtomicExtFlags::localLoadStore, "Mismatch between internal and API - specific capabilities.");
            static_assert(ZE_DEVICE_FP_ATOMIC_EXT_FLAG_LOCAL_ADD == FpAtomicExtFlags::localAdd, "Mismatch between internal and API - specific capabilities.");
            static_assert(ZE_DEVICE_FP_ATOMIC_EXT_FLAG_LOCAL_MIN_MAX == FpAtomicExtFlags::localMinMax, "Mismatch between internal and API - specific capabilities.");
        } else if (extendedProperties->stype == ZE_STRUCTURE_TYPE_SCHEDULING_HINT_EXP_PROPERTIES) {
            ze_scheduling_hint_exp_properties_t *hintProperties =
                reinterpret_cast<ze_scheduling_hint_exp_properties_t *>(extendedProperties);
            auto supportedThreadArbitrationPolicies = productHelper.getKernelSupportedThreadArbitrationPolicies();
            hintProperties->schedulingHintFlags = 0;
            for (auto &p : supportedThreadArbitrationPolicies) {
                switch (p) {
                case NEO::ThreadArbitrationPolicy::AgeBased:
                    hintProperties->schedulingHintFlags |= ZE_SCHEDULING_HINT_EXP_FLAG_OLDEST_FIRST;
                    break;
                case NEO::ThreadArbitrationPolicy::RoundRobin:
                    hintProperties->schedulingHintFlags |= ZE_SCHEDULING_HINT_EXP_FLAG_ROUND_ROBIN;
                    break;
                case NEO::ThreadArbitrationPolicy::RoundRobinAfterDependency:
                    hintProperties->schedulingHintFlags |= ZE_SCHEDULING_HINT_EXP_FLAG_STALL_BASED_ROUND_ROBIN;
                    break;
                }
            }
        } else if (extendedProperties->stype == ZE_STRUCTURE_TYPE_DEVICE_RAYTRACING_EXT_PROPERTIES) {
            ze_device_raytracing_ext_properties_t *rtProperties =
                reinterpret_cast<ze_device_raytracing_ext_properties_t *>(extendedProperties);

            if (hardwareInfo.caps.rayTracingSupported) {
                rtProperties->flags = ZE_DEVICE_RAYTRACING_EXT_FLAG_RAYQUERY;
                rtProperties->maxBVHLevels = NEO::RayTracingHelper::maxBvhLevels;

                if (NEO::debugManager.flags.SetMaxBVHLevels.get() != -1) {
                    rtProperties->maxBVHLevels = static_cast<uint32_t>(NEO::debugManager.flags.SetMaxBVHLevels.get());
                }

            } else {
                rtProperties->flags = 0;
                rtProperties->maxBVHLevels = 0;
            }
        } else if (extendedProperties->stype == ZE_STRUCTURE_INTEL_DEVICE_MODULE_DP_EXP_PROPERTIES) {
            ze_intel_device_module_dp_exp_properties_t *dpProperties =
                reinterpret_cast<ze_intel_device_module_dp_exp_properties_t *>(extendedProperties);
            dpProperties->flags = 0u;
            dpProperties->flags |= ZE_INTEL_DEVICE_MODULE_EXP_FLAG_DP4A;

            if (hardwareInfo.caps.dotProductAccumulateSystolicSupported) {
                dpProperties->flags |= ZE_INTEL_DEVICE_MODULE_EXP_FLAG_DPAS;
            }
        } else if (extendedProperties->stype == ZE_STRUCTURE_TYPE_DEVICE_IGCA_TARGET_EXT_PROPERTIES) {
            auto result = getIgcaTargetExtProperties(extendedProperties);
            if (result != ZE_RESULT_SUCCESS) {
                return result;
            }
        } else if (static_cast<uint32_t>(extendedProperties->stype) == ZEX_STRUCTURE_DEVICE_MODULE_REGISTER_FILE_EXP) {
            zex_device_module_register_file_exp_t *properties = reinterpret_cast<zex_device_module_register_file_exp_t *>(extendedProperties);

            const auto supportedNumGrfs = this->getProductHelper().getSupportedNumGrfs(releaseHelper);

            const auto registerFileSizesCount = static_cast<uint32_t>(supportedNumGrfs.size());

            if (properties->registerFileSizes == nullptr) {
                properties->registerFileSizesCount = registerFileSizesCount;
            } else {
                properties->registerFileSizesCount = std::min(properties->registerFileSizesCount, registerFileSizesCount);
                const auto sizeToCopy = sizeof(*properties->registerFileSizes) * properties->registerFileSizesCount;
                memcpy_s(properties->registerFileSizes, sizeToCopy, supportedNumGrfs.data(), sizeToCopy);
            }
        } else if (static_cast<uint32_t>(extendedProperties->stype) == ZEX_STRUCTURE_TYPE_BFLOAT16_ATOMIC_EXT_PROPERTIES) {
            zex_bfloat16_atomic_ext_properties_t *properties = reinterpret_cast<zex_bfloat16_atomic_ext_properties_t *>(extendedProperties);
            properties->bfloat16Flags |= hardwareInfo.caps.kernelBFloat16AtomicCapabilities;
        }

        pNext = const_cast<void *>(extendedProperties->pNext);
    }

    return ZE_RESULT_SUCCESS;
}

ze_result_t Device::getVectorWidthPropertiesExt(uint32_t *pCount, ze_device_vector_width_properties_ext_t *pVectorWidthProperties) {
    if (*pCount == 0) {
        *pCount = 1;
        return ZE_RESULT_SUCCESS;
    }
    if (pVectorWidthProperties == nullptr) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }
    if (*pCount > 1) {
        *pCount = 1;
    }
    const auto &hwInfo = this->neoDevice->getHardwareInfo();
    auto vectorWidthSize = hwInfo.caps.minimalSimdSize;
    pVectorWidthProperties[0].vector_width_size = vectorWidthSize;
    pVectorWidthProperties[0].preferred_vector_width_char = DeviceVectorWidthConstants::charWidth;
    pVectorWidthProperties[0].preferred_vector_width_short = DeviceVectorWidthConstants::shortWidth;
    pVectorWidthProperties[0].preferred_vector_width_int = DeviceVectorWidthConstants::intWidth;
    pVectorWidthProperties[0].preferred_vector_width_long = DeviceVectorWidthConstants::longWidth;
    pVectorWidthProperties[0].preferred_vector_width_float = DeviceVectorWidthConstants::floatWidth;
    pVectorWidthProperties[0].preferred_vector_width_half = DeviceVectorWidthConstants::halfWidth;
    pVectorWidthProperties[0].native_vector_width_char = DeviceVectorWidthConstants::charWidth;
    pVectorWidthProperties[0].native_vector_width_short = DeviceVectorWidthConstants::shortWidth;
    pVectorWidthProperties[0].native_vector_width_int = DeviceVectorWidthConstants::intWidth;
    pVectorWidthProperties[0].native_vector_width_long = DeviceVectorWidthConstants::longWidth;
    pVectorWidthProperties[0].native_vector_width_float = DeviceVectorWidthConstants::floatWidth;
    pVectorWidthProperties[0].native_vector_width_half = DeviceVectorWidthConstants::halfWidth;

    return ZE_RESULT_SUCCESS;
}

std::string Device::getDeviceName() const {
    std::string name = this->neoDevice->getDeviceInfo().name;
    if (NEO::debugManager.flags.OverrideDeviceName.get() != "unk") {
        name.assign(NEO::debugManager.flags.OverrideDeviceName.get().c_str());
    } else if (this->driverInfo) {
        name.assign(this->driverInfo->getDeviceName(name).c_str());
    }
    return name;
}

ze_result_t Device::getProperties(ze_device_properties_t *pDeviceProperties) {
    const auto &deviceInfo = this->neoDevice->getDeviceInfo();
    const auto &hardwareInfo = this->neoDevice->getHardwareInfo();
    const auto &l0GfxCoreHelper = this->getL0GfxCoreHelper();

    pDeviceProperties->type = ZE_DEVICE_TYPE_GPU;

    pDeviceProperties->vendorId = deviceInfo.vendorId;

    pDeviceProperties->deviceId = hardwareInfo.platform.usDeviceID;

    pDeviceProperties->flags = 0u;

    static_assert(CommonConstants::uuidSize == ZE_MAX_DEVICE_UUID_SIZE);
    std::array<uint8_t, CommonConstants::uuidSize> deviceUuid;
    if (this->neoDevice->getUuid(deviceUuid) == false) {
        this->neoDevice->generateUuid(deviceUuid);
    }
    std::copy_n(std::begin(deviceUuid), ZE_MAX_DEVICE_UUID_SIZE, std::begin(pDeviceProperties->uuid.id));

    pDeviceProperties->subdeviceId = isSubdevice ? static_cast<NEO::SubDevice *>(neoDevice)->getSubDeviceIndex() : 0;

    pDeviceProperties->coreClockRate = deviceInfo.maxClockFrequency;

    pDeviceProperties->maxMemAllocSize = this->neoDevice->getDeviceInfo().maxMemAllocSize;

    pDeviceProperties->maxCommandQueuePriority = 0;

    pDeviceProperties->maxHardwareContexts = 1024 * 64;

    pDeviceProperties->numThreadsPerEU = deviceInfo.numThreadsPerEU;

    pDeviceProperties->physicalEUSimdWidth = hardwareInfo.caps.minimalSimdSize;

    pDeviceProperties->numEUsPerSubslice = hardwareInfo.gtSystemInfo.MaxEuPerSubSlice;

    if (NEO::debugManager.flags.DebugApiUsed.get() == 1) {
        pDeviceProperties->numSubslicesPerSlice = hardwareInfo.gtSystemInfo.MaxSubSlicesSupported / hardwareInfo.gtSystemInfo.MaxSlicesSupported;
    } else {
        pDeviceProperties->numSubslicesPerSlice = std::max(NEO::getNumSubSlicesPerSlice(hardwareInfo), NEO::GfxCoreHelper::getHighestEnabledSubSliceOnAnySlice(hardwareInfo) + 1);
    }

    pDeviceProperties->numSlices = hardwareInfo.gtSystemInfo.SliceCount;

    if (isImplicitScalingCapable() && neoDevice->getNumGenericSubDevices() > 0) {
        pDeviceProperties->numSlices *= neoDevice->getNumGenericSubDevices();
    }

    if ((NEO::debugManager.flags.UseCyclesPerSecondTimer.get() == 1) ||
        (pDeviceProperties->stype == ZE_STRUCTURE_TYPE_DEVICE_PROPERTIES_1_2)) {
        pDeviceProperties->timerResolution = this->neoDevice->getDeviceInfo().outProfilingTimerClock;
    } else {
        pDeviceProperties->timerResolution = this->neoDevice->getDeviceInfo().outProfilingTimerResolution;
    }

    pDeviceProperties->timestampValidBits = hardwareInfo.capabilityTable.timestampValidBits;

    pDeviceProperties->kernelTimestampValidBits = hardwareInfo.capabilityTable.kernelTimestampValidBits;

    if (hardwareInfo.capabilityTable.isIntegratedDevice) {
        pDeviceProperties->flags |= ZE_DEVICE_PROPERTY_FLAG_INTEGRATED;
    }

    if (isSubdevice && this->neoDevice->getExecutionEnvironment()->getDeviceHierarchyMode() != NEO::DeviceHierarchyMode::flat) {
        pDeviceProperties->flags |= ZE_DEVICE_PROPERTY_FLAG_SUBDEVICE;
    }

    if (this->neoDevice->getDeviceInfo().errorCorrectionSupport) {
        pDeviceProperties->flags |= ZE_DEVICE_PROPERTY_FLAG_ECC;
    }

    if (hardwareInfo.capabilityTable.supportsOnDemandPageFaults) {
        pDeviceProperties->flags |= ZE_DEVICE_PROPERTY_FLAG_ONDEMANDPAGING;
    }

    memset(pDeviceProperties->name, 0, ZE_MAX_DEVICE_NAME);

    const std::string name = this->getDeviceName();
    memcpy_s(pDeviceProperties->name, ZE_MAX_DEVICE_NAME, name.c_str(), name.length() + 1);

    ze_base_properties_t *extendedProperties = reinterpret_cast<ze_base_properties_t *>(pDeviceProperties->pNext);

    bool isDevicePropertiesStypeValid = (pDeviceProperties->stype == ZE_STRUCTURE_TYPE_DEVICE_PROPERTIES || pDeviceProperties->stype == ZE_STRUCTURE_TYPE_DEVICE_PROPERTIES_1_2) ? true : false;

    if (isDevicePropertiesStypeValid) {
        while (extendedProperties) {
            if (extendedProperties->stype == ZE_STRUCTURE_TYPE_DEVICE_LUID_EXT_PROPERTIES) {
                ze_device_luid_ext_properties_t *deviceLuidProperties = reinterpret_cast<ze_device_luid_ext_properties_t *>(extendedProperties);
                deviceLuidProperties->nodeMask = queryDeviceNodeMask();
                queryDeviceLuid(deviceLuidProperties);
            } else if (extendedProperties->stype == ZE_STRUCTURE_TYPE_EU_COUNT_EXT) {
                ze_eu_count_ext_t *zeEuCountDesc = reinterpret_cast<ze_eu_count_ext_t *>(extendedProperties);
                uint32_t numTotalEUs = hardwareInfo.gtSystemInfo.EUCount;

                if (isImplicitScalingCapable() && neoDevice->getNumGenericSubDevices() > 0) {
                    numTotalEUs *= neoDevice->getNumGenericSubDevices();
                }
                zeEuCountDesc->numTotalEUs = numTotalEUs;
            } else if (extendedProperties->stype == ZE_STRUCTURE_TYPE_DEVICE_IP_VERSION_EXT) {
                ze_device_ip_version_ext_t *zeDeviceIpVersion = reinterpret_cast<ze_device_ip_version_ext_t *>(extendedProperties);
                zeDeviceIpVersion->ipVersion = getActiveDevice()->getCompilerProductHelper().getExposedHwIpVersion(hardwareInfo);
            } else if (extendedProperties->stype == ZE_STRUCTURE_TYPE_EVENT_QUERY_KERNEL_TIMESTAMPS_EXT_PROPERTIES) {
                ze_event_query_kernel_timestamps_ext_properties_t *kernelTimestampExtProperties = reinterpret_cast<ze_event_query_kernel_timestamps_ext_properties_t *>(extendedProperties);
                kernelTimestampExtProperties->flags = ZE_EVENT_QUERY_KERNEL_TIMESTAMPS_EXT_FLAG_KERNEL | ZE_EVENT_QUERY_KERNEL_TIMESTAMPS_EXT_FLAG_SYNCHRONIZED;
            } else if (extendedProperties->stype == ZE_STRUCTURE_TYPE_RTAS_DEVICE_EXP_PROPERTIES) {
                ze_rtas_device_exp_properties_t *rtasProperties = reinterpret_cast<ze_rtas_device_exp_properties_t *>(extendedProperties);
                rtasProperties->flags = 0;
                rtasProperties->rtasFormat = static_cast<ze_rtas_format_exp_t>(hardwareInfo.caps.rtasFormat);
                rtasProperties->rtasBufferAlignment = 128;

                if (hardwareInfo.caps.rayTracingSupported) {
                    ze_result_t result = this->getDriverHandle()->loadRTASLibrary();
                    if (result != ZE_RESULT_SUCCESS) {
                        rtasProperties->rtasFormat = ZE_RTAS_FORMAT_EXP_INVALID;
                    }
                }
            } else if (extendedProperties->stype == ZE_STRUCTURE_TYPE_RTAS_DEVICE_EXT_PROPERTIES) {
                ze_rtas_device_ext_properties_t *rtasProperties = reinterpret_cast<ze_rtas_device_ext_properties_t *>(extendedProperties);
                rtasProperties->flags = 0;
                rtasProperties->rtasFormat = static_cast<ze_rtas_format_ext_t>(hardwareInfo.caps.rtasFormat);
                rtasProperties->rtasBufferAlignment = 128;

                if (hardwareInfo.caps.rayTracingSupported) {
                    ze_result_t result = this->getDriverHandle()->loadRTASLibrary();
                    if (result != ZE_RESULT_SUCCESS) {
                        rtasProperties->rtasFormat = ZE_RTAS_FORMAT_EXT_INVALID;
                    }
                }
            } else if (static_cast<uint32_t>(extendedProperties->stype) == ZE_INTEL_STRUCTURE_TYPE_DEVICE_COMMAND_LIST_WAIT_ON_MEMORY_DATA_SIZE_EXP_DESC) {
                auto cmdListWaitOnMemDataSize = reinterpret_cast<ze_intel_device_command_list_wait_on_memory_data_size_exp_desc_t *>(extendedProperties);
                cmdListWaitOnMemDataSize->cmdListWaitOnMemoryDataSizeInBytes = l0GfxCoreHelper.getCmdListWaitOnMemoryDataSize();
            } else if (extendedProperties->stype == ZE_INTEL_DEVICE_BLOCK_ARRAY_EXP_PROPERTIES) {
                ze_intel_device_block_array_exp_flags_t supportMatrix{0};
                supportMatrix |= hardwareInfo.caps.block2DStoreSupported ? ZE_INTEL_DEVICE_EXP_FLAG_2D_BLOCK_STORE : 0;
                supportMatrix |= hardwareInfo.caps.block2DLoadSupported ? ZE_INTEL_DEVICE_EXP_FLAG_2D_BLOCK_LOAD : 0;
                auto blockTransposeProps = reinterpret_cast<ze_intel_device_block_array_exp_properties_t *>(extendedProperties);
                blockTransposeProps->flags = supportMatrix;
            } else if (extendedProperties->stype == ZE_STRUCTURE_TYPE_MUTABLE_COMMAND_LIST_EXP_PROPERTIES || extendedProperties->stype == ZE_STRUCTURE_TYPE_MUTABLE_COMMAND_LIST_EXT_PROPERTIES) {
                ze_mutable_command_list_ext_properties_t *mclProperties = reinterpret_cast<ze_mutable_command_list_ext_properties_t *>(extendedProperties);
                mclProperties->mutableCommandListFlags = 0;
                mclProperties->mutableCommandFlags = getL0GfxCoreHelper().getCmdListUpdateCapabilities(this->getNEODevice()->getRootDeviceEnvironment());
            } else if (extendedProperties->stype == ZE_STRUCTURE_TYPE_RECORD_REPLAY_GRAPH_EXP_PROPERTIES) {
                auto recordReplayExpGraphProperties = reinterpret_cast<ze_record_replay_graph_exp_properties_t *>(extendedProperties);
                recordReplayExpGraphProperties->graphFlags = static_cast<ze_record_replay_graph_exp_flags_t>(getL0GfxCoreHelper().getRecordReplayGraphCapabilities(this->getNEODevice()->getRootDeviceEnvironment()));
            } else if (extendedProperties->stype == ZE_STRUCTURE_TYPE_RECORD_REPLAY_GRAPH_EXT_PROPERTIES) {
                auto recordReplayGraphProperties = reinterpret_cast<ze_record_replay_graph_ext_properties_t *>(extendedProperties);
                recordReplayGraphProperties->graphFlags = getL0GfxCoreHelper().getRecordReplayGraphCapabilities(this->getNEODevice()->getRootDeviceEnvironment());
            } else if (extendedProperties->stype == ZE_STRUCTURE_TYPE_MUTABLE_GRAPH_EXP_PROPERTIES) {
                auto mutableGraphProperties = reinterpret_cast<ze_mutable_graph_exp_properties_t *>(extendedProperties);
                mutableGraphProperties->flags = getL0GfxCoreHelper().getMutableGraphCapabilities(this->getNEODevice()->getRootDeviceEnvironment());
            } else if (extendedProperties->stype == ZE_STRUCTURE_TYPE_INTEL_XE_DEVICE_EXP_PROPERTIES) {
                getIntelXeDeviceProperties(extendedProperties);
            } else if (extendedProperties->stype == ZE_STRUCTURE_TYPE_DEVICE_USABLEMEM_SIZE_EXT_PROPERTIES) {
                ze_device_usablemem_size_ext_properties_t *usableMemProperties = reinterpret_cast<ze_device_usablemem_size_ext_properties_t *>(extendedProperties);
                usableMemProperties->currUsableMemSize = this->neoDevice->getUsableMemorySize(this->getDriverHandle()->getRecycledDeviceMemorySize(*this->neoDevice));
            } else if (static_cast<uint32_t>(extendedProperties->stype) == ZE_STRUCTURE_TYPE_DEVICE_READONLY_MEMORY_EXT_PROPERTIES) {
                getReadonlyMemoryExtProperties(extendedProperties);
            }
            getAdditionalExtProperties(extendedProperties);
            extendedProperties = static_cast<ze_base_properties_t *>(extendedProperties->pNext);
        }
    }
    return ZE_RESULT_SUCCESS;
}

ze_result_t Device::getGlobalTimestamps(uint64_t *hostTimestamp, uint64_t *deviceTimestamp) {

    bool useTimestampViaSubmission = false;
    auto csrType = obtainCsrTypeFromIntegerValue(NEO::debugManager.flags.SetCommandStreamReceiver.get(), NEO::CommandStreamReceiverType::hardware);
    const bool tbxCsr = csrType == NEO::CommandStreamReceiverType::tbx ||
                        csrType == NEO::CommandStreamReceiverType::tbxWithAub;
    if ((tbxCsr && !this->neoDevice->getOSTime()->isTimestampMmioReadAvailable()) ||
        NEO::debugManager.flags.EnableGlobalTimestampViaSubmission.get() == 1) {
        useTimestampViaSubmission = true;
    }

    if (useTimestampViaSubmission == false) {
        auto ret = getGlobalTimestampsUsingOsInterface(hostTimestamp, deviceTimestamp);
        if (ret != ZE_RESULT_ERROR_UNSUPPORTED_FEATURE) {
            return ret;
        }
    }

    return getGlobalTimestampsUsingSubmission(hostTimestamp, deviceTimestamp);
}

ze_result_t Device::getGlobalTimestampsUsingSubmission(uint64_t *hostTimestamp, uint64_t *deviceTimestamp) {
    std::lock_guard<std::mutex> lock(globalTimestampMutex);

    if (this->globalTimestampAllocation == nullptr) {
        ze_command_queue_desc_t queueDescriptor = {};
        queueDescriptor.stype = ZE_STRUCTURE_TYPE_COMMAND_QUEUE_DESC;
        queueDescriptor.pNext = nullptr;
        queueDescriptor.flags = 0;
        queueDescriptor.mode = ZE_COMMAND_QUEUE_MODE_SYNCHRONOUS;
        queueDescriptor.priority = ZE_COMMAND_QUEUE_PRIORITY_NORMAL;
        queueDescriptor.ordinal = 0;
        queueDescriptor.index = 0;
        this->createCommandListImmediate(&queueDescriptor, &this->globalTimestampCommandList, 0u);

        RootDeviceIndicesContainer rootDeviceIndices;
        rootDeviceIndices.pushUnique(this->getNEODevice()->getRootDeviceIndex());

        std::map<uint32_t, NEO::DeviceBitfield> deviceBitfields;
        deviceBitfields.emplace(this->getNEODevice()->getRootDeviceIndex(), this->getNEODevice()->getDeviceBitfield());

        NEO::UnifiedMemoryProperties unifiedMemoryProperties(InternalMemoryType::hostUnifiedMemory,
                                                             sizeof(uint64_t),
                                                             rootDeviceIndices,
                                                             deviceBitfields);

        this->globalTimestampAllocation = this->getDriverHandle()->getSvmAllocsManager()->createHostUnifiedMemoryAllocation(sizeof(uint64_t),
                                                                                                                            unifiedMemoryProperties);
        if (this->globalTimestampAllocation == nullptr) {
            return ZE_RESULT_ERROR_DEVICE_LOST;
        }
    }

    // Get CPU time first here to be used for averaging later
    uint64_t hostTimestampForAvg = 0;
    bool cpuHostTimeRetVal = this->neoDevice->getOSTime()->getCpuTimeHost(&hostTimestampForAvg);
    CmdListWaitEventParameters waitEventsParameters = {
        .outWaitCmds = nullptr,
        .relaxedOrderingAllowed = false,
        .trackDependencies = true,
        .waitForImplicitInOrderDependency = true,
        .skipAddingWaitEventsToResidency = false,
        .dualStreamCopyOffloadOperation = false,
    };
    auto ret = L0::CommandList::fromHandle(this->globalTimestampCommandList)->appendWriteGlobalTimestamp((uint64_t *)this->globalTimestampAllocation, nullptr, 0, nullptr, waitEventsParameters);
    if (ret != ZE_RESULT_SUCCESS) {
        return ZE_RESULT_ERROR_DEVICE_LOST;
    }

    // Copy over the device timestamp data
    *deviceTimestamp = *static_cast<uint64_t *>(this->globalTimestampAllocation);

    // get CPU time
    cpuHostTimeRetVal &= this->neoDevice->getOSTime()->getCpuTimeHost(hostTimestamp);
    if (!cpuHostTimeRetVal) {
        return ZE_RESULT_ERROR_DEVICE_LOST;
    }

    // Average the host timestamp
    *hostTimestamp = (*hostTimestamp + hostTimestampForAvg) / 2;

    return ZE_RESULT_SUCCESS;
}

ze_result_t Device::getGlobalTimestampsUsingOsInterface(uint64_t *hostTimestamp, uint64_t *deviceTimestamp) {

    NEO::TimeStampData queueTimeStamp;
    NEO::TimeQueryStatus retVal = this->neoDevice->getOSTime()->getGpuCpuTime(&queueTimeStamp, true);
    if (retVal == NEO::TimeQueryStatus::deviceLost) {
        return ZE_RESULT_ERROR_DEVICE_LOST;
    } else if (retVal == NEO::TimeQueryStatus::unsupportedFeature) {
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }

    *deviceTimestamp = queueTimeStamp.gpuTimeStamp;
    *hostTimestamp = queueTimeStamp.cpuTimeinNS;

    if (NEO::debugManager.flags.PrintGlobalTimestampInNs.get()) {
        const auto &capabilityTable = this->neoDevice->getHardwareInfo().capabilityTable;
        const auto validBits = std::min(capabilityTable.timestampValidBits, capabilityTable.kernelTimestampValidBits);
        uint64_t kernelTimestampMaxValueInCycles = std::numeric_limits<uint64_t>::max();
        if (validBits < 64u) {
            kernelTimestampMaxValueInCycles = (1ull << validBits) - 1;
        }
        const uint64_t deviceTsinNs = (*deviceTimestamp & kernelTimestampMaxValueInCycles) * this->neoDevice->getDeviceInfo().outProfilingTimerResolution;
        PRINT_STRING(true, stdout,
                     "Host timestamp in ns : %llu | Device timestamp in ns : %llu\n", *hostTimestamp, deviceTsinNs);
    }

    return ZE_RESULT_SUCCESS;
}

ze_result_t Device::getSubDevices(uint32_t *pCount, ze_device_handle_t *phSubdevices) {
    // Given FLAT device Hierarchy mode, then a count of 0 is returned since no traversal is allowed.
    if (this->neoDevice->getExecutionEnvironment()->getDeviceHierarchyMode() == NEO::DeviceHierarchyMode::flat ||
        this->neoDevice->getRootDeviceEnvironment().isExposeSingleDeviceMode()) {
        *pCount = 0;
        return ZE_RESULT_SUCCESS;
    }
    if (*pCount == 0) {
        *pCount = this->numSubDevices;
        return ZE_RESULT_SUCCESS;
    }

    if (phSubdevices == nullptr) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    if (*pCount > this->numSubDevices) {
        *pCount = this->numSubDevices;
    }

    for (uint32_t i = 0; i < *pCount; i++) {
        phSubdevices[i] = this->subDevices[i];
    }

    return ZE_RESULT_SUCCESS;
}

ze_result_t Device::getCacheProperties(uint32_t *pCount, ze_device_cache_properties_t *pCacheProperties) {
    if (*pCount == 0) {
        *pCount = 1;
        return ZE_RESULT_SUCCESS;
    }

    if (*pCount > 1) {
        *pCount = 1;
    }

    const auto &hardwareInfo = this->getHwInfo();
    const uint32_t subDeviceCount = this->getNEODevice()->getNumAggregatedSubDevices();
    pCacheProperties[0].cacheSize = hardwareInfo.gtSystemInfo.L3CacheSizeInKb * subDeviceCount * MemoryConstants::kiloByte;
    pCacheProperties[0].flags = 0;

    if (pCacheProperties->pNext) {
        auto extendedProperties = reinterpret_cast<ze_device_cache_properties_t *>(pCacheProperties->pNext);
        if (extendedProperties->stype == ZE_STRUCTURE_TYPE_CACHE_RESERVATION_EXT_DESC) {
            constexpr size_t cacheLevel{3U};
            auto cacheReservationProperties = reinterpret_cast<ze_cache_reservation_ext_desc_t *>(extendedProperties);
            cacheReservationProperties->maxCacheReservationSize = this->cacheReservation ? this->cacheReservation->getMaxCacheReservationSize(cacheLevel) : 0U;
        } else if (extendedProperties->stype == ZE_STRUCTURE_TYPE_DEVICE_CACHELINE_SIZE_EXT) {
            auto cacheLineSizeProperties = reinterpret_cast<ze_device_cache_line_size_ext_t *>(extendedProperties);
            cacheLineSizeProperties->cacheLineSize = hardwareInfo.caps.cacheLineSize;
        } else {
            return ZE_RESULT_ERROR_UNSUPPORTED_ENUMERATION;
        }
    }

    return ZE_RESULT_SUCCESS;
}

void Device::getMemRangeHandleProperties(ze_device_external_memory_properties_t *pExternalMemoryProperties, ze_external_memory_type_flags_t rangeExportTypes) {
    for (auto extension = static_cast<ze_base_properties_t *>(pExternalMemoryProperties->pNext); extension != nullptr; extension = static_cast<ze_base_properties_t *>(extension->pNext)) {
        if (static_cast<ze_structure_type_ext_t>(extension->stype) == ZE_INTEL_STRUCTURE_TYPE_DEVICE_MEM_RANGE_HANDLE_EXP_PROPERTIES) {
            reinterpret_cast<ze_intel_device_mem_range_handle_exp_properties_t *>(extension)->rangeExportTypes = rangeExportTypes;
        }
    }
}

ze_result_t Device::reserveCache(size_t cacheLevel, size_t cacheReservationSize) {
    if (!this->cacheReservation) {
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }

    if (cacheLevel == 0U) {
        cacheLevel = 3U;
    }

    if (cacheLevel != 3U) {
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }

    if (cacheReservation->getMaxCacheReservationSize(cacheLevel) == 0U) {
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }

    auto result = cacheReservation->reserveCache(cacheLevel, cacheReservationSize);
    if (result == false) {
        return ZE_RESULT_ERROR_UNINITIALIZED;
    }

    return ZE_RESULT_SUCCESS;
}

ze_result_t Device::setCacheAdvice(void *ptr, size_t regionSize, ze_cache_ext_region_t cacheRegion) {
    if (!this->cacheReservation) {
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }

    if (cacheRegion == ze_cache_ext_region_t::ZE_CACHE_EXT_REGION_DEFAULT) {
        cacheRegion = ze_cache_ext_region_t::ZE_CACHE_EXT_REGION_NON_RESERVED;
    }

    const auto cacheLevel{[cacheRegion]() {
        switch (cacheRegion) {
        case ze_cache_ext_region_t::ZE_CACHE_EXT_REGION_RESERVED:
        case ze_cache_ext_region_t::ZE_CACHE_EXT_REGION_NON_RESERVED:
            return 3U;
        default:
            UNRECOVERABLE_IF(true);
        }
    }()};

    if (cacheReservation->getMaxCacheReservationSize(cacheLevel) == 0) {
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }

    switch (cacheReservation->setCacheAdvice(ptr, regionSize, cacheRegion)) {
    case NEO::MemoryOperationsStatus::success:
        return ZE_RESULT_SUCCESS;
    case NEO::MemoryOperationsStatus::inUse:
        return ZE_RESULT_ERROR_NOT_AVAILABLE;
    default:
        return ZE_RESULT_ERROR_UNINITIALIZED;
    }
}

ze_result_t Device::imageGetProperties(const ze_image_desc_t *desc,
                                       ze_image_properties_t *pImageProperties) {
    const auto &deviceInfo = this->neoDevice->getDeviceInfo();

    if (deviceInfo.imageSupport) {
        pImageProperties->samplerFilterFlags = ZE_IMAGE_SAMPLER_FILTER_FLAG_LINEAR;
    } else {
        pImageProperties->samplerFilterFlags = 0;
    }

    return ZE_RESULT_SUCCESS;
}

ze_result_t Device::getDeviceImageProperties(ze_device_image_properties_t *pDeviceImageProperties) {
    const auto &deviceInfo = this->neoDevice->getDeviceInfo();

    if (deviceInfo.imageSupport) {
        pDeviceImageProperties->maxImageDims1D = static_cast<uint32_t>(deviceInfo.image2DMaxWidth);
        pDeviceImageProperties->maxImageDims2D = static_cast<uint32_t>(deviceInfo.image2DMaxHeight);
        pDeviceImageProperties->maxImageDims3D = static_cast<uint32_t>(deviceInfo.image3DMaxDepth);
        pDeviceImageProperties->maxImageBufferSize = std::min(deviceInfo.maxMemAllocSize, Image::maxBufferImageSizeInBytes);
        pDeviceImageProperties->maxImageArraySlices = static_cast<uint32_t>(deviceInfo.imageMaxArraySize);
        pDeviceImageProperties->maxSamplers = deviceInfo.maxSamplers;
        pDeviceImageProperties->maxReadImageArgs = deviceInfo.maxReadImageArgs;
        pDeviceImageProperties->maxWriteImageArgs = deviceInfo.maxWriteImageArgs;

        ze_base_properties_t *extendedProperties = reinterpret_cast<ze_base_properties_t *>(pDeviceImageProperties->pNext);
        while (extendedProperties) {
            if (extendedProperties->stype == ZE_STRUCTURE_TYPE_PITCHED_ALLOC_DEVICE_EXP_PROPERTIES) {
                auto *properties = reinterpret_cast<ze_device_pitched_alloc_exp_properties_t *>(extendedProperties);
                properties->maxImageLinearHeight = deviceInfo.image2DMaxHeight;
                properties->maxImageLinearWidth = deviceInfo.image2DMaxWidth;
            } else if (extendedProperties->stype == ZE_STRUCTURE_TYPE_PITCHED_ALLOC_2DIMAGE_LINEAR_PITCH_EXP_INFO) {
                auto *pitchInfo = reinterpret_cast<ze_pitched_alloc_2dimage_linear_pitch_exp_info_t *>(extendedProperties);
                pitchInfo->pitchAlign = 64u;
                pitchInfo->maxSupportedPitch = 256 * MemoryConstants::kiloByte;
            }
            extendedProperties = reinterpret_cast<ze_base_properties_t *>(extendedProperties->pNext);
        }
    } else {
        pDeviceImageProperties->maxImageDims1D = 0u;
        pDeviceImageProperties->maxImageDims2D = 0u;
        pDeviceImageProperties->maxImageDims3D = 0u;
        pDeviceImageProperties->maxImageBufferSize = 0u;
        pDeviceImageProperties->maxImageArraySlices = 0u;
        pDeviceImageProperties->maxSamplers = 0u;
        pDeviceImageProperties->maxReadImageArgs = 0u;
        pDeviceImageProperties->maxWriteImageArgs = 0u;
    }

    return ZE_RESULT_SUCCESS;
}

ze_result_t Device::getDebugProperties(zet_device_debug_properties_t *pDebugProperties) {
    bool isDebugAttachAvailable = getOsInterface() ? getOsInterface()->isDebugAttachAvailable() : false;
    pDebugProperties->flags = 0;

    auto &hwInfo = neoDevice->getHardwareInfo();
    if (!hwInfo.capabilityTable.l0DebuggerSupported) {
        isDebugAttachAvailable = false;
    }
    if (isDebugAttachAvailable) {
        auto debugSipKernel = NEO::SipKernel::getDebugSipKernelPtr(*this->getNEODevice());

        if (debugSipKernel == nullptr) {
            PRINT_DEBUGGER_INFO_LOG("Debug SIP kernel not available", "");
        } else if (debugSipKernel->getStateSaveAreaHeader().size() == 0) {
            PRINT_DEBUGGER_INFO_LOG("Context state save area header missing", "");
        } else {
            bool tileAttach = NEO::debugManager.flags.ExperimentalEnableTileAttach.get();

            if ((isSubdevice && tileAttach) || !isSubdevice) {
                pDebugProperties->flags = zet_device_debug_property_flag_t::ZET_DEVICE_DEBUG_PROPERTY_FLAG_ATTACH;
            }
        }
    }
    return ZE_RESULT_SUCCESS;
}

ze_result_t Device::systemBarrier() { return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE; }

ze_result_t Device::activateMetricGroupsDeferred(uint32_t count,
                                                 zet_metric_group_handle_t *phMetricGroups) {

    if (!metricContext->areMetricGroupsFromSameDeviceHierarchy(count, phMetricGroups)) {
        METRICS_LOG_ERR("%s", "Mix of root device and sub-device metric group handle is not allowed");
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    auto status = ZE_RESULT_SUCCESS;
    status = metricContext->activateMetricGroupsPreferDeferred(count, phMetricGroups);
    return status;
}

BuiltInKernelLib *Device::getBuiltinFunctionsLib() { return builtins.get(); }

uint32_t Device::getMOCS(bool l3enabled, bool l1enabled) {
    return getGfxCoreHelper().getMocsIndex(*getNEODevice()->getGmmHelper(), l3enabled, l1enabled) << 1;
}

const NEO::GfxCoreHelper &Device::getGfxCoreHelper() {
    return this->neoDevice->getGfxCoreHelper();
}

const L0GfxCoreHelper &Device::getL0GfxCoreHelper() {
    return this->neoDevice->getRootDeviceEnvironment().getHelper<L0GfxCoreHelper>();
}

const NEO::ProductHelper &Device::getProductHelper() {
    return this->neoDevice->getProductHelper();
}

const NEO::CompilerProductHelper &Device::getCompilerProductHelper() {
    return this->neoDevice->getCompilerProductHelper();
}

NEO::OSInterface *Device::getOsInterface() { return neoDevice->getRootDeviceEnvironment().osInterface.get(); }

uint32_t Device::getPlatformInfo() const {
    const auto &hardwareInfo = neoDevice->getHardwareInfo();
    return hardwareInfo.platform.eRenderCoreFamily;
}

MetricDeviceContext &Device::getMetricDeviceContext() { return *metricContext; }

ze_result_t Device::activateMetricGroups() {
    if (metricContext == nullptr) {
        return ZE_RESULT_SUCCESS;
    }
    if (!metricContext->isImplicitScalingCapable()) {
        return metricContext->activateMetricGroups();
    }
    for (uint32_t i = 0; i < numSubDevices; i++) {
        auto status = subDevices[i]->getMetricDeviceContext().activateMetricGroups();
        if (status != ZE_RESULT_SUCCESS) {
            return status;
        }
    }
    return ZE_RESULT_SUCCESS;
}
uint32_t Device::getMaxNumHwThreads() const { return maxNumHwThreads; }

const NEO::HardwareInfo &Device::getHwInfo() const { return neoDevice->getHardwareInfo(); }

// Use this method to reinitialize L0::Device *device, that was created during zeInit, with the help of Device::create
Device *Device::deviceReinit(DriverHandle *driverHandle, L0::Device *device, std::unique_ptr<NEO::Device> &neoDevice, ze_result_t *returnValue) {
    auto pNeoDevice = neoDevice.release();

    return Device::create(driverHandle, pNeoDevice, false, returnValue, device);
}

Device *Device::create(DriverHandle *driverHandle, NEO::Device *neoDevice, bool isSubDevice, ze_result_t *returnValue) {
    return Device::create(driverHandle, neoDevice, isSubDevice, returnValue, nullptr);
}

Device *Device::create(DriverHandle *driverHandle, NEO::Device *neoDevice, bool isSubDevice, ze_result_t *returnValue, L0::Device *deviceL0) {
    L0::Device *device = nullptr;
    if (deviceL0 == nullptr) {
        device = new Device;
    } else {
        device = deviceL0;
    }

    UNRECOVERABLE_IF(device == nullptr);

    device->isSubdevice = isSubDevice;
    device->setDriverHandle(driverHandle);
    neoDevice->setSpecializedDevice(device);

    device->neoDevice = neoDevice;
    neoDevice->incRefInternal();

    auto &hwInfo = neoDevice->getHardwareInfo();
    auto &rootDeviceEnvironment = neoDevice->getRootDeviceEnvironment();
    auto &gfxCoreHelper = rootDeviceEnvironment.getHelper<NEO::GfxCoreHelper>();

    device->allocationsForReuse = std::make_unique<NEO::AllocationsList>(NEO::AllocationsList::ReuseOrder::newestFirst);
    bool platformImplicitScaling = gfxCoreHelper.platformSupportsImplicitScaling(rootDeviceEnvironment);
    device->implicitScalingCapable = NEO::ImplicitScalingHelper::isImplicitScalingEnabled(neoDevice->getDeviceBitfield(), platformImplicitScaling);
    device->metricContext = MetricDeviceContext::create(*device);
    device->builtins = BuiltInKernelLib::create(
        device, neoDevice->getBuiltIns());
    device->cacheReservation = CacheReservation::create(*device);
    device->maxNumHwThreads = NEO::GfxCoreHelper::getMaxThreadsForVfe(hwInfo);

    auto osInterface = rootDeviceEnvironment.osInterface.get();
    device->driverInfo.reset(NEO::DriverInfo::create(&hwInfo, osInterface));

    std::vector<char> stateSaveAreaHeader;

    if (neoDevice->getDebugger()) {
        if (neoDevice->getCompilerInterface()) {
            if (rootDeviceEnvironment.executionEnvironment.getDebuggingMode() == NEO::DebuggingMode::offline) {
                if (NEO::SipKernel::getSipKernel(*neoDevice, nullptr).getCtxOffset() == 0) {
                    PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr,
                                 "Invalid SIP binary.\n");
                }
            }
            auto &sipKernel = NEO::SipKernel::getSipKernel(*neoDevice, nullptr);
            stateSaveAreaHeader = sipKernel.getStateSaveAreaHeader();
            if (sipKernel.getStateSaveAreaSize(neoDevice) == 0) {
                *returnValue = ZE_RESULT_ERROR_DEPENDENCY_UNAVAILABLE;
            }
        } else {
            *returnValue = ZE_RESULT_ERROR_DEPENDENCY_UNAVAILABLE;
        }
    }

    NEO::GraphicsAllocation *debugSurface = device->getDebugSurface();
    if (debugSurface && stateSaveAreaHeader.size() > 0) {
        const auto &productHelper = rootDeviceEnvironment.getHelper<NEO::ProductHelper>();
        NEO::MemoryTransferHelper::transferMemoryToAllocation(productHelper.isBlitCopyRequiredForLocalMemory(rootDeviceEnvironment, *debugSurface),
                                                              *neoDevice, debugSurface, 0, stateSaveAreaHeader.data(),
                                                              stateSaveAreaHeader.size());
        auto bindlessHeapsHelper = neoDevice->getBindlessHeapsHelper();
        auto specialSsh = bindlessHeapsHelper ? bindlessHeapsHelper->getHeap(NEO::BindlessHeapsHelper::specialSsh) : nullptr;
        if (bindlessHeapsHelper && specialSsh == nullptr) {
            *returnValue = ZE_RESULT_ERROR_OUT_OF_HOST_MEMORY;
        }
        if (specialSsh) {
            auto &gfxCoreHelper = neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[debugSurface->getRootDeviceIndex()]->getHelper<NEO::GfxCoreHelper>();
            NEO::EncodeSurfaceStateArgs args;
            args.outMemory = specialSsh->getCpuBase();
            args.graphicsAddress = device->getDebugSurface()->getGpuAddress();
            args.size = device->getDebugSurface()->getUnderlyingBufferSize();
            args.mocs = device->getMOCS(false, false);
            args.numAvailableDevices = neoDevice->getNumGenericSubDevices();
            args.allocation = device->getDebugSurface();
            args.gmmHelper = neoDevice->getGmmHelper();
            args.areMultipleSubDevicesInContext = neoDevice->getNumGenericSubDevices() > 1;
            args.isDebuggerActive = true;
            gfxCoreHelper.encodeBufferSurfaceState(args);
        }
    }

    for (auto &neoSubDevice : neoDevice->getSubDevices()) {
        if (!neoSubDevice) {
            continue;
        }

        ze_device_handle_t subDevice = Device::create(driverHandle,
                                                      neoSubDevice,
                                                      true, returnValue, nullptr);
        if (subDevice == nullptr) {
            return nullptr;
        }

        auto subDeviceImp = Device::fromHandle(subDevice);

        subDeviceImp->setDebugSurface(debugSurface);
        subDeviceImp->rootDevice = device;
        device->subDevices.push_back(subDeviceImp);
    }
    device->numSubDevices = static_cast<uint32_t>(device->subDevices.size());

    auto supportDualStorageSharedMemory = neoDevice->getMemoryManager()->isLocalMemorySupported(device->neoDevice->getRootDeviceIndex());
    if (NEO::debugManager.flags.AllocateSharedAllocationsWithCpuAndGpuStorage.get() != -1) {
        supportDualStorageSharedMemory = NEO::debugManager.flags.AllocateSharedAllocationsWithCpuAndGpuStorage.get();
    }

    if (supportDualStorageSharedMemory) {
        device->pageFaultDevice = (device->implicitScalingCapable && device->numSubDevices > 0) ? device->subDevices[0] : device;
    }

    if (osInterface) {
        auto pciSpeedInfo = osInterface->getDriverModel()->getPciSpeedInfo();
        device->pciMaxSpeed.genVersion = pciSpeedInfo.genVersion;
        device->pciMaxSpeed.maxBandwidth = pciSpeedInfo.maxBandwidth;
        device->pciMaxSpeed.width = pciSpeedInfo.width;
    }

    bool isHwMode = device->getNEODevice()->getAllEngines().size() ? device->getNEODevice()->getAllEngines()[0].commandStreamReceiver->getType() == NEO::CommandStreamReceiverType::hardware : device->getNEODevice()->getRootDevice()->getAllEngines()[0].commandStreamReceiver->getType() == NEO::CommandStreamReceiverType::hardware;
    if (isHwMode) {
        device->createSysmanHandle(isSubDevice);
    }
    device->resourcesReleased = false;

    device->populateSubDeviceCopyEngineGroups();
    auto &productHelper = device->getProductHelper();
    device->calculationForDisablingEuFusionWithDpasNeeded = productHelper.isCalculationForDisablingEuFusionWithDpasNeeded(hwInfo);
    device->queuePriorityHigh = static_cast<int32_t>(NEO::getHighestQueuePriorityLevel(gfxCoreHelper));
    device->queuePriorityLow = static_cast<int32_t>(NEO::getLowestQueuePriorityLevel(gfxCoreHelper));

    return device;
}

void Device::releaseResources() {
    if (resourcesReleased) {
        return;
    }

    UNRECOVERABLE_IF(neoDevice == nullptr);

    neoDevice->stopDirectSubmissionAndWaitForCompletion();

    if (this->globalTimestampAllocation) {
        driverHandle->getSvmAllocsManager()->freeSVMAlloc(this->globalTimestampAllocation);
    }
    if (this->globalTimestampCommandList) {
        L0::CommandList::fromHandle(this->globalTimestampCommandList)->destroy();
    }

    getNEODevice()->getMemoryManager()->freeGraphicsMemory(syncDispatchTokenAllocation);

    this->bcsSplit->releaseResources(false);

    if (neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->debugger.get()) {
        neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->debugger.reset(nullptr);
    }
    if (neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->assertHandler.get()) {
        neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->assertHandler.reset(nullptr);
    }

    // close connection and async threads in debug session before releasing device resources
    if (debugSession.get()) {
        debugSession->closeConnection();
    }

    {
        std::lock_guard<std::mutex> lock(this->pageFaultCommandListMutex);
        this->pageFaultDevice = nullptr;
        if (this->pageFaultCommandList) {
            this->pageFaultCommandList->destroy();
            this->pageFaultCommandList = nullptr;
        }
    }

    for (uint32_t i = 0; i < this->numSubDevices; i++) {
        delete this->subDevices[i];
    }
    this->subDevices.clear();
    this->numSubDevices = 0;

    metricContext.reset();
    builtins.reset();
    cacheReservation.reset();

    peerCounterAllocations.freeAllocations(*neoDevice->getMemoryManager());

    deviceInOrderCounterAllocator.reset();
    hostInOrderCounterAllocator.reset();
    inOrderTimestampAllocator.reset();
    inOrderSharableEventDataAllocator.reset();
    fillPatternAllocator.reset();
    imageImplicitArgsAllocator.reset();
    hostFunctionAllocator.reset();

    if (allocationsForReuse.get()) {
        allocationsForReuse->freeAllGraphicsAllocations(neoDevice);
        allocationsForReuse.reset();
    }
    neoDevice->pollForCompletion();

    neoDevice->decRefInternal();
    neoDevice = nullptr;

    resourcesReleased = true;
}

Module *Device::getRequiredLibModule(const std::string &libName, ModuleBuildLog *buildLog) {
    auto lock = requiredLibsRegistry.lock();

    if (not requiredLibsRegistry->contains(libName)) {
        ze_result_t result = ZE_RESULT_SUCCESS;
        auto module = createRequiredLibModule(libName, nullptr, result);
        if (result != ZE_RESULT_SUCCESS) {
            append(buildLog, std::string("Failed to load dependency (" + libName + ")\n"));
            PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Creating a module from the binary: %s failed\n", libName.data());
            return nullptr;
        }
        (*requiredLibsRegistry)[libName] = module;
    }
    DEBUG_BREAK_IF(nullptr == (*requiredLibsRegistry)[libName]);
    return (*requiredLibsRegistry)[libName];
}

Module *Device::createRequiredLibModule(const std::string &libName, ModuleBuildLog *buildLog, ze_result_t &result) {
    std::string reqLibBinaryDirPath;
    if (not NEO::RequiredLibsHelpers::getRequiredLibDirPath(libName, requiredLibsOptionalSearchPaths, reqLibBinaryDirPath)) {
        result = ZE_RESULT_ERROR_DEPENDENCY_UNAVAILABLE;
        return nullptr;
    }

    auto reqLibBuff = getBufferFromFile(reqLibBinaryDirPath, libName);

    return doCreateRequiredLibModule(reqLibBuff, buildLog, result);
}

NEO::BuiltIn::Resource Device::getBufferFromFile(const std::string &dirPath, const std::string &fileName) const {
    return NEO::BuiltIn::FileStorage(dirPath).load(fileName);
}

Module *Device::doCreateRequiredLibModule(NEO::BuiltIn::Resource &reqLibBuff, ModuleBuildLog *buildLog, ze_result_t &result) {
    ze_module_desc_t moduleDesc = {
        .stype = ZE_STRUCTURE_TYPE_MODULE_DESC,
        .pNext = nullptr,
        .format = ZE_MODULE_FORMAT_NATIVE,
        .inputSize = reqLibBuff.size,
        .pInputModule = reinterpret_cast<const uint8_t *>(reqLibBuff.data),
        .pBuildFlags = nullptr,
        .pConstants = nullptr};
    return Module::create(this, &moduleDesc, buildLog, ModuleType::user, &result);
}

Device::~Device() {
    releaseResources();

    if (!isSubdevice) {
        if (pSysmanDevice != nullptr) {
            delete pSysmanDevice;
            pSysmanDevice = nullptr;
        }
    } else {
        debugSession.release();
    }
}

NEO::PreemptionMode Device::getDevicePreemptionMode() const {
    return neoDevice->getPreemptionMode();
}

const NEO::DeviceInfo &Device::getDeviceInfo() const {
    return neoDevice->getDeviceInfo();
}

NEO::GraphicsAllocation *Device::allocateManagedMemoryFromHostPtr(void *buffer, size_t size, struct CommandList *commandList) {
    char *baseAddress = reinterpret_cast<char *>(buffer);
    NEO::GraphicsAllocation *allocation = nullptr;
    bool allocFound = false;
    std::vector<NEO::SvmAllocationData *> allocDataArray = driverHandle->findAllocationsWithinRange(buffer, size, &allocFound);
    if (allocFound) {
        return allocDataArray[0]->gpuAllocations.getGraphicsAllocation(getRootDeviceIndex());
    }

    if (!allocDataArray.empty()) {
        UNRECOVERABLE_IF(commandList == nullptr);
        for (auto &allocData : allocDataArray) {
            allocation = allocData->gpuAllocations.getGraphicsAllocation(getRootDeviceIndex());
            char *allocAddress = reinterpret_cast<char *>(allocation->getGpuAddress());
            size_t allocSize = allocData->size;

            driverHandle->getSvmAllocsManager()->removeSVMAlloc(*allocData);
            neoDevice->getMemoryManager()->freeGraphicsMemory(allocation);
            commandList->eraseDeallocationContainerEntry(allocation);
            commandList->eraseResidencyContainerEntry(allocation);

            if (allocAddress < baseAddress) {
                buffer = reinterpret_cast<void *>(allocAddress);
                baseAddress += size;
                size = ptrDiff(baseAddress, allocAddress);
                baseAddress = reinterpret_cast<char *>(buffer);
            } else {
                allocAddress += allocSize;
                baseAddress += size;
                if (allocAddress > baseAddress) {
                    baseAddress = reinterpret_cast<char *>(buffer);
                    size = ptrDiff(allocAddress, baseAddress);
                } else {
                    baseAddress = reinterpret_cast<char *>(buffer);
                }
            }
        }
    }

    allocation = neoDevice->getMemoryManager()->allocateGraphicsMemoryWithProperties(
        {getRootDeviceIndex(), false, size, NEO::AllocationType::bufferHostMemory, false, neoDevice->getDeviceBitfield()},
        buffer);

    if (allocation == nullptr) {
        return allocation;
    }

    NEO::SvmAllocationData allocData(getRootDeviceIndex());
    allocData.gpuAllocations.addAllocation(allocation);
    allocData.cpuAllocation = nullptr;
    allocData.size = size;
    allocData.memoryType = InternalMemoryType::notSpecified;
    allocData.device = nullptr;
    driverHandle->getSvmAllocsManager()->insertSVMAlloc(allocData);

    return allocation;
}

NEO::GraphicsAllocation *Device::allocateMemoryFromHostPtr(const void *buffer, size_t size, bool hostCopyAllowed) {
    NEO::AllocationProperties properties = {getRootDeviceIndex(), false, size,
                                            NEO::AllocationType::externalHostPtr,
                                            false, neoDevice->getDeviceBitfield()};
    // L3 must be flushed only if host memory is a transfer destination.
    properties.flags.flushL3RequiredForRead = properties.flags.flushL3RequiredForWrite = !hostCopyAllowed;
    properties.flags.hostCopySource = hostCopyAllowed;
    auto allocation = neoDevice->getMemoryManager()->allocateGraphicsMemoryWithProperties(properties,
                                                                                          buffer);
    if (allocation == nullptr && hostCopyAllowed) {
        allocation = neoDevice->getMemoryManager()->allocateInternalGraphicsMemoryWithHostCopy(neoDevice->getRootDeviceIndex(),
                                                                                               neoDevice->getDeviceBitfield(),
                                                                                               buffer,
                                                                                               size);
    }

    return allocation;
}

NEO::GraphicsAllocation *Device::obtainReusableAllocation(size_t requiredSize, NEO::AllocationType type) {
    auto alloc = allocationsForReuse->detachAllocation(requiredSize, nullptr, nullptr, type);
    if (alloc == nullptr) {
        return nullptr;
    } else {
        return alloc.release();
    }
}

void Device::storeReusableAllocation(NEO::GraphicsAllocation &alloc) {
    allocationsForReuse->pushTailOne(alloc);
}

bool Device::isQueueGroupOrdinalValid(uint32_t ordinal) {
    auto &engineGroups = getActiveDevice()->getRegularEngineGroups();
    uint32_t numEngineGroups = static_cast<uint32_t>(engineGroups.size());
    uint32_t numSubDeviceCopyEngineGroups = static_cast<uint32_t>(this->subDeviceCopyEngineGroups.size());

    uint32_t totalEngineGroups = numEngineGroups + numSubDeviceCopyEngineGroups;
    if (ordinal >= totalEngineGroups) {
        return false;
    }

    return true;
}

bool Device::adjustOrdinalAndIndexForForcedBcsEngine(uint32_t &ordinal, uint32_t &index) {
    if ((NEO::debugManager.flags.ForceBcsEngineIndex.get() == -1) || !NEO::EngineHelper::isCopyOnlyEngineType(getEngineGroupTypeForOrdinal(ordinal))) {
        return true;
    }

    auto &engineGroups = getActiveDevice()->getRegularEngineGroups();
    uint32_t numEngineGroups = static_cast<uint32_t>(engineGroups.size());

    index = static_cast<uint32_t>(NEO::debugManager.flags.ForceBcsEngineIndex.get());

    constexpr uint32_t invalidOrdinal = std::numeric_limits<uint32_t>::max();

    auto findOrdinal = [&](NEO::EngineGroupType type) -> uint32_t {
        bool subDeviceCopyEngines = (ordinal >= numEngineGroups);
        auto &lookupGroup = subDeviceCopyEngines ? this->subDeviceCopyEngineGroups : engineGroups;

        uint32_t foundOrdinal = invalidOrdinal;

        for (uint32_t i = 0; i < lookupGroup.size(); i++) {
            if (lookupGroup[i].engineGroupType == type) {
                foundOrdinal = (i + (subDeviceCopyEngines ? numEngineGroups : 0));
                break;
            }
        }

        return foundOrdinal;
    };

    if (index == 0 && getEngineGroupTypeForOrdinal(ordinal) != NEO::EngineGroupType::copy) {
        ordinal = findOrdinal(NEO::EngineGroupType::copy);
    } else if (index > 0) {
        if (getEngineGroupTypeForOrdinal(ordinal) != NEO::EngineGroupType::linkedCopy) {
            ordinal = findOrdinal(NEO::EngineGroupType::linkedCopy);
        }
        index--;
    }

    return (ordinal != invalidOrdinal);
}

bool Device::isQueueGroupOrdinalAndIndexValid(uint32_t ordinal, uint32_t index) {
    if (!isQueueGroupOrdinalValid(ordinal)) {
        return false;
    }

    if (!adjustOrdinalAndIndexForForcedBcsEngine(ordinal, index)) {
        return false;
    }

    auto &engineGroups = getActiveDevice()->getRegularEngineGroups();
    uint32_t numEngineGroups = static_cast<uint32_t>(engineGroups.size());

    if (ordinal < numEngineGroups) {
        return index < engineGroups[ordinal].engines.size();
    }

    return index < this->subDeviceCopyEngineGroups[ordinal - numEngineGroups].engines.size();
}

ze_command_queue_priority_t Device::getEffectiveQueuePriority(ze_command_queue_priority_t priority, std::optional<int> priorityLevel, bool copyOnly) {
    if (priorityLevel.has_value()) {
        auto levelPriority = NEO::getQueuePriorityFromLevel(NEO::QueuePriorityLevel{priorityLevel.value()});
        priority = (levelPriority == NEO::QueuePriority::high) ? ZE_COMMAND_QUEUE_PRIORITY_PRIORITY_HIGH : ZE_COMMAND_QUEUE_PRIORITY_NORMAL;
    }

    if (priority == ZE_COMMAND_QUEUE_PRIORITY_PRIORITY_HIGH) {
        return ZE_COMMAND_QUEUE_PRIORITY_PRIORITY_HIGH;
    }

    if (isSuitableForLowPriority(priority, copyOnly)) {
        return ZE_COMMAND_QUEUE_PRIORITY_PRIORITY_LOW;
    }

    return ZE_COMMAND_QUEUE_PRIORITY_NORMAL;
}

ze_result_t Device::getCsrForOrdinalAndIndex(NEO::CommandStreamReceiver **csr, uint32_t ordinal, uint32_t index, ze_command_queue_priority_t priority, std::optional<int> priorityLevel, uint8_t powerHint, bool *queueOwnershipTaken) {
    return selectCsrForOrdinalAndIndex(csr, ordinal, index, priority, priorityLevel, powerHint, true, queueOwnershipTaken);
}

ze_result_t Device::getCsrForReassignment(NEO::CommandStreamReceiver **csr, uint32_t ordinal, uint32_t index, ze_command_queue_priority_t priority, std::optional<int> priorityLevel, uint8_t powerHint, bool *queueOwnershipTaken) {
    return selectCsrForOrdinalAndIndex(csr, ordinal, index, priority, priorityLevel, powerHint, false, queueOwnershipTaken);
}

ze_result_t Device::selectCsrForOrdinalAndIndex(NEO::CommandStreamReceiver **csr, uint32_t ordinal, uint32_t index, ze_command_queue_priority_t priority, std::optional<int> priorityLevel, uint8_t powerHint,
                                                bool sharedContextPriorityOverrideAllowed, bool *queueOwnershipTaken) {
    *queueOwnershipTaken = false;
    auto activeDevice = getActiveDevice();
    auto &engineGroups = activeDevice->getRegularEngineGroups();
    uint32_t numEngineGroups = static_cast<uint32_t>(engineGroups.size());

    if (!this->isQueueGroupOrdinalValid(ordinal)) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    if (!adjustOrdinalAndIndexForForcedBcsEngine(ordinal, index)) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    const NEO::GfxCoreHelper &gfxCoreHelper = neoDevice->getGfxCoreHelper();
    bool secondaryContextsEnabled = gfxCoreHelper.areSecondaryContextsSupported();

    auto contextPriority = NEO::EngineUsage::regular;
    auto engineGroupType = getEngineGroupTypeForOrdinal(ordinal);
    bool copyOnly = NEO::EngineHelper::isCopyOnlyEngineType(engineGroupType);

    auto effectivePriority = getEffectiveQueuePriority(priority, priorityLevel, copyOnly);

    if (effectivePriority == ZE_COMMAND_QUEUE_PRIORITY_PRIORITY_HIGH) {
        contextPriority = NEO::EngineUsage::highPriority;
    } else if (effectivePriority == ZE_COMMAND_QUEUE_PRIORITY_PRIORITY_LOW) {
        contextPriority = NEO::EngineUsage::lowPriority;
    }

    auto selectedDevice = this;
    if (ordinal < numEngineGroups) {
        if (copyOnly && activeDevice != this->neoDevice) {
            selectedDevice = activeDevice->getSpecializedDevice<Device>();
        }

        if (powerHint == NEO::OsContext::getUmdPowerHintMax()) {
            auto result = getCsrForPowerHint(csr, copyOnly);
            if (result == ZE_RESULT_SUCCESS) {
                return result;
            }
        }

        auto &engines = engineGroups[ordinal].engines;
        if (index >= engines.size()) {
            return ZE_RESULT_ERROR_INVALID_ARGUMENT;
        }

        if (contextPriority == NEO::EngineUsage::lowPriority) {
            auto result = getCsrForLowPriority(csr, engines[index].getEngineType());
            DEBUG_BREAK_IF(result != ZE_RESULT_SUCCESS);
            if (result != ZE_RESULT_SUCCESS) {
                return result;
            }
        } else {
            *csr = engines[index].commandStreamReceiver;
        }

    } else {
        auto subDeviceOrdinal = ordinal - numEngineGroups;
        if (index >= this->subDeviceCopyEngineGroups[subDeviceOrdinal].engines.size()) {
            return ZE_RESULT_ERROR_INVALID_ARGUMENT;
        }
        *csr = this->subDeviceCopyEngineGroups[subDeviceOrdinal].engines[index].commandStreamReceiver;
        selectedDevice = this->subDevices[subDeviceOrdinal];

        if (contextPriority == NEO::EngineUsage::lowPriority && selectedDevice->getCsrForLowPriority(csr, (*csr)->getOsContext().getEngineType()) != ZE_RESULT_SUCCESS) {
            contextPriority = NEO::EngineUsage::regular;
        }
    }

    if (copyOnly && contextPriority == NEO::EngineUsage::highPriority) {
        selectedDevice->getCsrForHighPriority(csr, copyOnly);
    }

    auto &osContext = (*csr)->getOsContext();

    if (osContext.isLowPriority() && !osContext.isPartOfContextGroup()) {
        return ZE_RESULT_SUCCESS;
    }

    if (secondaryContextsEnabled &&
        neoDevice->areSecondaryEnginesAvailable() &&
        neoDevice->isSecondaryContextEngineType(osContext.getEngineType())) {
        std::optional<NEO::HwQueuePriority> hwPriority = std::nullopt;
        if (priorityLevel.has_value()) {
            hwPriority = gfxCoreHelper.getHwQueuePriority(NEO::QueuePriorityLevel{priorityLevel.value()});
        }
        if (!selectedDevice->tryAssignSecondaryContext(osContext.getEngineType(), contextPriority, hwPriority, sharedContextPriorityOverrideAllowed, csr)) {
            return ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY;
        }
        *queueOwnershipTaken = true;
    }

    return ZE_RESULT_SUCCESS;
}

bool Device::tryAssignSecondaryContext(aub_stream::EngineType engineType, NEO::EngineUsage engineUsage, std::optional<NEO::HwQueuePriority> hwPriority, bool sharedContextPriorityOverrideAllowed, NEO::CommandStreamReceiver **csr) {

    NEO::EngineTypeUsage engineTypeUsage;
    engineTypeUsage.first = engineType;
    engineTypeUsage.second = engineUsage;
    auto engine = sharedContextPriorityOverrideAllowed ? neoDevice->getSecondaryEngineCsr(engineTypeUsage, hwPriority)
                                                       : neoDevice->getSecondaryEngineCsrWithoutSharedContextPriorityOverride(engineTypeUsage, hwPriority);
    if (engine) {
        *csr = engine->commandStreamReceiver;
        return true;
    }

    return false;
}

ze_result_t Device::getCsrForLowPriority(NEO::CommandStreamReceiver **csr, aub_stream::EngineType engineType) {
    const bool copyOnly = NEO::EngineHelpers::isBcs(engineType);
    NEO::CommandStreamReceiver *lowPriorityCsrOfEngineClass = nullptr;
    for (auto &it : getActiveDevice()->getAllEngines()) {
        auto lowPriorityEngineType = it.osContext->getEngineType();
        bool engineClassMatch = NEO::EngineHelpers::isBcs(lowPriorityEngineType) == copyOnly;
        if (!it.osContext->isLowPriority() || !engineClassMatch) {
            continue;
        }
        if (lowPriorityEngineType == engineType) {
            *csr = it.commandStreamReceiver;
            return ZE_RESULT_SUCCESS;
        }
        if (lowPriorityCsrOfEngineClass == nullptr) {
            lowPriorityCsrOfEngineClass = it.commandStreamReceiver;
        }
    }

    if (lowPriorityCsrOfEngineClass != nullptr) {
        *csr = lowPriorityCsrOfEngineClass;
        return ZE_RESULT_SUCCESS;
    }

    // if the code falls through, we have no low priority context created by neoDevice.
    return ZE_RESULT_ERROR_UNKNOWN;
}
ze_result_t Device::getCsrForPowerHint(NEO::CommandStreamReceiver **csr, bool copyOnly) {
    for (auto &it : getActiveDevice()->getAllEngines()) {
        bool engineTypeMatch = NEO::EngineHelpers::isBcs(it.osContext->getEngineType()) == copyOnly;
        if (it.osContext->isPowerHint() && engineTypeMatch) {
            *csr = it.commandStreamReceiver;
            return ZE_RESULT_SUCCESS;
        }
    }

    return ZE_RESULT_ERROR_UNKNOWN;
}
ze_result_t Device::getCsrForHighPriority(NEO::CommandStreamReceiver **csr, bool copyOnly) {

    if (copyOnly) {
        auto engine = getActiveDevice()->getHpCopyEngine();
        if (engine) {
            *csr = engine->commandStreamReceiver;
            return ZE_RESULT_SUCCESS;
        }
    }

    // if the code falls through, we have no high priority context created by neoDevice.
    return ZE_RESULT_ERROR_UNKNOWN;
}

bool Device::isSuitableForLowPriority(ze_command_queue_priority_t priority, bool copyOnly) {
    bool engineSuitable = copyOnly ? getGfxCoreHelper().areSecondaryContextsSupported() : (!this->implicitScalingCapable || neoDevice->getRootDeviceEnvironment().isExposeSingleDeviceMode());

    return (priority == ZE_COMMAND_QUEUE_PRIORITY_PRIORITY_LOW && engineSuitable);
}

DebugSession *Device::getDebugSession(const zet_debug_config_t &config) {
    return debugSession.get();
}

DebugSession *Device::createDebugSession(const zet_debug_config_t &config, ze_result_t &result, bool isRootAttach) {
    if (!this->isSubdevice) {
        if (debugSession.get() == nullptr) {
            auto session = DebugSession::create(config, this, result, isRootAttach);
            debugSession.reset(session);
        } else {
            result = ZE_RESULT_SUCCESS;
        }
    } else if (NEO::debugManager.flags.ExperimentalEnableTileAttach.get()) {
        result = ZE_RESULT_SUCCESS;
        auto rootL0Device = getNEODevice()->getRootDevice()->getSpecializedDevice<Device>();
        auto session = rootL0Device->getDebugSession(config);
        if (!session) {
            session = rootL0Device->createDebugSession(config, result, isRootAttach);
        }

        if (result == ZE_RESULT_SUCCESS) {
            debugSession.reset(session->attachTileDebugSession(this));
            result = debugSession ? ZE_RESULT_SUCCESS : ZE_RESULT_ERROR_NOT_AVAILABLE;
        }
    } else {
        result = ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }

    return debugSession.get();
}

void Device::removeDebugSession() {
    debugSession.release();
}
void Device::setDebugSession(DebugSession *session) {
    debugSession.reset(session);
}
bool Device::toPhysicalSliceId(const NEO::TopologyMap &topologyMap, uint32_t &slice, uint32_t &subslice, uint32_t &deviceIndex) {
    auto hwInfo = neoDevice->getRootDeviceEnvironment().getHardwareInfo();
    uint32_t subDeviceCount = NEO::GfxCoreHelper::getSubDevicesCount(hwInfo);
    auto deviceBitfield = neoDevice->getDeviceBitfield();

    if (topologyMap.size() == subDeviceCount && !isSubdevice) {
        uint32_t sliceId = slice;
        for (uint32_t i = 0; i < topologyMap.size(); i++) {
            if (deviceBitfield.test(i)) {
                if (sliceId < topologyMap.at(i).sliceIndices.size()) {
                    slice = topologyMap.at(i).sliceIndices[sliceId];

                    if (topologyMap.at(i).sliceIndices.size() == 1) {
                        uint32_t subsliceId = subslice;
                        subslice = topologyMap.at(i).subsliceIndices[subsliceId];
                    }
                    deviceIndex = i;
                    return true;
                }
                sliceId = sliceId - static_cast<uint32_t>(topologyMap.at(i).sliceIndices.size());
            }
        }
    } else if (isSubdevice) {
        UNRECOVERABLE_IF(!deviceBitfield.any());
        uint32_t subDeviceIndex = Math::log2(static_cast<uint32_t>(deviceBitfield.to_ulong()));

        if (auto it = topologyMap.find(subDeviceIndex); it != topologyMap.end()) {
            const auto &mapping = it->second;
            if (slice < mapping.sliceIndices.size()) {
                deviceIndex = subDeviceIndex;
                slice = mapping.sliceIndices[slice];

                if (mapping.sliceIndices.size() == 1) {
                    uint32_t subsliceId = subslice;
                    subslice = mapping.subsliceIndices[subsliceId];
                }
                return true;
            }
        }
    }

    return false;
}

bool Device::toApiSliceId(const NEO::TopologyMap &topologyMap, uint32_t &slice, uint32_t &subslice, uint32_t deviceIndex) {
    auto deviceBitfield = neoDevice->getDeviceBitfield();

    if (isSubdevice) {
        UNRECOVERABLE_IF(!deviceBitfield.any());
        deviceIndex = Math::log2(static_cast<uint32_t>(deviceBitfield.to_ulong()));
    }

    if (auto it = topologyMap.find(deviceIndex); it != topologyMap.end()) {
        const auto &mapping = it->second;
        uint32_t apiSliceId = 0;
        if (!isSubdevice) {
            for (uint32_t devId = 0; devId < deviceIndex; devId++) {
                if (deviceBitfield.test(devId)) {
                    apiSliceId += static_cast<uint32_t>(topologyMap.at(devId).sliceIndices.size());
                }
            }
        }

        for (uint32_t i = 0; i < mapping.sliceIndices.size(); i++) {
            if (static_cast<uint32_t>(mapping.sliceIndices[i]) == slice) {
                apiSliceId += i;
                slice = apiSliceId;
                if (mapping.sliceIndices.size() == 1) {
                    for (uint32_t subsliceApiId = 0; subsliceApiId < mapping.subsliceIndices.size(); subsliceApiId++) {
                        if (static_cast<uint32_t>(mapping.subsliceIndices[subsliceApiId]) == subslice) {
                            subslice = subsliceApiId;
                        }
                    }
                }
                return true;
            }
        }
    }

    return false;
}

NEO::Device *Device::getActiveDevice() const {
    if (neoDevice->getNumGenericSubDevices() > 0u) {
        if (isImplicitScalingCapable()) {
            return this->neoDevice;
        }
        for (auto subDevice : this->neoDevice->getSubDevices()) {
            if (subDevice) {
                return subDevice;
            }
        }
    }
    return this->neoDevice;
}

uint32_t Device::getPhysicalSubDeviceId() {
    if (!neoDevice->isSubDevice()) {
        uint32_t deviceBitField = static_cast<uint32_t>(neoDevice->getDeviceBitfield().to_ulong());
        if (neoDevice->getDeviceBitfield().count() > 1) {
            // Clear all set bits other than the right most bit
            deviceBitField &= ~deviceBitField + 1;
        }
        return Math::log2(deviceBitField);
    }
    return static_cast<NEO::SubDevice *>(neoDevice)->getSubDeviceIndex();
}

NEO::EngineGroupType Device::getEngineGroupTypeForOrdinal(uint32_t ordinal) const {
    auto &engineGroups = getActiveDevice()->getRegularEngineGroups();
    uint32_t numEngineGroups = static_cast<uint32_t>(engineGroups.size());

    NEO::EngineGroupType engineGroupType{};
    if (ordinal < numEngineGroups) {
        engineGroupType = engineGroups[ordinal].engineGroupType;
    } else {
        engineGroupType = this->subDeviceCopyEngineGroups[ordinal - numEngineGroups].engineGroupType;
    }
    return engineGroupType;
}

ze_result_t Device::getFabricVertex(ze_fabric_vertex_handle_t *phVertex) {
    auto driverHandle = this->getDriverHandle();
    if (driverHandle->fabricVertices.empty()) {
        driverHandle->initializeVertexes();
    }

    if (fabricVertex == nullptr) {
        return ZE_RESULT_EXP_ERROR_DEVICE_IS_NOT_VERTEX;
    }

    *phVertex = fabricVertex->toHandle();
    return ZE_RESULT_SUCCESS;
}

uint32_t Device::getEventMaxPacketCount() const {
    auto &l0GfxCoreHelper = this->neoDevice->getRootDeviceEnvironment().getHelper<L0GfxCoreHelper>();

    uint32_t basePackets = l0GfxCoreHelper.getEventBaseMaxPacketCount(this->neoDevice->getRootDeviceEnvironment());
    if (this->isImplicitScalingCapable()) {
        basePackets *= static_cast<uint32_t>(neoDevice->getDeviceBitfield().count());
    }
    return basePackets;
}

ze_result_t Device::synchronize() {

    auto waitForCsr = [](NEO::CommandStreamReceiver *csr) -> ze_result_t {
        if (csr->isInitialized()) {
            auto lock = csr->obtainUniqueOwnership();
            auto taskCountToWait = csr->peekTaskCount();
            auto flushStampToWait = csr->obtainCurrentFlushStamp();
            lock.unlock();
            auto waitStatus = csr->waitForTaskCountWithKmdNotifyFallback(
                taskCountToWait,
                flushStampToWait,
                false,
                NEO::QueueThrottle::MEDIUM);
            if (waitStatus == NEO::WaitStatus::gpuHang) {
                return ZE_RESULT_ERROR_DEVICE_LOST;
            }
        }
        return ZE_RESULT_SUCCESS;
    };

    for (auto &engine : neoDevice->getAllEngines()) {
        auto ret = waitForCsr(engine.commandStreamReceiver);
        if (ret != ZE_RESULT_SUCCESS) {
            return ret;
        }
    }
    for (auto &secondaryCsr : neoDevice->getSecondaryCsrs()) {
        auto ret = waitForCsr(secondaryCsr.get());
        if (ret != ZE_RESULT_SUCCESS) {
            return ret;
        }
    }

    return ZE_RESULT_SUCCESS;
}

Device::CmdListCreateFunPtrT Device::getCmdListCreateFunc(const ze_base_desc_t *desc) {
    if (desc) {
        if (desc->stype == ZE_STRUCTURE_TYPE_MUTABLE_COMMAND_LIST_EXP_DESC || desc->stype == ZE_STRUCTURE_TYPE_MUTABLE_COMMAND_LIST_EXT_DESC) {
            return &MCL::MutableCommandList::create;
        }
    }

    return nullptr;
}

void Device::getIntelXeDeviceProperties(ze_base_properties_t *extendedProperties) const {
    auto properties = reinterpret_cast<ze_intel_xe_device_exp_properties_t *>(extendedProperties);
    auto &hwInfo = this->getHwInfo();
    const auto &gtSysInfo = hwInfo.gtSystemInfo;

    properties->numXeStacks = std::max(gtSysInfo.MultiTileArchInfo.TileCount, static_cast<uint8_t>(1));
    properties->numXeRegionsPerStack = hwInfo.featureTable.regionCount;
    properties->numXeClustersPerRegion = gtSysInfo.SliceCount / properties->numXeRegionsPerStack;
    properties->numXeCorePerCluster = getNumSubSlicesPerSlice(hwInfo);
    properties->numExecutionEnginesPerXeCore = gtSysInfo.MaxEuPerSubSlice;
    properties->maxNumHwThreadsPerExecutionEngine = getNEODevice()->getDeviceInfo().numThreadsPerEU;
    properties->maxNumLanesPerHwThread = CommonConstants::maximalSimdSize;
}

void Device::getDotProductProperties(ze_base_properties_t *extendedProperties) const {
    static_assert(ZE_DEVICE_INPUT_DATA_TYPE_FLAG_DEVICE_INPUT_DATA_INT4_PACK8_PER_SIMD_LANE == DotProductInputTypeFlags::int4Pack8, "Mismatch between internal and API - specific capabilities.");
    static_assert(ZE_DEVICE_INPUT_DATA_TYPE_FLAG_DEVICE_INPUT_DATA_INT2_PACK8_PER_SIMD_LANE == DotProductInputTypeFlags::int2Pack8, "Mismatch between internal and API - specific capabilities.");
    static_assert(ZE_DEVICE_INPUT_DATA_TYPE_FLAG_DEVICE_INPUT_DATA_FP16_PACK2_PER_SIMD_LANE == DotProductInputTypeFlags::fp16Pack2, "Mismatch between internal and API - specific capabilities.");
    static_assert(ZE_DEVICE_INPUT_DATA_TYPE_FLAG_DEVICE_INPUT_DATA_BF16_PACK2_PER_SIMD_LANE == DotProductInputTypeFlags::bf16Pack2, "Mismatch between internal and API - specific capabilities.");
    static_assert(ZE_DEVICE_INPUT_DATA_TYPE_FLAG_DEVICE_INPUT_DATA_FP8_PACK4_PER_SIMD_LANE == DotProductInputTypeFlags::fp8Pack4, "Mismatch between internal and API - specific capabilities.");
    static_assert(ZE_DEVICE_INPUT_DATA_TYPE_FLAG_DEVICE_INPUT_DATA_BF8_PACK4_PER_SIMD_LANE == DotProductInputTypeFlags::bf8Pack4, "Mismatch between internal and API - specific capabilities.");
    static_assert(ZE_DEVICE_INPUT_DATA_TYPE_FLAG_DEVICE_INPUT_DATA_E2M1_PACK8_PER_SIMD_LANE == DotProductInputTypeFlags::e2m1Pack8, "Mismatch between internal and API - specific capabilities.");
    static_assert(ZE_DEVICE_INPUT_DATA_TYPE_FLAG_DEVICE_INPUT_DATA_INT8_PACK4_PER_SIMD_LANE == DotProductInputTypeFlags::int8Pack4, "Mismatch between internal and API - specific capabilities.");
    static_assert(ZE_DEVICE_INPUT_DATA_TYPE_FLAG_DEVICE_INPUT_DATA_SCALING_UINT8 == DotProductInputTypeFlags::scalingUint8, "Mismatch between internal and API - specific capabilities.");
    static_assert(ZE_DEVICE_OUTPUT_DATA_TYPE_FLAG_DEVICE_OUTPUT_DATA_INT32 == DotProductOutputTypeFlags::int32, "Mismatch between internal and API - specific capabilities.");
    static_assert(ZE_DEVICE_OUTPUT_DATA_TYPE_FLAG_DEVICE_OUTPUT_DATA_FP32 == DotProductOutputTypeFlags::fp32, "Mismatch between internal and API - specific capabilities.");
    static_assert(ZE_DEVICE_OUTPUT_DATA_TYPE_FLAG_DEVICE_OUTPUT_DATA_FP16 == DotProductOutputTypeFlags::fp16, "Mismatch between internal and API - specific capabilities.");
    static_assert(ZE_DEVICE_OUTPUT_DATA_TYPE_FLAG_DEVICE_OUTPUT_DATA_BF16 == DotProductOutputTypeFlags::bf16, "Mismatch between internal and API - specific capabilities.");

    auto dotProductProperties = reinterpret_cast<ze_device_compute_dotproduct_ext_properties_t *>(extendedProperties);
    dotProductProperties->dp_caps = ZE_DEVICE_DP_CAPABILITY_FLAG_DEVICE_NON_SYSTOLIC_DPA4_SIMD_ALL;
    dotProductProperties->dpv4_input_types = ZE_DEVICE_INPUT_DATA_TYPE_FLAG_DEVICE_INPUT_DATA_INT8_PACK4_PER_SIMD_LANE;
    dotProductProperties->dpv4_output_types = ZE_DEVICE_OUTPUT_DATA_TYPE_FLAG_DEVICE_OUTPUT_DATA_INT32;
    dotProductProperties->dpas_input_types = 0u;
    dotProductProperties->dpas_output_types = 0u;
    dotProductProperties->bdpas_input_types = 0u;
    dotProductProperties->bdpas_output_types = 0u;

    const auto &hwInfo = this->neoDevice->getHardwareInfo();
    const auto &caps = hwInfo.caps;
    if (caps.dotProductAccumulateSystolicSupported) {
        dotProductProperties->dp_caps |= ZE_DEVICE_DP_CAPABILITY_FLAG_DEVICE_SYSTOLIC_DPAS_DEPTH8 |
                                         ZE_DEVICE_DP_CAPABILITY_FLAG_DEVICE_SYSTOLIC_OUTPUT_MATRIX_ROWCOUNT_UPTO8;
        if (caps.systolicDotProductSimdLaneCount == 8u) {
            dotProductProperties->dp_caps |= ZE_DEVICE_DP_CAPABILITY_FLAG_DEVICE_SYSTOLIC_DPAS_SIMD8;
        }
        if (caps.systolicDotProductSimdLaneCount == 16u) {
            dotProductProperties->dp_caps |= ZE_DEVICE_DP_CAPABILITY_FLAG_DEVICE_SYSTOLIC_DPAS_SIMD16;
        }
        dotProductProperties->dpas_input_types = caps.systolicDotProductInputTypes;
        dotProductProperties->dpas_output_types = caps.systolicDotProductOutputTypes;
        if (this->neoDevice->getCompilerProductHelper().isMatrixMultiplyAccumulateTF32Supported(hwInfo)) {
            dotProductProperties->dpas_input_types |= ZE_DEVICE_INPUT_DATA_TYPE_FLAG_DEVICE_INPUT_DATA_TF32_PACK1_PER_SIMD_LANE;
        }
    }
    if (caps.blockScaledSystolicDotProductInputTypes != 0u) {
        dotProductProperties->dp_caps |= ZE_DEVICE_DP_CAPABILITY_FLAG_DEVICE_SYSTOLIC_BDPAS_SIMD16 |
                                         ZE_DEVICE_DP_CAPABILITY_FLAG_DEVICE_SYSTOLIC_BDPAS_DEPTH8;
        dotProductProperties->bdpas_input_types = caps.blockScaledSystolicDotProductInputTypes;
        dotProductProperties->bdpas_output_types = caps.blockScaledSystolicDotProductOutputTypes;
    }
}

void Device::getReadonlyMemoryExtProperties(ze_base_properties_t *extendedProperties) {
    auto *roProperties = reinterpret_cast<ze_device_readonly_memory_ext_properties_t *>(extendedProperties);
    auto capability = ZE_DEVICE_READONLY_MEMORY_CAPABILITY_NONE;
    auto *osInterface = neoDevice->getRootDeviceEnvironment().osInterface.get();
    if (osInterface) {
        auto *driverModel = osInterface->getDriverModel();
        if (driverModel->getDriverModelType() == NEO::DriverModelType::wddm) {
            capability = ZE_DEVICE_READONLY_MEMORY_CAPABILITY_HINT;
        } else if (driverModel->isVmBindSupported()) {
            capability = ZE_DEVICE_READONLY_MEMORY_CAPABILITY_ENFORCED;
        }
    }
    roProperties->readonlyCapability = capability;
}

bool Device::isIgcaTargetPropertiesEnabled() {
    return NEO::debugManager.flags.EnableIgcaTargetProperties.get() == 1;
}

ze_result_t Device::getIgcaTargetExtProperties(ze_base_desc_t *extendedProperties) const {
    static_assert(ZE_IGCA_FEATURE_SET_EXT_FLAG_COMPUTE == IgcaFeatureSet::compute, "Mismatch between internal and API - specific IGCA feature sets.");
    static_assert(ZE_IGCA_FEATURE_SET_EXT_FLAG_RENDER == IgcaFeatureSet::render, "Mismatch between internal and API - specific IGCA feature sets.");
    static_assert(ZE_IGCA_FEATURE_SET_EXT_FLAG_EXACT == IgcaFeatureSet::exact, "Mismatch between internal and API - specific IGCA feature sets.");

    IgcaTarget igcaTarget{};
    const auto ipVersion = neoDevice->getCompilerProductHelper().getHwIpVersion(neoDevice->getHardwareInfo());
    if (!isIgcaTargetPropertiesEnabled() || !ProductConfigHelper::getIgcaTarget(ipVersion, igcaTarget)) {
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }

    auto igcaProperties = reinterpret_cast<ze_device_igca_target_ext_properties_t *>(extendedProperties);
    igcaProperties->target = igcaTarget.target;
    igcaProperties->featureSets = igcaTarget.featureSets & (IgcaFeatureSet::compute | IgcaFeatureSet::render);
    return ZE_RESULT_SUCCESS;
}

uint32_t Device::getAggregatedCopyOffloadIncrementValue() {
    if (aggregatedCopyIncValue != 0) {
        return aggregatedCopyIncValue;
    }

    uint32_t numTiles = std::max(getNEODevice()->getNumSubDevices(), 1u);
    uint32_t bcsSplitEngines = 1;
    uint64_t lcmResult = 1;

    if (getNEODevice()->isBcsSplitSupported()) {
        if (bcsSplit->cmdLists.empty()) {
            auto csr = getNEODevice()->tryGetRegularEngineGroup(NEO::EngineGroupType::copy)->engines[0].commandStreamReceiver;
            UNRECOVERABLE_IF(!csr);
            bcsSplit->setupDevice(csr, false, false);
            UNRECOVERABLE_IF(bcsSplit->cmdLists.empty());
        }
        bcsSplitEngines = static_cast<uint32_t>(bcsSplit->cmdLists.size());
    }

    for (uint32_t i = 2; i <= bcsSplitEngines; i++) {
        lcmResult = std::lcm(lcmResult, i);
    }

    UNRECOVERABLE_IF(lcmResult * numTiles > std::numeric_limits<uint32_t>::max());

    aggregatedCopyIncValue = (static_cast<uint32_t>(lcmResult * numTiles));

    return aggregatedCopyIncValue;
}

void Device::setDebugSurface(NEO::GraphicsAllocation *debugSurface) {
    this->getNEODevice()->setDebugSurface(debugSurface);
}

NEO::GraphicsAllocation *Device::getDebugSurface() const {
    return this->getNEODevice()->getDebugSurface();
}

uint32_t Device::getRootDeviceIndex() const {
    return neoDevice->getRootDeviceIndex();
}

NEO::DebuggerL0 *Device::getL0Debugger() {
    return getNEODevice()->getL0Debugger();
}

static void setupTagAllocatorForSimulation(NEO::TagAllocatorBase &allocator, NEO::Device &neoDevice) {
    auto csr = neoDevice.getDefaultEngine().commandStreamReceiver;
    if (csr->isTbxMode()) {
        csr->setupTagAllocatorForSimulation(allocator);
    }
}

template <typename NodeT>
NEO::TagAllocatorBase *getInOrderCounterAllocator(std::unique_ptr<NEO::TagAllocatorBase> &allocator, std::mutex &inOrderAllocatorMutex, NEO::Device &neoDevice, uint32_t immediateWritePostSyncOffset) {
    if (!allocator.get()) {
        std::unique_lock<std::mutex> lock(inOrderAllocatorMutex);

        if (!allocator.get()) {
            RootDeviceIndicesContainer rootDeviceIndices = {neoDevice.getRootDeviceIndex()};

            const size_t maxPartitionCount = neoDevice.getDeviceBitfield().count();

            const size_t nodeSize = alignUp(immediateWritePostSyncOffset * maxPartitionCount, MemoryConstants::cacheLineSize * 4) * 2; // Multiplied by 2 to handle 32b overflow

            DEBUG_BREAK_IF(alignUp(nodeSize, MemoryConstants::cacheLineSize) * NodeT::defaultAllocatorTagCount > MemoryConstants::pageSize64k);

            allocator = std::make_unique<NEO::TagAllocator<NodeT>>(rootDeviceIndices, neoDevice.getMemoryManager(), NodeT::defaultAllocatorTagCount,
                                                                   MemoryConstants::cacheLineSize, nodeSize, 0, false, false, neoDevice.getDeviceBitfield());
            setupTagAllocatorForSimulation(*allocator, neoDevice);
        }
    }

    return allocator.get();
}

NEO::TagAllocatorBase *Device::getDeviceInOrderCounterAllocator() {
    return getInOrderCounterAllocator<NEO::DeviceAllocNodeType<true>>(deviceInOrderCounterAllocator, inOrderAllocatorMutex, *getNEODevice(), getL0GfxCoreHelper().getImmediateWritePostSyncOffset());
}

NEO::TagAllocatorBase *Device::getHostInOrderCounterAllocator() {
    return getInOrderCounterAllocator<NEO::DeviceAllocNodeType<false>>(hostInOrderCounterAllocator, inOrderAllocatorMutex, *getNEODevice(), getL0GfxCoreHelper().getImmediateWritePostSyncOffset());
}

NEO::TagAllocatorBase *Device::getInOrderSharableEventDataAllocator() {
    if (!inOrderSharableEventDataAllocator.get()) {
        std::unique_lock<std::mutex> lock(inOrderAllocatorMutex);
        if (!inOrderSharableEventDataAllocator.get()) {
            RootDeviceIndicesContainer rootDeviceIndices = {getNEODevice()->getRootDeviceIndex()};
            size_t nodeSize = alignUp(sizeof(NEO::InOrderExecEventData), MemoryConstants::cacheLineSize);
            inOrderSharableEventDataAllocator = std::make_unique<NEO::TagAllocator<NEO::InOrderExecEventDataNodeType>>(rootDeviceIndices, getNEODevice()->getMemoryManager(), 128,
                                                                                                                       MemoryConstants::cacheLineSize, nodeSize, 0, false, false, getNEODevice()->getDeviceBitfield());
            setupTagAllocatorForSimulation(*inOrderSharableEventDataAllocator, *getNEODevice());
        }
    }
    return inOrderSharableEventDataAllocator.get();
}

NEO::TagAllocatorBase *Device::getInOrderTimestampAllocator() {
    if (!inOrderTimestampAllocator.get()) {
        std::unique_lock<std::mutex> lock(inOrderAllocatorMutex);

        if (!inOrderTimestampAllocator.get()) {
            RootDeviceIndicesContainer rootDeviceIndices = {getNEODevice()->getRootDeviceIndex()};

            size_t packetsCountPerElement = getEventMaxPacketCount();
            size_t alignment = getGfxCoreHelper().getTimestampPacketAllocatorAlignment();

            inOrderTimestampAllocator = getL0GfxCoreHelper().getInOrderTimestampAllocator(rootDeviceIndices, getNEODevice()->getMemoryManager(), 256, packetsCountPerElement, alignment, getNEODevice()->getDeviceBitfield());
            setupTagAllocatorForSimulation(*inOrderTimestampAllocator, *getNEODevice());
        }
    }

    return inOrderTimestampAllocator.get();
}

NEO::TagAllocatorBase *Device::getFillPatternAllocator() {
    if (!this->fillPatternAllocator.get()) {
        static std::mutex mtx;
        std::unique_lock<std::mutex> lock(mtx);

        if (!this->fillPatternAllocator.get()) {
            RootDeviceIndicesContainer rootDeviceIndices = {getNEODevice()->getRootDeviceIndex()};
            const auto &hwInfo = getHwInfo();
            const size_t tagStride = hwInfo.caps.cacheLineSize;
            fillPatternAllocator = std::make_unique<NEO::TagAllocator<NEO::FillPaternNodeType>>(rootDeviceIndices, getNEODevice()->getMemoryManager(), static_cast<uint32_t>(MemoryConstants::pageSize2M / tagStride),
                                                                                                tagStride, tagStride, 0, false, false, getNEODevice()->getDeviceBitfield());
        }
    }

    return this->fillPatternAllocator.get();
}

NEO::TagAllocatorBase *Device::getImageImplicitArgsAllocator() {
    if (!this->imageImplicitArgsAllocator.get()) {
        static std::mutex mtx;
        std::unique_lock<std::mutex> lock(mtx);

        if (!this->imageImplicitArgsAllocator.get()) {
            RootDeviceIndicesContainer rootDeviceIndices = {getNEODevice()->getRootDeviceIndex()};
            const size_t tagStride = alignUp(static_cast<size_t>(ImageImplicitArgs::getSize()), static_cast<size_t>(getHwInfo().caps.cacheLineSize));
            imageImplicitArgsAllocator = std::make_unique<NEO::TagAllocator<NEO::ImageImplicitArgsNodeType>>(rootDeviceIndices, getNEODevice()->getMemoryManager(), static_cast<uint32_t>(MemoryConstants::pageSize64k / tagStride),
                                                                                                             tagStride, tagStride, 0, false, false, getNEODevice()->getDeviceBitfield());
        }
    }

    return this->imageImplicitArgsAllocator.get();
}

uint32_t Device::getNextSyncDispatchQueueId() {
    auto newValue = syncDispatchQueueIdAllocator.fetch_add(1);

    UNRECOVERABLE_IF(newValue == (std::numeric_limits<uint32_t>::max() - 1));

    ensureSyncDispatchTokenAllocation();

    return newValue;
}

void Device::ensureSyncDispatchTokenAllocation() {
    if (!syncDispatchTokenAllocation) {
        std::unique_lock<std::mutex> lock(syncDispatchTokenMutex);

        if (!syncDispatchTokenAllocation) {

            const NEO::AllocationProperties allocationProperties(getRootDeviceIndex(), true, MemoryConstants::pageSize,
                                                                 NEO::AllocationType::syncDispatchToken,
                                                                 true, false, getNEODevice()->getDeviceBitfield());

            syncDispatchTokenAllocation = getNEODevice()->getMemoryManager()->allocateGraphicsMemoryWithProperties(allocationProperties);
            UNRECOVERABLE_IF(syncDispatchTokenAllocation == nullptr);

            memset(syncDispatchTokenAllocation->getUnderlyingBuffer(), 0, syncDispatchTokenAllocation->getUnderlyingBufferSize());
        }
    }
}

ze_result_t Device::getPriorityLevels(int32_t *lowestPriority, int32_t *highestPriority) {

    *highestPriority = queuePriorityHigh;
    *lowestPriority = queuePriorityLow;

    return ZE_RESULT_SUCCESS;
}

NEO::HostFunctionAllocator *Device::getHostFunctionAllocator(NEO::CommandStreamReceiver *csr) {
    if (!hostFunctionAllocator) {
        std::unique_lock<std::mutex> lock(hostFunctionAllocatorMutex);

        if (!hostFunctionAllocator) {

            uint32_t rootDeviceIndex = getNEODevice()->getRootDeviceIndex();
            uint32_t maxRootDeviceIndex = static_cast<uint32_t>(getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments.size() - 1);

            const bool isTbx = csr->isTbxMode();
            constexpr size_t defaultPoolSize = MemoryConstants::pageSize64k;

            hostFunctionAllocator = std::make_unique<NEO::HostFunctionAllocator>(getNEODevice()->getMemoryManager(),
                                                                                 csr,
                                                                                 defaultPoolSize,
                                                                                 rootDeviceIndex,
                                                                                 maxRootDeviceIndex,
                                                                                 csr->getActivePartitions(),
                                                                                 isTbx);
        }
    }

    return hostFunctionAllocator.get();
}

} // namespace L0
