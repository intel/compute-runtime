/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/api/opencl/source/sharings/gl/linux/leo_gl_sharing_linux.h"

#include "shared/source/os_interface/linux/sys_calls.h"

#include "level_zero/api/opencl/source/helpers/leo_gl_helper.h"

namespace NEO {
namespace LEO {

GLSharingFunctionsLinux::GLSharingFunctionsLinux(GLType glhdcType, GLContext glhglrcHandle, GLDisplay glhdcHandle)
    : glHDCType(glhdcType), glHGLRCHandle(glhglrcHandle), glHDCHandle(glhdcHandle) {
    GLSharingFunctionsLinux::initGLFunctions();
}

void GLSharingFunctionsLinux::initGLFunctions() {
    std::unique_ptr<OsLibrary> dynLibrary(OsLibrary::loadFunc({""}));

    GlFunctionHelper glXGetProc(dynLibrary.get(), "glXGetProcAddress");
    if (glXGetProc.ready()) {
        this->glXGLInteropExportObject = glXGetProc["glXGLInteropExportObjectMESA"];
        this->glXGLInteropFlushObjects = glXGetProc["glXGLInteropFlushObjectsMESA"];
    }

    GlFunctionHelper eglGetProc(dynLibrary.get(), "eglGetProcAddress");
    if (eglGetProc.ready()) {
        this->eglGLInteropExportObject = eglGetProc["eglGLInteropExportObjectMESA"];
        this->eglGLInteropFlushObjects = eglGetProc["eglGLInteropFlushObjectsMESA"];
    }

    this->glGetString = (*dynLibrary)["glGetString"];
    this->glGetStringi = (*dynLibrary)["glGetStringi"];
    this->glGetIntegerv = (*dynLibrary)["glGetIntegerv"];
}

bool GLSharingFunctionsLinux::getGlInteropAccess(cl_mem_flags flags, uint32_t &access) {
    switch (flags) {
    case CL_MEM_READ_ONLY:
        access = MESA_GLINTEROP_ACCESS_READ_ONLY;
        return true;
    case CL_MEM_WRITE_ONLY:
        access = MESA_GLINTEROP_ACCESS_WRITE_ONLY;
        return true;
    case CL_MEM_READ_WRITE:
        access = MESA_GLINTEROP_ACCESS_READ_WRITE;
        return true;
    default:
        return false;
    }
}

bool GLSharingFunctionsLinux::flushObjectAndWait(mesa_glinterop_export_in &resource, int &retValue) {
    int fenceFdOut = -1;
    mesa_glinterop_flush_out flushOut = {};
    flushOut.version = 1;
    flushOut.fence_fd = &fenceFdOut;

    /* Call MESA interop */
    retValue = this->flushObjects(1, &resource, &flushOut);
    if ((retValue != MESA_GLINTEROP_SUCCESS) && (flushOut.version == 1)) {
        return false;
    }
    const auto fenceFd = *flushOut.fence_fd;
    /* Wait on the fence fd */
    pollfd fp = {
        .fd = fenceFd,
        .events = POLLIN,
        .revents = 0,
    };
    const auto pollResult = SysCalls::poll(&fp, 1, 1000);
    SysCalls::close(fenceFd);
    return pollResult >= 0;
}

bool GLSharingFunctionsLinux::flushObject(mesa_glinterop_export_in &resource) {
    int retValue = 0;
    return this->flushObjectAndWait(resource, retValue);
}

bool GLSharingFunctionsLinux::flushAndExportObject(mesa_glinterop_export_in &resource, mesa_glinterop_export_out &exportOut, int &retValue) {
    exportOut.version = 2;

    if (!this->flushObjectAndWait(resource, retValue)) {
        return false;
    }
    retValue = this->exportObject(&resource, &exportOut);
    return (retValue == MESA_GLINTEROP_SUCCESS) && (exportOut.version == 2);
}

} // namespace LEO
} // namespace NEO
