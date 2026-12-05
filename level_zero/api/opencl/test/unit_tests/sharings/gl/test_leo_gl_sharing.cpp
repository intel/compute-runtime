/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/common/test_macros/test.h"

#include "level_zero/api/opencl/source/sharings/gl/leo_gl_sharing.h"

#include <array>

namespace NEO {
namespace LEO {
namespace ult {

TEST(LeoGlSharingFunctionsTest, givenZeroEntriesAndNonNullFormatsWhenGettingSupportedGlFormatsThenNoFormatIsWrittenAndCountIsReported) {
    constexpr cl_GLenum sentinel = 0xFFFFFFFFu;
    std::array<cl_GLenum, 1> formats = {sentinel};
    uint32_t numImageFormats = 0u;

    EXPECT_EQ(CL_SUCCESS, GLSharingFunctions::getSupportedFormats(CL_MEM_READ_WRITE, CL_MEM_OBJECT_IMAGE2D, 0u, formats.data(), &numImageFormats));
    EXPECT_EQ(sentinel, formats[0]);
    EXPECT_EQ(GlSharing::glToCLFormats.size(), numImageFormats);
}

TEST(LeoGlSharingFunctionsTest, givenFewerEntriesThanFormatsWhenGettingSupportedGlFormatsThenOnlyRequestedEntriesAreWritten) {
    constexpr cl_GLenum sentinel = 0xFFFFFFFFu;
    std::array<cl_GLenum, 2> formats = {sentinel, sentinel};
    uint32_t numImageFormats = 0u;

    EXPECT_EQ(CL_SUCCESS, GLSharingFunctions::getSupportedFormats(CL_MEM_READ_WRITE, CL_MEM_OBJECT_IMAGE2D, 1u, formats.data(), &numImageFormats));
    EXPECT_TRUE(GlSharing::glToCLFormats.contains(formats[0]));
    EXPECT_EQ(sentinel, formats[1]);
    EXPECT_EQ(GlSharing::glToCLFormats.size(), numImageFormats);
}

} // namespace ult
} // namespace LEO
} // namespace NEO
