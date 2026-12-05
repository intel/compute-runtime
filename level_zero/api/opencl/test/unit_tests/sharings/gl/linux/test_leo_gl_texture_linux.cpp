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
        return GlTexture::createSharedGlTexture(leoContext.get(), CL_MEM_READ_WRITE, GL_TEXTURE_2D, 0, 1u, &retCode);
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

} // namespace ult
} // namespace LEO
} // namespace NEO
