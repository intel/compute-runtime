/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/gmm_helper/gmm_format.h"
#include "shared/source/gmm_helper/gmm_format_helper.h"
#include "shared/test/common/mocks/mock_gmm_resource_info.h"

#include "opencl/source/helpers/surface_formats.h"

#include "gtest/gtest.h"

#include <span>

namespace NEO {

void MockGmmResourceInfo::setSurfaceFormat() {
    auto iterate = [&](std::span<const ClSurfaceFormatInfo> formats) {
        if (!surfaceFormatInfo) {
            for (auto &format : formats) {
                if (mockResourceCreateParams.Format == toGmmResourceFormat(format.surfaceFormat.gmmSurfaceFormat)) {
                    surfaceFormatInfo = &format.surfaceFormat;
                    break;
                }
            }
        }
    };

    if (mockResourceCreateParams.Format == GMM_RESOURCE_FORMAT::GMM_FORMAT_P010 || mockResourceCreateParams.Format == GMM_RESOURCE_FORMAT::GMM_FORMAT_P016) {
        tempSurface.gmmSurfaceFormat = mockResourceCreateParams.Format == GMM_RESOURCE_FORMAT::GMM_FORMAT_P010 ? GmmFormat::p010 : GmmFormat::p016;
        tempSurface.numChannels = 1;
        tempSurface.imageElementSizeInBytes = 16;
        tempSurface.perChannelSizeInBytes = 16;

        surfaceFormatInfo = &tempSurface;
    }

    if (mockResourceCreateParams.Format == GMM_RESOURCE_FORMAT::GMM_FORMAT_RGBP) {
        tempSurface.gmmSurfaceFormat = GmmFormat::rgbp;
        tempSurface.numChannels = 1;
        tempSurface.imageElementSizeInBytes = 8;
        tempSurface.perChannelSizeInBytes = 8;

        surfaceFormatInfo = &tempSurface;
    }

    iterate(SurfaceFormats::readOnly());
    iterate(SurfaceFormats::writeOnly());
    iterate(SurfaceFormats::readWrite());

    iterate(SurfaceFormats::packedYuv());
    iterate(SurfaceFormats::planarYuv());
    iterate(SurfaceFormats::packed());

    iterate(SurfaceFormats::readOnlyDepth());
    iterate(SurfaceFormats::readWriteDepth());

    ASSERT_NE(nullptr, surfaceFormatInfo);
}
} // namespace NEO
