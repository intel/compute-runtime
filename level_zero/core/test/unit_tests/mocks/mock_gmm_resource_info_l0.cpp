/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/gmm_helper/gmm_format.h"
#include "shared/source/gmm_helper/gmm_format_helper.h"
#include "shared/test/common/mocks/mock_gmm_resource_info.h"

#include "level_zero/core/source/image/image_formats.h"

#include "gtest/gtest.h"

using namespace ::testing;

namespace NEO {

void MockGmmResourceInfo::setSurfaceFormat() {
    auto iterateL0Formats = [&](const std::array<L0::ImageFormats::FormatTypes, L0::ImageFormats::maxLayoutCount> &formats) {
        if (!surfaceFormatInfo) {
            for (auto &formatArray : formats) {
                for (auto &format : formatArray) {
                    if (mockResourceCreateParams.Format == toGmmResourceFormat(format.gmmSurfaceFormat)) {
                        surfaceFormatInfo = &format;
                        ASSERT_NE(nullptr, surfaceFormatInfo);
                        return;
                    }
                }
            }
        }
    };

    iterateL0Formats(L0::ImageFormats::formats);

    if (!surfaceFormatInfo && mockResourceCreateParams.Format == toGmmResourceFormat(L0::ImageFormats::srgbFormatRGBA8.gmmSurfaceFormat)) {
        surfaceFormatInfo = &L0::ImageFormats::srgbFormatRGBA8;
    }

    if (!surfaceFormatInfo && mockResourceCreateParams.Format == toGmmResourceFormat(L0::ImageFormats::depthStencilFormatD24S8.gmmSurfaceFormat)) {
        surfaceFormatInfo = &L0::ImageFormats::depthStencilFormatD24S8;
    }

    if (!surfaceFormatInfo && mockResourceCreateParams.Format == toGmmResourceFormat(L0::ImageFormats::depthStencilFormatD32FS8.gmmSurfaceFormat)) {
        surfaceFormatInfo = &L0::ImageFormats::depthStencilFormatD32FS8;
    }

    if (mockResourceCreateParams.Format == GMM_FORMAT_GENERIC_8BIT) {
        static const NEO::SurfaceFormatInfo surfaceFormatGMM8BIT = {GmmFormat::generic8bit, GFX3DSTATE_SURFACEFORMAT_R8_UNORM, 0, 1, 1, 1};
        surfaceFormatInfo = &surfaceFormatGMM8BIT;
    }

    ASSERT_NE(nullptr, surfaceFormatInfo);
}
} // namespace NEO
