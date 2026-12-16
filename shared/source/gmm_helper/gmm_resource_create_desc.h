/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/source/gmm_helper/gmm_format.h"
#include "shared/source/gmm_helper/gmm_resource_usage_type.h"
#include "shared/source/helpers/image_tiling_mode.h"

#include "gmm_resource_create_desc_extension.h"

#include <cstddef>
#include <cstdint>

namespace NEO {

enum class GmmResourceType : uint32_t {
    invalid = 0,
    buffer,
    image1D,
    image2D,
    image3D
};

struct GmmResourceCreateFlags {
    bool linear = false;
    bool cpuCacheable = false;
    bool localOnly = false;
    bool nonLocalOnly = false;
    bool notLockable = false;
    bool noGfxMemory = false;
    bool noOptimizationPadding = false;
    bool noRestriction = false;
    bool texture = false;
    bool hvAlign4Forced = false;
};

struct GmmResourceCompressionFlags {
    bool renderCompressed = false;
    bool mediaCompressed = false;
    bool notCompressed = false;
    bool ccs = false;
    bool unifiedAuxSurface = false;
    bool indirectClearColor = false;
};

struct GmmResourceMultiTileArch {
    bool enable = false;
    bool tileInstanced = false;
    uint8_t gpuVaMappingSet = 0;
    uint8_t localMemPreferredSet = 0;
    uint8_t localMemEligibilitySet = 0;
};

struct GmmResourceCreateDesc {
    GmmResourceType type = GmmResourceType::invalid;
    GmmFormat format = GmmFormat::invalid;
    GmmResourceUsageType usage = GmmResourceUsageType::unknown;
    uint64_t width = 0;
    uint32_t height = 0;
    uint32_t depth = 0;
    uint32_t arraySize = 0;
    uint32_t maxLod = 0;
    uint32_t alignment = 0;
    ImageTilingMode tiling = ImageTilingMode::notTiled;
    const void *existingSysMem = nullptr;
    size_t existingSysMemSize = 0;
    GmmResourceCreateFlags flags;
    GmmResourceCompressionFlags compression;
    GmmResourceMultiTileArch multiTileArch;
    GmmResourceCreateDescExtension extension;
};

} // namespace NEO
