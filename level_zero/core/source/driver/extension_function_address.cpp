/*
 * Copyright (C) 2024-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/core/source/driver/extension_function_address.h"

#include "level_zero/api/core/ze_graph_api_entrypoints.h"
#include "level_zero/api/extensions/public/ze_exp_ext.h"
#include "level_zero/api/internal/l0_internal.h"
#include "level_zero/core/source/driver/experimental_extensions.h"
#include "level_zero/ddi/ze_ddi_tables.h"
#include "level_zero/driver_experimental/mcl_ext/zex_mutable_cmdlist_ext.h"
#include "level_zero/driver_experimental/zex_api.h"
#include "level_zero/driver_experimental/zex_cmdlist.h"
#include "level_zero/driver_experimental/zex_context.h"
#include "level_zero/driver_experimental/zex_visit.h"
#include "level_zero/ze_intel_gpu.h"
#include "level_zero/zes_intel_gpu_sysman.h"
#include "level_zero/zet_intel_gpu_metric.h"

#include <cstring>

namespace L0 {

#define RETURN_FUNC_PTR_IF_EXIST(name)    \
    {                                     \
        if (functionName == #name) {      \
            void *ret = ((void *)(name)); \
            return ret;                   \
        }                                 \
    }

#define RETURN_L0_FUNC_PTR_IF_EXIST(name)     \
    {                                         \
        if (functionName == #name) {          \
            void *ret = ((void *)(L0::name)); \
            return ret;                       \
        }                                     \
    }

void *ExtensionFunctionAddressHelper::getExtensionFunctionAddress(const std::string &functionName) {
    RETURN_L0_FUNC_PTR_IF_EXIST(zeCommandListAppendHostFunction);
    RETURN_L0_FUNC_PTR_IF_EXIST(zeEventGetCounterBasedFlags);

    // core ext graphs without a graph ddi table entry
    RETURN_L0_FUNC_PTR_IF_EXIST(zeGraphPauseCaptureExt);
    RETURN_L0_FUNC_PTR_IF_EXIST(zeGraphResumeCaptureExt);
    RETURN_L0_FUNC_PTR_IF_EXIST(zeGraphGetIdExt);

    if (functionName == "zeCommandListVisitExt") {
        return reinterpret_cast<void *>(L0::globalDriverDispatch.coreCommandList.pfnVisitExt);
    }
    if (functionName == "zeGraphVisitExt") {
        return reinterpret_cast<void *>(L0::globalDriverDispatch.coreGraph.pfnVisitExt);
    }

    auto experimentalFunction = ExtensionFunctionAddressHelper::getExperimentalExtensionFunctionAddress(functionName);
    if (experimentalFunction != nullptr && ExperimentalExtensions::areDisabled()) {
        ExperimentalExtensions::printBlocked("function", functionName.c_str());
        return nullptr;
    }
    return experimentalFunction;
}

void *ExtensionFunctionAddressHelper::getExperimentalExtensionFunctionAddress(const std::string &functionName) {
    // driver
    RETURN_L0_FUNC_PTR_IF_EXIST(zexDriverImportExternalPointer);
    RETURN_L0_FUNC_PTR_IF_EXIST(zexDriverReleaseImportedPointer);
    RETURN_L0_FUNC_PTR_IF_EXIST(zexDriverGetHostPointerBaseAddress);
    RETURN_L0_FUNC_PTR_IF_EXIST(zeIntelGetDriverVersionString);

    // device
    RETURN_FUNC_PTR_IF_EXIST(zeDeviceGetPriorityLevels);

    // module and kernel
    RETURN_L0_FUNC_PTR_IF_EXIST(zexKernelGetBaseAddress);
    RETURN_L0_FUNC_PTR_IF_EXIST(zexKernelGetArgumentSize);
    RETURN_L0_FUNC_PTR_IF_EXIST(zexKernelGetArgumentType);
    RETURN_L0_FUNC_PTR_IF_EXIST(zeIntelKernelGetBinaryExp);

    // memory
    RETURN_L0_FUNC_PTR_IF_EXIST(zexMemGetIpcHandles);
    RETURN_L0_FUNC_PTR_IF_EXIST(zexMemOpenIpcHandles);
    RETURN_L0_FUNC_PTR_IF_EXIST(zeIntelMemMapDeviceMemToHost);
    RETURN_L0_FUNC_PTR_IF_EXIST(zeIntelMemGetHandleForAddressRange);

    // command list
    RETURN_L0_FUNC_PTR_IF_EXIST(zexCommandListAppendWaitOnMemory);
    RETURN_L0_FUNC_PTR_IF_EXIST(zexCommandListAppendWaitOnMemory64);
    RETURN_L0_FUNC_PTR_IF_EXIST(zexCommandListAppendWriteToMemory);
    RETURN_L0_FUNC_PTR_IF_EXIST(zexCommandListAppendCustomOperation);
    RETURN_L0_FUNC_PTR_IF_EXIST(zexCommandListSetCleanupCallback);
    RETURN_L0_FUNC_PTR_IF_EXIST(zexCommandListVerifyMemory);

    // event
    RETURN_L0_FUNC_PTR_IF_EXIST(zexCounterBasedEventCreate);
    RETURN_L0_FUNC_PTR_IF_EXIST(zexEventGetDeviceAddress);
    RETURN_L0_FUNC_PTR_IF_EXIST(zexCounterBasedEventCreate2);
    RETURN_L0_FUNC_PTR_IF_EXIST(zexCounterBasedEventGetIpcHandle);
    RETURN_L0_FUNC_PTR_IF_EXIST(zexCounterBasedEventOpenIpcHandle);
    RETURN_L0_FUNC_PTR_IF_EXIST(zexCounterBasedEventCloseIpcHandle);
    RETURN_L0_FUNC_PTR_IF_EXIST(zexDeviceGetAggregatedCopyOffloadIncrementValue);

    // image
    RETURN_FUNC_PTR_IF_EXIST(zeMemGetPitchFor2dImage);
    RETURN_FUNC_PTR_IF_EXIST(zeImageGetDeviceOffsetExp);

    // context
    RETURN_L0_FUNC_PTR_IF_EXIST(zexMemFreeRegisterCallbackExt);

    // mutable command list extension
    RETURN_FUNC_PTR_IF_EXIST(zexCommandListGetVariable);
    RETURN_FUNC_PTR_IF_EXIST(zexKernelSetArgumentVariable);
    RETURN_FUNC_PTR_IF_EXIST(zexVariableSetValue);
    RETURN_FUNC_PTR_IF_EXIST(zexCommandListGetLabel);
    RETURN_FUNC_PTR_IF_EXIST(zexCommandListSetLabel);
    RETURN_FUNC_PTR_IF_EXIST(zexCommandListAppendJump);
    RETURN_FUNC_PTR_IF_EXIST(zexCommandListAppendLoadRegVariable);
    RETURN_FUNC_PTR_IF_EXIST(zexCommandListAppendStoreRegVariable);
    RETURN_FUNC_PTR_IF_EXIST(zexCommandListTempMemSetEleCount);
    RETURN_FUNC_PTR_IF_EXIST(zexCommandListTempMemGetSize);
    RETURN_FUNC_PTR_IF_EXIST(zexCommandListTempMemSet);
    RETURN_FUNC_PTR_IF_EXIST(zexCommandListGetNativeBinary);
    RETURN_FUNC_PTR_IF_EXIST(zexCommandListLoadNativeBinary);
    RETURN_FUNC_PTR_IF_EXIST(zexCommandListAppendVariableLaunchKernel);
    RETURN_FUNC_PTR_IF_EXIST(zexKernelSetVariableGroupSize);
    RETURN_FUNC_PTR_IF_EXIST(zexVariableGetInfo);
    RETURN_FUNC_PTR_IF_EXIST(zexCommandListGetVariablesList);
    RETURN_FUNC_PTR_IF_EXIST(zexCommandListAppendMILoadRegReg);
    RETURN_FUNC_PTR_IF_EXIST(zexCommandListAppendMILoadRegMem);
    RETURN_FUNC_PTR_IF_EXIST(zexCommandListAppendMILoadRegImm);
    RETURN_FUNC_PTR_IF_EXIST(zexCommandListAppendMIStoreRegMem);
    RETURN_FUNC_PTR_IF_EXIST(zexCommandListAppendMIMath);

    // graphs exp extension for backward compatibility
    RETURN_L0_FUNC_PTR_IF_EXIST(zeGraphCreateExp);
    RETURN_L0_FUNC_PTR_IF_EXIST(zeCommandListBeginGraphCaptureExp);
    RETURN_L0_FUNC_PTR_IF_EXIST(zeCommandListBeginCaptureIntoGraphExp);
    RETURN_L0_FUNC_PTR_IF_EXIST(zeCommandListEndGraphCaptureExp);
    RETURN_L0_FUNC_PTR_IF_EXIST(zeCommandListInstantiateGraphExp);
    RETURN_L0_FUNC_PTR_IF_EXIST(zeCommandListAppendGraphExp);
    RETURN_L0_FUNC_PTR_IF_EXIST(zeGraphDestroyExp);
    RETURN_L0_FUNC_PTR_IF_EXIST(zeExecutableGraphDestroyExp);
    RETURN_L0_FUNC_PTR_IF_EXIST(zeCommandListIsGraphCaptureEnabledExp);
    RETURN_L0_FUNC_PTR_IF_EXIST(zeGraphIsEmptyExp);
    RETURN_L0_FUNC_PTR_IF_EXIST(zeGraphDumpContentsExp);
    RETURN_L0_FUNC_PTR_IF_EXIST(zeCommandListGetGraphExp);
    RETURN_L0_FUNC_PTR_IF_EXIST(zeGraphSetDestructionCallbackExp);
    RETURN_L0_FUNC_PTR_IF_EXIST(zeGraphGetNodesExp);
    RETURN_L0_FUNC_PTR_IF_EXIST(zeGraphNodeGetPropertiesExp);
    RETURN_L0_FUNC_PTR_IF_EXIST(zeGraphNodesUpdateExp);
    RETURN_L0_FUNC_PTR_IF_EXIST(zeExecutableGraphNodesUpdateExp);
    RETURN_L0_FUNC_PTR_IF_EXIST(zeExecutableGraphUpdateExp);

    // Metrics
    RETURN_FUNC_PTR_IF_EXIST(zetIntelMetricCalculationOperationCreateExp);
    RETURN_FUNC_PTR_IF_EXIST(zetIntelMetricCalculationOperationDestroyExp);
    RETURN_FUNC_PTR_IF_EXIST(zetIntelMetricCalculationOperationGetExcludedMetricsExp);
    RETURN_FUNC_PTR_IF_EXIST(zetIntelMetricCalculationOperationGetReportFormatExp);
    RETURN_FUNC_PTR_IF_EXIST(zetIntelMetricCalculateValuesExp);
    RETURN_FUNC_PTR_IF_EXIST(zetIntelMetricScopesGetExp);
    RETURN_FUNC_PTR_IF_EXIST(zetIntelMetricScopeGetPropertiesExp);
    RETURN_FUNC_PTR_IF_EXIST(zetIntelMetricSupportedScopesGetExp);
    RETURN_FUNC_PTR_IF_EXIST(zetIntelMetricTypeIpBitsExp);

    return ExtensionFunctionAddressHelper::getAdditionalExtensionFunctionAddress(functionName);
}

#undef RETURN_FUNC_PTR_IF_EXIST
#undef RETURN_L0_FUNC_PTR_IF_EXIST

} // namespace L0
