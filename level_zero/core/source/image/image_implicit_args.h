/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "CL/cl.h"

#include <cstdint>

namespace L0 {

struct ImageImplicitArgs {
    const uint8_t structSize = sizeof(ImageImplicitArgs);
    uint8_t structVersion;
    uint64_t imageWidth;
    uint64_t imageHeight;
    uint64_t imageDepth;
    uint64_t imageArraySize;
    uint32_t numSamples;
    cl_channel_type channelType;
    cl_channel_order channelOrder;
    uint32_t numMipLevels;

    static constexpr uint8_t getSize() { return sizeof(ImageImplicitArgs); }
};

static_assert(ImageImplicitArgs::getSize() == 56);

} // namespace L0
