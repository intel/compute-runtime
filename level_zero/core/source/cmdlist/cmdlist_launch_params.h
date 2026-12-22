/*
 * Copyright (C) 2023-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/source/helpers/definitions/command_encoder_args.h"

#include "level_zero/core/source/cmdlist/command_to_patch.h"
#include <level_zero/ze_api.h>

#include "cmdlist_launch_params_ext.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace NEO {
struct EncodeKernelArgsExt;
} // namespace NEO

namespace L0 {

struct CmdListNonUniformLaunchArgs {
    uint32_t globalWorkSize[3] = {1u, 1u, 1u};
    uint32_t enqueuedGroupSize[3] = {1u, 1u, 1u};
    uint32_t workDim = 1u;
};

struct CmdListNonUniformLaunchRegion {
    uint32_t groupSize[3] = {1u, 1u, 1u};
    uint32_t groupStart[3] = {0u, 0u, 0u};
    ze_group_count_t groupCount = {1u, 1u, 1u};
};

struct CmdListNonUniformLaunch {
    static constexpr uint32_t maxRegionCount = 8u;

    explicit CmdListNonUniformLaunch(const CmdListNonUniformLaunchArgs &launchArgs);

    CmdListNonUniformLaunchArgs args;
    std::array<CmdListNonUniformLaunchRegion, maxRegionCount> regions{};
    uint32_t regionCount = 0u;
    uint32_t totalGroupCount[3] = {1u, 1u, 1u};
};

struct CmdListKernelLaunchParams {
    void *outWalker = nullptr;
    void *cmdWalkerBuffer = nullptr;
    void *hostPayloadBuffer = nullptr;
    NEO::EncodeKernelArgsExt *outDispatchKernelArgsExt = nullptr;
    CommandToPatchInCmdList *outSyncCommand = nullptr;
    CommandToPatchContainer *outListCommands = nullptr;
    CmdListKernelLaunchParamsExt launchParamsExt{};
    const CmdListNonUniformLaunch *nonUniformLaunch = nullptr;
    const CmdListNonUniformLaunchRegion *nonUniformLaunchRegion = nullptr;
    uint64_t threadDataHash = 0u;
    uint64_t programmaticWaitCounterValue = 0u;
    size_t syncBufferPatchIndex = std::numeric_limits<size_t>::max();
    size_t scratchAddressPatchIndex = std::numeric_limits<size_t>::max();
    uint32_t externalPerThreadScratchSize[2] = {0U, 0U};
    NEO::RequiredPartitionDim requiredPartitionDim = NEO::RequiredPartitionDim::none;
    NEO::RequiredDispatchWalkOrder requiredDispatchWalkOrder = NEO::RequiredDispatchWalkOrder::none;
    uint32_t numKernelsInSplitLaunch = 0;
    uint32_t numKernelsExecutedInSplitLaunch = 0;
    uint32_t reserveExtraPayloadSpace = 0;
    bool isIndirect = false;
    bool isPredicate = false;
    bool isCooperative = false;
    bool isKernelSplitOperation = false;
    bool isBuiltInKernel = false;
    bool isDestinationAllocationInSystemMemory = false;
    bool isDestinationAllocationImported = false;
    bool isHostSignalScopeEvent = false;
    bool inOrderNonWalkerSignalingRequired = false;
    bool pipeControlSignalling = false;
    bool omitAddingKernelArgumentResidency = false;
    bool omitAddingKernelInternalResidency = false;
    bool omitAddingEventResidency = false;
    bool omitAddingWaitEventsResidency = false;
    bool makeKernelCommandView = false;
    bool relaxedOrderingDispatch = false;
    bool isKernelPatched = false;
    bool threadDataCacheHitOnPrefetch = false;
    bool isGraphNodePresent = false;
    bool useProgrammaticWait = false;
    bool isThreadDataHashValid = false;
};
} // namespace L0
