/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/test_macros/test.h"

#include "level_zero/api/opencl/source/sharings/gl/leo_gl_texture.h"
#include "level_zero/api/opencl/test/common/fixtures/capturing_context.h"
#include "level_zero/api/opencl/test/unit_tests/sharings/gl/linux/gl_sharing_linux_fixture.h"

#include "CL/cl.h"
#include "drm_fourcc.h"

namespace NEO {
namespace LEO {
namespace ult {

struct LeoGlTextureLinuxTest : public LeoGlSharingLinuxFixture<ImageDescCapturingContext> {
    Image *createSharedGlTexture() {
        return createSharedGlTexture(GL_TEXTURE_2D);
    }

    Image *createSharedGlTexture(cl_GLenum target) {
        return GlTexture::createSharedGlTexture(leoContext.get(), CL_MEM_READ_WRITE, target, 0, 1u, &retCode);
    }

    cl_int retCode = CL_SUCCESS;
};

TEST_F(LeoGlTextureLinuxTest, givenExportedTextureWithUnsupportedFormatWhenCreatingSharedGlTextureThenExportedFdIsClosedAndInvalidGlObjectIsReturned) {
    VariableBackup<unsigned> internalFormatBackup(&StubGlSharingFunctionsLinux::internalFormat, 0u);

    EXPECT_EQ(nullptr, createSharedGlTexture());

    EXPECT_EQ(CL_INVALID_GL_OBJECT, retCode);
    EXPECT_EQ(0u, capturingContext->capturedImageDescs.size());
    EXPECT_EQ(StubGlSharingFunctionsLinux::fenceAndExportedFdCloseCount, SysCalls::closeFuncCalled);
    EXPECT_EQ(StubGlSharingFunctionsLinux::exportedFd, SysCalls::closeFuncArgPassed);
}

TEST_F(LeoGlTextureLinuxTest, givenExportedTextureWithUnsupportedModifierWhenCreatingSharedGlTextureThenExportedFdIsClosedAndInvalidGlObjectIsReturned) {
    VariableBackup<uint64_t> modifierBackup(&StubGlSharingFunctionsLinux::modifier, DRM_FORMAT_MOD_INVALID);

    EXPECT_EQ(nullptr, createSharedGlTexture());

    EXPECT_EQ(CL_INVALID_GL_OBJECT, retCode);
    EXPECT_EQ(0u, capturingContext->capturedImageDescs.size());
    EXPECT_EQ(StubGlSharingFunctionsLinux::fenceAndExportedFdCloseCount, SysCalls::closeFuncCalled);
    EXPECT_EQ(StubGlSharingFunctionsLinux::exportedFd, SysCalls::closeFuncArgPassed);
}

TEST_F(LeoGlTextureLinuxTest, givenImageImportFailsWhenCreatingSharedGlTextureThenExportedFdIsClosedAndErrorIsReturned) {
    EXPECT_EQ(nullptr, createSharedGlTexture());

    EXPECT_NE(CL_SUCCESS, retCode);
    EXPECT_EQ(1u, capturingContext->capturedImageDescs.size());
    EXPECT_EQ(StubGlSharingFunctionsLinux::fenceAndExportedFdCloseCount, SysCalls::closeFuncCalled);
    EXPECT_EQ(StubGlSharingFunctionsLinux::exportedFd, SysCalls::closeFuncArgPassed);
}

TEST_F(LeoGlTextureLinuxTest, given2DTextureWhenCreatingSharedGlTextureThenNoCubeFaceAndNoSlicePitchArePassed) {
    EXPECT_EQ(nullptr, createSharedGlTexture(GL_TEXTURE_2D));

    ASSERT_EQ(1u, capturingContext->capturedGlTextureExtDescs.size());
    EXPECT_EQ(static_cast<uint32_t>(gmmNoCubeMap), capturingContext->capturedGlTextureExtDescs[0].cubeFaceIndex);
    ASSERT_EQ(1u, capturingContext->capturedTilingDescs.size());
    EXPECT_EQ(0u, capturingContext->capturedTilingDescs[0].slicePitch);
}

TEST_F(LeoGlTextureLinuxTest, givenCubeMapFaceTargetWhenCreatingSharedGlTextureThenCubeFaceIndexIsPassed) {
    EXPECT_EQ(nullptr, createSharedGlTexture(GL_TEXTURE_CUBE_MAP_NEGATIVE_Y));

    ASSERT_EQ(1u, capturingContext->capturedImageDescs.size());
    EXPECT_EQ(ZE_IMAGE_TYPE_2D, capturingContext->capturedImageDescs[0].type);
    ASSERT_EQ(1u, capturingContext->capturedGlTextureExtDescs.size());
    EXPECT_EQ(static_cast<uint32_t>(gmmCubeFaceNegY), capturingContext->capturedGlTextureExtDescs[0].cubeFaceIndex);
}

TEST_F(LeoGlTextureLinuxTest, given1DArrayTextureWhenCreatingSharedGlTextureThenLayersAreRowsAndSlicePitchIsExportedStride) {
    EXPECT_EQ(nullptr, createSharedGlTexture(GL_TEXTURE_1D_ARRAY));

    ASSERT_EQ(1u, capturingContext->capturedImageDescs.size());
    EXPECT_EQ(ZE_IMAGE_TYPE_1DARRAY, capturingContext->capturedImageDescs[0].type);
    EXPECT_EQ(StubGlSharingFunctionsLinux::textureSize, capturingContext->capturedImageDescs[0].arraylevels);
    ASSERT_EQ(1u, capturingContext->capturedTilingDescs.size());
    const uint64_t exportedStride = StubGlSharingFunctionsLinux::textureSize * StubGlSharingFunctionsLinux::rgba8TexelSize;
    EXPECT_EQ(exportedStride, capturingContext->capturedTilingDescs[0].rowPitch);
    EXPECT_EQ(exportedStride, capturingContext->capturedTilingDescs[0].slicePitch);
}

TEST_F(LeoGlTextureLinuxTest, givenTextureBufferWhenCreatingSharedGlTextureThenWidthIsBufferSizeRoundedDownToTexelsAndBufferOffsetIsPassed) {
    constexpr uint64_t rgba32fTexelSize = 16u;
    VariableBackup<unsigned> internalFormatBackup(&StubGlSharingFunctionsLinux::internalFormat, GL_RGBA32F);
    VariableBackup<ptrdiff_t> bufferSizeBackup(&StubGlSharingFunctionsLinux::bufferSize, 1000);
    VariableBackup<ptrdiff_t> bufferOffsetBackup(&StubGlSharingFunctionsLinux::bufferOffset, 256);

    EXPECT_EQ(nullptr, createSharedGlTexture(GL_TEXTURE_BUFFER));

    ASSERT_EQ(1u, capturingContext->capturedImageDescs.size());
    EXPECT_EQ(ZE_IMAGE_TYPE_BUFFER, capturingContext->capturedImageDescs[0].type);
    EXPECT_EQ((1000u / rgba32fTexelSize) * rgba32fTexelSize, capturingContext->capturedImageDescs[0].width);
    ASSERT_EQ(1u, capturingContext->capturedGlTextureExtDescs.size());
    EXPECT_EQ(static_cast<uint64_t>(StubGlSharingFunctionsLinux::bufferOffset), capturingContext->capturedGlTextureExtDescs[0].textureBufferOffset);
}

TEST_F(LeoGlTextureLinuxTest, givenTextureBufferWithFormatUnsupportedForAccessFlagsWhenCreatingSharedGlTextureThenExportedFdIsClosedAndInvalidGlObjectIsReturned) {
    VariableBackup<unsigned> internalFormatBackup(&StubGlSharingFunctionsLinux::internalFormat, GL_SRGB8_ALPHA8);

    EXPECT_EQ(nullptr, createSharedGlTexture(GL_TEXTURE_BUFFER));

    EXPECT_EQ(CL_INVALID_GL_OBJECT, retCode);
    EXPECT_EQ(0u, capturingContext->capturedImageDescs.size());
    EXPECT_EQ(StubGlSharingFunctionsLinux::fenceAndExportedFdCloseCount, SysCalls::closeFuncCalled);
    EXPECT_EQ(StubGlSharingFunctionsLinux::exportedFd, SysCalls::closeFuncArgPassed);
}

} // namespace ult
} // namespace LEO
} // namespace NEO
