/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/source/helpers/debug_helpers.h"

#include "level_zero/api/opencl/source/helpers/leo_cl_validators.h"
#include <level_zero/ze_api.h>

#include <cstddef>
#include <cstdint>

namespace NEO {
namespace LEO {

struct RectCopySide {
    const size_t *origin;
    size_t rowPitch;
    size_t slicePitch;
};

[[nodiscard]] inline ze_copy_region_t toZeCopyRegion(const size_t *origin, const size_t *region) noexcept {
    return {static_cast<uint32_t>(origin[0]), static_cast<uint32_t>(origin[1]), static_cast<uint32_t>(origin[2]),
            static_cast<uint32_t>(region[0]), static_cast<uint32_t>(region[1]), static_cast<uint32_t>(region[2])};
}

inline ze_result_t appendMemoryCopyRect(ze_command_list_handle_t cmdList, void *dstPtr, RectCopySide dst, const void *srcPtr, RectCopySide src,
                                        const size_t *region, ze_event_handle_t hSignalEvent, uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents) {
    applyDefaultRectPitches(region, dst.rowPitch, dst.slicePitch, 1u);
    applyDefaultRectPitches(region, src.rowPitch, src.slicePitch, 1u);

    UNRECOVERABLE_IF(!rectArgsFitInUint32(dst.origin, region, dst.rowPitch, dst.slicePitch));
    UNRECOVERABLE_IF(!rectArgsFitInUint32(src.origin, region, src.rowPitch, src.slicePitch));

    const auto dstRegion = toZeCopyRegion(dst.origin, region);
    const auto srcRegion = toZeCopyRegion(src.origin, region);
    return zeCommandListAppendMemoryCopyRegion(cmdList,
                                               dstPtr, &dstRegion, static_cast<uint32_t>(dst.rowPitch), static_cast<uint32_t>(dst.slicePitch),
                                               srcPtr, &srcRegion, static_cast<uint32_t>(src.rowPitch), static_cast<uint32_t>(src.slicePitch),
                                               hSignalEvent, numWaitEvents, phWaitEvents);
}

} // namespace LEO
} // namespace NEO
