/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/os_interface/linux/sys_calls_linux_ult.h"

#include "level_zero/api/opencl/source/sharings/gl/linux/leo_gl_sharing_linux.h"
#include "level_zero/api/opencl/test/common/fixtures/leo_context_fixture.h"

#include "CL/cl_gl.h"
#include "drm_fourcc.h"

namespace NEO {
namespace LEO {
namespace ult {

struct StubGlSharingFunctionsLinux : public GLSharingFunctionsLinux {
    StubGlSharingFunctionsLinux() {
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
        out->buf_size = bufferSize;
        out->buf_offset = bufferOffset;
        out->width = textureSize;
        out->height = textureSize;
        out->depth = 1;
        out->stride = textureSize * rgba8TexelSize;
        out->modifier = modifier;
        return MESA_GLINTEROP_SUCCESS;
    }

    static constexpr int fenceFd = 20;
    static constexpr uint32_t fenceCloseCount = 1;
    static constexpr uint32_t fenceAndExportedFdCloseCount = 2;
    static constexpr uint32_t textureSize = 4;
    static constexpr uint32_t rgba8TexelSize = 4;
    inline static ptrdiff_t bufferSize = 4096;
    inline static ptrdiff_t bufferOffset = 0;
    inline static int exportedFd = 21;
    inline static unsigned internalFormat = GL_RGBA8;
    inline static uint64_t modifier = DRM_FORMAT_MOD_LINEAR;
};

template <typename CapturingContextT>
struct LeoGlSharingLinuxFixture : public LeoContextFixture<CapturingContextT> {
    void SetUp() override {
        LeoContextFixture<CapturingContextT>::SetUp();
        this->leoContext->registerSharing(new StubGlSharingFunctionsLinux());
        SysCalls::closeFuncCalled = 0u;
    }

    VariableBackup<uint32_t> closeFuncCalledBackup{&SysCalls::closeFuncCalled, 0u};
    VariableBackup<int> closeFuncArgPassedBackup{&SysCalls::closeFuncArgPassed, 0};
};

} // namespace ult
} // namespace LEO
} // namespace NEO
