/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/source/helpers/device_bitfield.h"
#include "shared/source/helpers/surface_format_info.h"
#include "shared/source/memory_manager/allocation_type.h"

#include <cstdint>
#include <memory>
#include <vector>

namespace NEO {
class TagNodeBase;
struct SurfaceStateInHeapInfo;
} // namespace NEO

namespace L0 {

struct ImageAllocationCacheKey {
    NEO::ImageInfo imgInfo = {};
    NEO::DeviceBitfield deviceBitfield = {};
    NEO::AllocationType allocationType = {};
    uint32_t rootDeviceIndex = 0u;
    bool preferCompressed = false;

    bool matches(const ImageAllocationCacheKey &other) const;
};

struct ImageBindlessState {
    ImageBindlessState();
    ~ImageBindlessState();
    ImageBindlessState(ImageBindlessState &&other) noexcept;
    ImageBindlessState &operator=(ImageBindlessState &&other) noexcept;

    std::vector<std::unique_ptr<NEO::SurfaceStateInHeapInfo>> mipLevelBindlessInfos;
    std::unique_ptr<NEO::SurfaceStateInHeapInfo> mediaBlockBindlessInfo;
    std::vector<uint8_t> encodedSurfaceStates;
    NEO::TagNodeBase *implicitArgsTag = nullptr;
    bool mainBindlessSlotsWritten = false;
};

} // namespace L0
