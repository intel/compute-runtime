/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/gmm_helper/gmm_format.h"

#include "opencl/source/helpers/surface_formats.h"
#include "opencl/source/mem_obj/image.h"

#include "gtest/gtest.h"

#include <array>
#include <span>

using namespace NEO;

const cl_mem_flags flagsForTests[] = {CL_MEM_READ_ONLY, CL_MEM_WRITE_ONLY, CL_MEM_READ_WRITE};

const std::span<const ClSurfaceFormatInfo> paramsForSnormTests[] = {
    SurfaceFormats::readOnly(),
    SurfaceFormats::writeOnly(),
    SurfaceFormats::readWrite()};

const std::array<ClSurfaceFormatInfo, 6> referenceSnormSurfaceFormats = {{
    // clang-format off
    {{CL_R, CL_SNORM_INT8},     {GmmFormat::r8Snorm,                 GFX3DSTATE_SURFACEFORMAT_R8_SNORM,           0, 1, 1, 1}},
    {{CL_R, CL_SNORM_INT16},    {GmmFormat::r16Snorm,                GFX3DSTATE_SURFACEFORMAT_R16_SNORM,          0, 1, 2, 2}},
    {{CL_RG, CL_SNORM_INT8},    {GmmFormat::r8g8Snorm,               GFX3DSTATE_SURFACEFORMAT_R8G8_SNORM,         0, 2, 1, 2}},
    {{CL_RG, CL_SNORM_INT16},   {GmmFormat::r16g16Snorm,             GFX3DSTATE_SURFACEFORMAT_R16G16_SNORM,       0, 2, 2, 4}},
    {{CL_RGBA, CL_SNORM_INT8},  {GmmFormat::r8g8b8a8Snorm,           GFX3DSTATE_SURFACEFORMAT_R8G8B8A8_SNORM,     0, 4, 1, 4}},
    {{CL_RGBA, CL_SNORM_INT16}, {GmmFormat::r16g16b16a16Snorm,       GFX3DSTATE_SURFACEFORMAT_R16G16B16A16_SNORM, 0, 4, 2, 8}},
    // clang-format on
}};

using SnormSurfaceFormatAccessFlagsTests = ::testing::TestWithParam<uint64_t /*flags*/>;

TEST_P(SnormSurfaceFormatAccessFlagsTests, givenSnormFormatWhenGetSurfaceFormatFromTableIsCalledThenReturnsCorrectFormat) {
    EXPECT_EQ(6u, referenceSnormSurfaceFormats.size());
    cl_mem_flags flags = GetParam();

    for (const auto &snormSurfaceFormat : referenceSnormSurfaceFormats) {
        auto format = Image::getSurfaceFormatFromTable(flags, &snormSurfaceFormat.oclImageFormat);
        EXPECT_NE(nullptr, format);
        EXPECT_TRUE(memcmp(&snormSurfaceFormat, format, sizeof(ClSurfaceFormatInfo)) == 0);
    }
}

using SnormSurfaceFormatTests = ::testing::TestWithParam<std::span<const ClSurfaceFormatInfo>>;

TEST_P(SnormSurfaceFormatTests, givenSnormOclFormatWhenCheckingrReadOnlySurfaceFormatsThenFindExactCount) {
    std::span<const ClSurfaceFormatInfo> formatsTable = GetParam();

    size_t snormFormatsFound = 0;
    for (const auto &format : formatsTable) {
        auto oclFormat = format.oclImageFormat;
        if (CL_SNORM_INT8 == oclFormat.image_channel_data_type || CL_SNORM_INT16 == oclFormat.image_channel_data_type) {
            EXPECT_TRUE(oclFormat.image_channel_order == CL_R || oclFormat.image_channel_order == CL_RG || oclFormat.image_channel_order == CL_RGBA);
            snormFormatsFound++;
        }
    }
    EXPECT_EQ(6u, snormFormatsFound);
}

INSTANTIATE_TEST_SUITE_P(
    ImageSnormTests,
    SnormSurfaceFormatAccessFlagsTests,
    ::testing::ValuesIn(flagsForTests));

INSTANTIATE_TEST_SUITE_P(
    ImageSnormTests,
    SnormSurfaceFormatTests,
    ::testing::ValuesIn(paramsForSnormTests));
