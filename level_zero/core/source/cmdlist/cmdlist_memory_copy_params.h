/*
 * Copyright (C) 2025-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "level_zero/core/source/cmdlist/cmdlist_wait_event_parameters.h"

#include "cmdlist_memory_copy_params_ext.h"

#include <cstddef>
#include <cstdint>

namespace NEO {
class GraphicsAllocation;
struct SvmAllocationData;
} // namespace NEO

namespace L0 {
struct CommandList;

// Caches allocations found during obtainAllocData
// to avoid redundant lookups in resolveAlignedAllocation
struct MemAllocInfo {
    NEO::SvmAllocationData *svmAlloc{nullptr};
    NEO::GraphicsAllocation *importedHostAlloc{nullptr};
    NEO::GraphicsAllocation *cachedHostAlloc{nullptr};
    NEO::GraphicsAllocation *explicitAlloc{nullptr};
};

struct CmdListMemoryCopyParams {
    uint64_t forceAggregatedEventIncValue = 0;
    const void *bcsSplitBaseSrcPtr = nullptr;
    void *bcsSplitBaseDstPtr = nullptr;
    CommandList *copyOffloadSubCmdList = nullptr;
    size_t bcsSplitTotalSrcSize = 0;
    size_t bcsSplitTotalDstSize = 0;
    bool relaxedOrderingDispatch = false;
    bool forceDisableCopyOnlyInOrderSignaling = false;
    bool copyOffloadAllowed = false;
    bool keepCopyOffloadDecision = false;
    bool taskCountUpdateRequired = false;
    bool bscSplitEnabled = false;
    bool isWriteSplitCandidate = false;
    CmdListMemoryCopyParamsExt paramsExt{};
    CmdListWaitEventParameters waitEventsParameters{};
    MemAllocInfo dstAllocInfo{};
    MemAllocInfo srcAllocInfo{};

    bool hasExplicitAllocs() const {
        return (dstAllocInfo.explicitAlloc != nullptr) || (srcAllocInfo.explicitAlloc != nullptr);
    }
};

} // namespace L0
