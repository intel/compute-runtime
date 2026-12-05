/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/api/opencl/source/sharings/gl/windows/leo_gl_sharing_windows.h"

#include "level_zero/api/opencl/extensions/public/cl_gl_private_intel.h"
#include "level_zero/api/opencl/source/event/leo_event.h"
#include "level_zero/api/opencl/source/helpers/leo_gl_helper.h"
#include "level_zero/api/opencl/source/sharings/gl/leo_gl_arb_sync_event.h"

namespace Os {
extern const char *openglDllName;
}

namespace NEO {
namespace LEO {

GLSharingFunctionsWindows::GLSharingFunctionsWindows(GLContext glhglrcHandle, GLDisplay glhdcHandle)
    : glHGLRCHandle(glhglrcHandle), glHDCHandle(glhdcHandle) {
    GLSharingFunctionsWindows::initGLFunctions();
    updateOpenGLContext();
    createBackupContext();
}

GLSharingFunctionsWindows::~GLSharingFunctionsWindows() {
    if (this->pfnWglDeleteContext) {
        this->pfnWglDeleteContext(this->glHGLRCHandleBkpCtx);
    }
}

bool GLSharingFunctionsWindows::isGlSharingEnabled() {
    static bool oglLibAvailable = std::unique_ptr<OsLibrary>(OsLibrary::loadFunc({Os::openglDllName})).get() != nullptr;
    return oglLibAvailable;
}

void GLSharingFunctionsWindows::createBackupContext() {
    if (this->pfnWglCreateContext) {
        this->glHGLRCHandleBkpCtx = this->pfnWglCreateContext(this->glHDCHandle);
        this->pfnWglShareLists(this->glHGLRCHandle, this->glHGLRCHandleBkpCtx);
    }
}

void GLSharingFunctionsWindows::updateOpenGLContext() {
    if (!this->glSetSharedOCLContextState) {
        return;
    }
    CL_GL_CONTEXT_INFO ctxInfo = {};
    if (this->glSetSharedOCLContextState(this->glHDCHandle, this->glHGLRCHandle, CL_TRUE, &ctxInfo) == GL_FALSE) {
        return;
    }
    this->glContextHandle = ctxInfo.ContextHandle;
    this->glDeviceHandle = ctxInfo.DeviceHandle;
}

GlArbSyncEvent *GLSharingFunctionsWindows::getOrCreateGlArbSyncEvent(Event &baseEvent) {
    if (auto arbSyncEvent = baseEvent.getGlArbSyncEvent()) {
        return arbSyncEvent;
    }

    return GlArbSyncEvent::create(baseEvent);
}

void GLSharingFunctionsWindows::initGLFunctions() {
    glLibrary.reset(OsLibrary::loadFunc({Os::openglDllName}));

    if (glLibrary->isLoaded()) {
        GlFunctionHelper wglLibrary(glLibrary.get(), "wglGetProcAddress");
        glGetCurrentContext = (*glLibrary)["wglGetCurrentContext"];
        glGetCurrentDisplay = (*glLibrary)["wglGetCurrentDC"];
        glGetString = (*glLibrary)["glGetString"];
        glGetIntegerv = (*glLibrary)["glGetIntegerv"];
        pfnWglCreateContext = (*glLibrary)["wglCreateContext"];
        pfnWglDeleteContext = (*glLibrary)["wglDeleteContext"];
        pfnWglShareLists = (*glLibrary)["wglShareLists"];
        wglMakeCurrent = (*glLibrary)["wglMakeCurrent"];

        glSetSharedOCLContextState = wglLibrary["wglSetSharedOCLContextStateINTEL"];
        glAcquireSharedBuffer = wglLibrary["wglAcquireSharedBufferINTEL"];
        glReleaseSharedBuffer = wglLibrary["wglReleaseSharedBufferINTEL"];
        glAcquireSharedRenderBuffer = wglLibrary["wglAcquireSharedRenderBufferINTEL"];
        glReleaseSharedRenderBuffer = wglLibrary["wglReleaseSharedRenderBufferINTEL"];
        glAcquireSharedTexture = wglLibrary["wglAcquireSharedTextureINTEL"];
        glReleaseSharedTexture = wglLibrary["wglReleaseSharedTextureINTEL"];
        glRetainSync = wglLibrary["wglRetainSyncINTEL"];
        glReleaseSync = wglLibrary["wglReleaseSyncINTEL"];
        glGetSynciv = wglLibrary["wglGetSyncivINTEL"];
        glGetStringi = wglLibrary["glGetStringi"];
        glGetLuid = wglLibrary["wglGetLuidINTEL"];
    }
    this->pfnGlArbSyncObjectCleanup = cleanupArbSyncObject;
    this->pfnGlArbSyncObjectSetup = setupArbSyncObject;
    this->pfnGlArbSyncObjectSignal = signalArbSyncObject;
    this->pfnGlArbSyncObjectWaitServer = serverWaitForArbSyncObject;
}

LUID GLSharingFunctionsWindows::getAdapterLuid(GLContext glhglrcHandle) const {
    if (this->glGetLuid) {
        return this->glGetLuid(glhglrcHandle);
    }
    return {};
}

} // namespace LEO
} // namespace NEO
