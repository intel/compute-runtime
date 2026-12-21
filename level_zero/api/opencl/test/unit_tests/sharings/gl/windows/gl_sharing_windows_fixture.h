/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/source/os_interface/windows/windows_wrapper.h"

#include "level_zero/api/opencl/extensions/public/cl_gl_private_intel.h"
#include "level_zero/api/opencl/source/sharings/gl/windows/leo_gl_sharing_windows.h"
#include "level_zero/api/opencl/test/common/fixtures/leo_context_fixture.h"

#include "CL/cl_gl.h"

namespace NEO {
namespace LEO {
namespace ult {

struct StubGlTextureSharingFunctionsWindows : public GLSharingFunctionsWindows {
    StubGlTextureSharingFunctionsWindows() {
        glAcquireSharedTexture = &acquireSharedTextureStub;
    }

    static GLboolean OSAPI acquireSharedTextureStub(GLDisplay, GLContext, GLContext, GLvoid *pResourceInfo) {
        auto resourceInfo = static_cast<CL_GL_RESOURCE_INFO *>(pResourceInfo);
        resourceInfo->globalShareHandle = 0x400;
        resourceInfo->glInternalFormat = glInternalFormat;
        resourceInfo->textureBufferWidth = textureBufferWidth;
        resourceInfo->pGmmResInfo = pGmmResInfo;
        resourceInfo->pGmmResInfoMCS = pGmmResInfoMCS;
        return GL_TRUE;
    }

    static constexpr GLint textureBufferWidth = 10;
    inline static GLint glInternalFormat = GL_RGBA8;
    inline static GMM_RESOURCE_INFO *pGmmResInfo = nullptr;
    inline static GMM_RESOURCE_INFO *pGmmResInfoMCS = nullptr;
};

struct LeoGlTextureWindowsFixture : public LeoContextFixture<ImageDescCapturingContext> {
    void SetUp() override {
        LeoContextFixture<ImageDescCapturingContext>::SetUp();
        this->leoContext->registerSharing(new StubGlTextureSharingFunctionsWindows());
    }
};

} // namespace ult
} // namespace LEO
} // namespace NEO
