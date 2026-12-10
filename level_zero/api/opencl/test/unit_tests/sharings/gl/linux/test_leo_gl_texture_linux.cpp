/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/os_interface/linux/sys_calls_linux_ult.h"
#include "shared/test/common/test_macros/test.h"

#include "level_zero/api/opencl/source/sharings/gl/leo_gl_texture.h"
#include "level_zero/api/opencl/source/sharings/gl/linux/leo_gl_sharing_linux.h"
#include "level_zero/api/opencl/test/common/fixtures/capturing_context.h"
#include "level_zero/api/opencl/test/common/fixtures/leo_context_fixture.h"

#include "CL/cl.h"
#include "CL/cl_gl.h"
#include "drm_fourcc.h"

namespace NEO {
namespace LEO {
namespace ult {

struct StubGlTextureSharingFunctionsLinux : public GLSharingFunctionsLinux {
    StubGlTextureSharingFunctionsLinux() {
        this->glHDCType = CL_EGL_DISPLAY_KHR;
        this->eglGLInteropFlushObjects = &flushObjectsStub;
        this->eglGLInteropExportObject = &exportObjectStub;
    }

    static int flushObjectsStub(EGLDisplay, EGLContext, unsigned, mesa_glinterop_export_in *, mesa_glinterop_flush_out *out) {
        *out->fence_fd = fenceFd;
        return MESA_GLINTEROP_SUCCESS;
    }

    static int exportObjectStub(EGLDisplay, EGLContext, mesa_glinterop_export_in *, mesa_glinterop_export_out *out) {
        out->dmabuf_fd = exportedFd;
        out->internal_format = internalFormat;
        out->width = textureSize;
        out->height = textureSize;
        out->depth = 1;
        out->stride = textureSize * rgba8TexelSize;
        out->modifier = modifier;
        return MESA_GLINTEROP_SUCCESS;
    }

    static constexpr int fenceFd = 20;
    static constexpr int exportedFd = 21;
    static constexpr uint32_t fenceAndExportedFdCloseCount = 2;
    static constexpr uint32_t textureSize = 4;
    static constexpr uint32_t rgba8TexelSize = 4;
    inline static unsigned internalFormat = GL_RGBA8;
    inline static uint64_t modifier = DRM_FORMAT_MOD_LINEAR;
};

struct LeoGlTextureLinuxTest : public LeoContextFixture<ImageDescCapturingContext> {
    void SetUp() override {
        LeoContextFixture<ImageDescCapturingContext>::SetUp();
        leoContext->registerSharing(new StubGlTextureSharingFunctionsLinux());
        SysCalls::closeFuncCalled = 0u;
    }

    Image *createSharedGlTexture() {
        return GlTexture::createSharedGlTexture(leoContext.get(), CL_MEM_READ_WRITE, GL_TEXTURE_2D, 0, 1u, &retCode);
    }

    VariableBackup<uint32_t> closeFuncCalledBackup{&SysCalls::closeFuncCalled, 0u};
    VariableBackup<int> closeFuncArgPassedBackup{&SysCalls::closeFuncArgPassed, 0};
    cl_int retCode = CL_SUCCESS;
};

TEST_F(LeoGlTextureLinuxTest, givenExportedTextureWithUnsupportedFormatWhenCreatingSharedGlTextureThenExportedFdIsClosedAndInvalidGlObjectIsReturned) {
    VariableBackup<unsigned> internalFormatBackup(&StubGlTextureSharingFunctionsLinux::internalFormat, 0u);

    EXPECT_EQ(nullptr, createSharedGlTexture());

    EXPECT_EQ(CL_INVALID_GL_OBJECT, retCode);
    EXPECT_EQ(0u, capturingContext->capturedImageDescs.size());
    EXPECT_EQ(StubGlTextureSharingFunctionsLinux::fenceAndExportedFdCloseCount, SysCalls::closeFuncCalled);
    EXPECT_EQ(StubGlTextureSharingFunctionsLinux::exportedFd, SysCalls::closeFuncArgPassed);
}

TEST_F(LeoGlTextureLinuxTest, givenExportedTextureWithUnsupportedModifierWhenCreatingSharedGlTextureThenExportedFdIsClosedAndInvalidGlObjectIsReturned) {
    VariableBackup<uint64_t> modifierBackup(&StubGlTextureSharingFunctionsLinux::modifier, DRM_FORMAT_MOD_INVALID);

    EXPECT_EQ(nullptr, createSharedGlTexture());

    EXPECT_EQ(CL_INVALID_GL_OBJECT, retCode);
    EXPECT_EQ(0u, capturingContext->capturedImageDescs.size());
    EXPECT_EQ(StubGlTextureSharingFunctionsLinux::fenceAndExportedFdCloseCount, SysCalls::closeFuncCalled);
    EXPECT_EQ(StubGlTextureSharingFunctionsLinux::exportedFd, SysCalls::closeFuncArgPassed);
}

TEST_F(LeoGlTextureLinuxTest, givenImageImportFailsWhenCreatingSharedGlTextureThenExportedFdIsClosedAndErrorIsReturned) {
    EXPECT_EQ(nullptr, createSharedGlTexture());

    EXPECT_NE(CL_SUCCESS, retCode);
    EXPECT_EQ(1u, capturingContext->capturedImageDescs.size());
    EXPECT_EQ(StubGlTextureSharingFunctionsLinux::fenceAndExportedFdCloseCount, SysCalls::closeFuncCalled);
    EXPECT_EQ(StubGlTextureSharingFunctionsLinux::exportedFd, SysCalls::closeFuncArgPassed);
}

} // namespace ult
} // namespace LEO
} // namespace NEO
