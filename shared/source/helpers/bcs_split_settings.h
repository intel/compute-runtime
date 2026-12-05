/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/source/sku_info/sku_info_base.h"

#include <cstddef>
#include <cstdint>

namespace NEO {
struct BcsSplitSettings {
    BcsInfoMask allEngines = {};
    BcsInfoMask h2dEngines = {};
    BcsInfoMask d2hEngines = {};
    size_t perEngineMaxSize = 1;
    uint32_t minRequiredTotalCsrCount = 0;
    uint32_t requiredTileCount = 0;
    bool enabled = false;
    bool copyOffloadOnly = false;
    bool highPriorityQueuesSupported = true;
};
} // namespace NEO
