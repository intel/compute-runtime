/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/source/os_interface/gl_wrapper.h"

#include "level_zero/api/opencl/source/sharings/gl/leo_gl_sharing.h"
#include "level_zero/api/opencl/source/sharings/gl/linux/include/leo_gl_types.h"

#include "CL/cl_gl.h"
#include "third_party/opengl_headers/GL/mesa_glinterop.h"

#include <EGL/eglext.h>

using GLXDisplay = struct _XDisplay *;
using GLXContext = struct __GLXcontextRec *;

namespace NEO {
namespace LEO {

class GLSharingFunctionsLinux : public GLSharingFunctions {
  public:
    GLSharingFunctionsLinux() = default;
    GLSharingFunctionsLinux(GLType glhdcType, GLContext glhglrcHandle, GLDisplay glhdcHandle);

    void initGLFunctions() override;

    // Gl functions
    static bool getGlInteropAccess(cl_mem_flags flags, uint32_t &access);

    bool flushObject(mesa_glinterop_export_in &resource);
    bool flushAndExportObject(mesa_glinterop_export_in &resource, mesa_glinterop_export_out &exportOut, int &retValue);

  protected:
    int exportObject(mesa_glinterop_export_in *in, mesa_glinterop_export_out *out) {
        switch (this->glHDCType) {
        case CL_GLX_DISPLAY_KHR:
            return this->glXGLInteropExportObject(
                reinterpret_cast<GLXDisplay>(this->glHDCHandle),
                reinterpret_cast<GLXContext>(this->glHGLRCHandle),
                in, out);
        case CL_EGL_DISPLAY_KHR:
            return this->eglGLInteropExportObject(
                reinterpret_cast<EGLDisplay>(this->glHDCHandle),
                reinterpret_cast<EGLContext>(this->glHGLRCHandle),
                in, out);
        default:
            return -ENOTSUP;
        }
    }
    int flushObjects(unsigned count, mesa_glinterop_export_in *resources, mesa_glinterop_flush_out *out) {
        switch (this->glHDCType) {
        case CL_GLX_DISPLAY_KHR:
            return this->glXGLInteropFlushObjects(
                reinterpret_cast<GLXDisplay>(this->glHDCHandle),
                reinterpret_cast<GLXContext>(this->glHGLRCHandle),
                count, resources, out);
        case CL_EGL_DISPLAY_KHR:
            return this->eglGLInteropFlushObjects(
                reinterpret_cast<EGLDisplay>(this->glHDCHandle),
                reinterpret_cast<EGLContext>(this->glHGLRCHandle),
                count, resources, out);
        default:
            return -ENOTSUP;
        }
    }
    bool flushObjectAndWait(mesa_glinterop_export_in &resource, int &retValue);

    // Handles
    GLType glHDCType = 0;
    GLContext glHGLRCHandle = 0;
    GLDisplay glHDCHandle = 0;

    // GL functions
    PFNMESAGLINTEROPGLXEXPORTOBJECTPROC glXGLInteropExportObject = nullptr;
    PFNMESAGLINTEROPGLXFLUSHOBJECTSPROC glXGLInteropFlushObjects = nullptr;
    PFNMESAGLINTEROPEGLEXPORTOBJECTPROC eglGLInteropExportObject = nullptr;
    PFNMESAGLINTEROPEGLFLUSHOBJECTSPROC eglGLInteropFlushObjects = nullptr;
};

} // namespace LEO
} // namespace NEO
