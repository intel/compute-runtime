/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "level_zero/api/opencl/source/helpers/leo_cl_validators.h"
#include "level_zero/api/opencl/source/mem_obj/leo_image.h"
#include "level_zero/core/source/image/image_imp.h"
#include "level_zero/core/source/image/internal_core_image_ext.h"

#include "CL/cl.h"

#include <cstddef>
#include <cstdint>

namespace NEO {
namespace LEO {

// The shared built-in image<->buffer copy kernels address the host buffer using the row-pitch
// kernel argument for the work-item Y dimension. For a 1D image array the Y dimension is the
// array-layer index, so the distance between consecutive array elements (the slice pitch) must be
// supplied as the row pitch passed to the L0 copy entrypoints. This matters for mip-mapped 1D
// arrays, where the per-element slice pitch (spanning the whole mip chain) is larger than the row
// pitch. Mirrors the legacy OpenCL path (see enqueueReadImage / enqueueWriteImage). For every other
// image type, and when no distinct slice pitch is supplied, the row pitch is used unchanged.
inline uint32_t getL0ImageRowPitch(cl_mem_object_type imageType, size_t rowPitch, size_t slicePitch) {
    if (imageType == CL_MEM_OBJECT_IMAGE1D_ARRAY && slicePitch > rowPitch) {
        return static_cast<uint32_t>(slicePitch);
    }
    return static_cast<uint32_t>(rowPitch);
}

inline void resolveHostPitchesForCustomPitchImage(bool imageHasCustomPitch, size_t elementSize,
                                                  const size_t *region, size_t &rowPitch, size_t &slicePitch) {
    if (imageHasCustomPitch) {
        applyDefaultRectPitches(region, rowPitch, slicePitch, elementSize);
    }
}

inline uint32_t getOclMipLevel(Image *pImage, const size_t *origin) {
    if (pImage == nullptr || origin == nullptr) {
        return 0u;
    }
    if (pImage->getL0Object()->getImageInfo().imgDesc.numMipLevels <= 1u) {
        return 0u;
    }
    return static_cast<uint32_t>(origin[getMipLevelOriginIndex(pImage->getClObjectType())]);
}

inline L0::ze_image_region_mip_level_exp_desc_t createZeImageRegionWithMipLevel(Image *pImage,
                                                                                const size_t *origin,
                                                                                const size_t *region) {
    const uint32_t dimensions = getUsedImageDimensions(pImage->getClObjectType());
    auto valueInDimension = [dimensions](const size_t *values, uint32_t dimension, uint32_t valueOutsideImage) {
        return dimension < dimensions ? static_cast<uint32_t>(values[dimension]) : valueOutsideImage;
    };

    L0::ze_image_region_mip_level_exp_desc_t desc{};
    desc.originX = valueInDimension(origin, 0u, 0u);
    desc.originY = valueInDimension(origin, 1u, 0u);
    desc.originZ = valueInDimension(origin, 2u, 0u);
    desc.width = valueInDimension(region, 0u, 1u);
    desc.height = valueInDimension(region, 1u, 1u);
    desc.depth = valueInDimension(region, 2u, 1u);
    desc.mipLevel = getOclMipLevel(pImage, origin);
    return desc;
}

} // namespace LEO
} // namespace NEO
