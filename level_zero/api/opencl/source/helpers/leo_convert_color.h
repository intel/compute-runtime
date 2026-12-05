/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/source/helpers/basic_math_float.h"
#include "shared/source/helpers/string.h"
#include "shared/source/helpers/surface_format_info.h"

#include "CL/cl.h"

#include <algorithm>
#include <array>
#include <utility>

namespace NEO {
namespace LEO {

[[nodiscard]] constexpr int32_t selectNormalizingFactor(cl_channel_type channelType) noexcept {
    switch (channelType) {
    case CL_UNORM_INT8:
        return 0xFF;
    case CL_SNORM_INT8:
        return 0x7F;
    case CL_UNORM_INT16:
        return 0xFFFF;
    case CL_SNORM_INT16:
        return 0x7FFF;
    default:
        return 0;
    }
}

[[nodiscard]] inline float linearToSrgb(float value) {
    if (value != value) {
        return 0.0f;
    }
    if (value > 1.0f) {
        return 1.0f;
    }
    if (value < 0.0f) {
        return 0.0f;
    }
    if (value < 0.0031308f) {
        return 12.92f * value;
    }
    return 1.055f * pow(value, 1.0f / 2.4f) - 0.055f;
}

inline void convertFillColor(const void *fillColor,
                             int32_t *iFillColor,
                             const cl_image_format &oldImageFormat,
                             const cl_image_format &newImageFormat) {
    std::array<float, 4> fFillColor{};

    memcpy_s(iFillColor, 4 * sizeof(int32_t), fillColor, 4 * sizeof(int32_t));
    memcpy_s(fFillColor.data(), sizeof(fFillColor), fillColor, sizeof(fFillColor));

    const auto oldOrder = oldImageFormat.image_channel_order;
    const bool isSrgb = oldOrder == CL_sRGBA || oldOrder == CL_sBGRA;

    auto swapChannels = [&](size_t first, size_t second) {
        std::swap(iFillColor[first], iFillColor[second]);
        std::swap(fFillColor[first], fFillColor[second]);
    };
    if (oldOrder == CL_A) {
        swapChannels(0, 3);
    } else if (oldOrder == CL_BGRA || oldOrder == CL_sBGRA) {
        swapChannels(0, 2);
    }

    if (isSrgb) {
        std::ranges::transform(fFillColor.begin(), fFillColor.begin() + 3, fFillColor.begin(), linearToSrgb);
    }

    const auto newType = newImageFormat.image_channel_data_type;
    if (newType != CL_UNSIGNED_INT8 && newType != CL_UNSIGNED_INT16) {
        return;
    }

    const auto oldType = oldImageFormat.image_channel_data_type;
    const int32_t channelMask = (newType == CL_UNSIGNED_INT8) ? 0xFF : 0xFFFF;
    const auto normalizingFactor = selectNormalizingFactor(oldType);
    for (auto i = 0; i < 4; i++) {
        if (normalizingFactor > 0) {
            const float rounding = (newType == CL_UNSIGNED_INT8 && isSrgb && i < 3) ? 0.5f : 0.0f;
            iFillColor[i] = static_cast<int32_t>(normalizingFactor * fFillColor[i] + rounding);
        } else if (newType == CL_UNSIGNED_INT16 && oldType == CL_HALF_FLOAT) {
            iFillColor[i] = Math::float2Half(fFillColor[i]);
        }
        iFillColor[i] &= channelMask;
    }
}

inline cl_image_format redescribeFillColor(const ImageInfo &imageInfo) {
    auto numChannels = imageInfo.surfaceFormat->numChannels;
    auto perChannelSize = imageInfo.surfaceFormat->perChannelSizeInBytes;

    cl_channel_order redescribedOrder = (numChannels <= 1) ? CL_R : (numChannels <= 2) ? CL_RG
                                                                                       : CL_RGBA;
    cl_channel_type redescribedType = (perChannelSize <= 1) ? CL_UNSIGNED_INT8 : (perChannelSize <= 2) ? CL_UNSIGNED_INT16
                                                                                                       : CL_UNSIGNED_INT32;
    return cl_image_format{redescribedOrder, redescribedType};
}

} // namespace LEO
} // namespace NEO
