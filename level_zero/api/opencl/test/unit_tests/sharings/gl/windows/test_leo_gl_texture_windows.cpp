/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/test_macros/test.h"

#include "level_zero/api/opencl/source/sharings/gl/leo_gl_texture.h"
#include "level_zero/api/opencl/test/unit_tests/sharings/gl/windows/gl_sharing_windows_fixture.h"

#include "CL/cl.h"
#include "CL/cl_gl.h"

namespace NEO {
namespace LEO {
namespace ult {

using LeoGlTextureWindowsTest = LeoGlTextureWindowsFixture;

TEST(LeoGlTextureObjectTypeWindowsTest, givenGlTextureBufferTargetWhenGettingClObjectTypesThenImage1dBufferAndTextureBufferAreReturned) {
    EXPECT_EQ(static_cast<cl_mem_object_type>(CL_MEM_OBJECT_IMAGE1D_BUFFER), GlTexture::getClMemObjectType(GL_TEXTURE_BUFFER));
    EXPECT_EQ(static_cast<cl_gl_object_type>(CL_GL_OBJECT_TEXTURE_BUFFER), GlTexture::getClGlObjectType(GL_TEXTURE_BUFFER));
}

TEST_F(LeoGlTextureWindowsTest, givenGlTextureBufferWhenCreatingSharedGlTextureThenBufferImageWithWidthInBytesIsRequested) {
    cl_int retCode = CL_SUCCESS;
    auto image = GlTexture::createSharedGlTexture(leoContext.get(), CL_MEM_READ_WRITE, GL_TEXTURE_BUFFER, 0, 1u, &retCode);
    EXPECT_EQ(nullptr, image);
    EXPECT_EQ(CL_INVALID_GL_OBJECT, retCode);

    ASSERT_EQ(1u, capturingContext->capturedImageDescs.size());
    const auto &imageDesc = capturingContext->capturedImageDescs[0];
    constexpr uint64_t rgba8TexelSize = 4u;
    EXPECT_EQ(ZE_IMAGE_TYPE_BUFFER, imageDesc.type);
    EXPECT_EQ(StubGlTextureSharingFunctionsWindows::textureBufferWidth * rgba8TexelSize, imageDesc.width);
    EXPECT_EQ(1u, imageDesc.height);
    EXPECT_EQ(1u, imageDesc.depth);
    EXPECT_EQ(0u, imageDesc.arraylevels);
    EXPECT_EQ(ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8, imageDesc.format.layout);
}

TEST_F(LeoGlTextureWindowsTest, givenGlTextureBufferWithUnknownFormatWhenCreatingSharedGlTextureThenInvalidGlObjectIsReturnedAndNoImageIsRequested) {
    VariableBackup<GLint> glInternalFormatBackup(&StubGlTextureSharingFunctionsWindows::glInternalFormat, 0);
    cl_int retCode = CL_SUCCESS;
    auto image = GlTexture::createSharedGlTexture(leoContext.get(), CL_MEM_READ_WRITE, GL_TEXTURE_BUFFER, 0, 1u, &retCode);
    EXPECT_EQ(nullptr, image);
    EXPECT_EQ(CL_INVALID_GL_OBJECT, retCode);
    EXPECT_EQ(0u, capturingContext->capturedImageDescs.size());
}

TEST_F(LeoGlTextureWindowsTest, givenGlTexture2dWithFormatUnsupportedForFlagsWhenCreatingSharedGlTextureThenInvalidGlObjectIsReturnedAndNoImageIsRequested) {
    VariableBackup<GLint> glInternalFormatBackup(&StubGlTextureSharingFunctionsWindows::glInternalFormat, GL_SRGB8_ALPHA8);
    cl_int retCode = CL_SUCCESS;
    auto image = GlTexture::createSharedGlTexture(leoContext.get(), CL_MEM_READ_WRITE, GL_TEXTURE_2D, 0, 1u, &retCode);
    EXPECT_EQ(nullptr, image);
    EXPECT_EQ(CL_INVALID_GL_OBJECT, retCode);
    EXPECT_EQ(0u, capturingContext->capturedImageDescs.size());
}

} // namespace ult
} // namespace LEO
} // namespace NEO
