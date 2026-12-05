/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/gmm_helper/gmm_resource_create_desc_helper.h"

#include "shared/source/gmm_helper/gmm_format_helper.h"
#include "shared/source/gmm_helper/gmm_resource_create_desc.h"
#include "shared/source/gmm_helper/gmm_resource_usage_helper.h"
#include "shared/source/helpers/ptr_math.h"

namespace NEO {

namespace {
GMM_RESOURCE_TYPE toGmmResourceType(GmmResourceType type) {
    switch (type) {
    case GmmResourceType::buffer:
        return RESOURCE_BUFFER;
    case GmmResourceType::image1D:
        return RESOURCE_1D;
    case GmmResourceType::image2D:
        return RESOURCE_2D;
    case GmmResourceType::image3D:
        return RESOURCE_3D;
    default:
        return RESOURCE_INVALID;
    }
}

void applyTiling(GMM_RESCREATE_PARAMS &params, ImageTilingMode tiling) {
    switch (tiling) {
    case ImageTilingMode::tiledW:
        params.Flags.Info.TiledW = true;
        break;
    case ImageTilingMode::tiledX:
        params.Flags.Info.TiledX = true;
        break;
    case ImageTilingMode::tiledY:
        params.Flags.Info.TiledY = true;
        break;
    case ImageTilingMode::tiledYf:
        params.Flags.Info.TiledYf = true;
        break;
    case ImageTilingMode::tiledYs:
        params.Flags.Info.TiledYs = true;
        break;
    case ImageTilingMode::tiled4:
        params.Flags.Info.Tile4 = true;
        break;
    case ImageTilingMode::tiled64:
        params.Flags.Info.Tile64 = true;
        break;
    default:
        break;
    }
}
} // namespace

GMM_RESCREATE_PARAMS toGmmResCreateParams(const GmmResourceCreateDesc &desc) {
    GMM_RESCREATE_PARAMS params = {};
    params.Type = toGmmResourceType(desc.type);
    params.Format = toGmmResourceFormat(desc.format);
    params.Usage = toGmmResourceUsage(desc.usage);
    params.BaseWidth64 = desc.width;
    params.BaseHeight = desc.height;
    params.Depth = desc.depth;
    params.ArraySize = desc.arraySize;
    params.MaxLod = desc.maxLod;
    params.BaseAlignment = desc.alignment;
    applyTiling(params, desc.tiling);

    if (desc.existingSysMem != nullptr) {
        params.Flags.Info.ExistingSysMem = 1;
        params.pExistingSysMem = castToUint64(desc.existingSysMem);
        params.ExistingSysMemSize = desc.existingSysMemSize;
    }

    params.NoGfxMemory = desc.flags.noGfxMemory;
    params.Flags.Info.Linear = desc.flags.linear;
    params.Flags.Info.Cacheable = desc.flags.cpuCacheable;
    params.Flags.Info.LocalOnly = desc.flags.localOnly;
    params.Flags.Info.NonLocalOnly = desc.flags.nonLocalOnly;
    params.Flags.Info.NotLockable = desc.flags.notLockable;
    params.Flags.Info.NoOptimizationPadding = desc.flags.noOptimizationPadding;
    params.Flags.Gpu.NoRestriction = desc.flags.noRestriction;
    params.Flags.Gpu.Texture = desc.flags.texture;
    params.Flags.Wa.__ForceOtherHVALIGN4 = desc.flags.hvAlign4Forced;

    params.Flags.Info.RenderCompressed = desc.compression.renderCompressed;
    params.Flags.Info.MediaCompressed = desc.compression.mediaCompressed;
    params.Flags.Info.NotCompressed = desc.compression.notCompressed;
    params.Flags.Gpu.CCS = desc.compression.ccs;
    params.Flags.Gpu.UnifiedAuxSurface = desc.compression.unifiedAuxSurface;
    params.Flags.Gpu.IndirectClearColor = desc.compression.indirectClearColor;

    params.MultiTileArch.Enable = desc.multiTileArch.enable;
    params.MultiTileArch.TileInstanced = desc.multiTileArch.tileInstanced;
    params.MultiTileArch.GpuVaMappingSet = desc.multiTileArch.gpuVaMappingSet;
    params.MultiTileArch.LocalMemPreferredSet = desc.multiTileArch.localMemPreferredSet;
    params.MultiTileArch.LocalMemEligibilitySet = desc.multiTileArch.localMemEligibilitySet;

    applyCreateDescExtension(params, desc.extension);
    return params;
}

} // namespace NEO
