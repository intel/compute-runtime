/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "level_zero/api/opencl/source/sharings/gl/leo_gl_arb_sync_event.h"
#include "level_zero/api/opencl/source/sharings/gl/leo_gl_sharing.h"

namespace NEO {
namespace LEO {

// OpenGL API names
using PFNOGLSetSharedOCLContextStateINTEL = GLboolean(OSAPI *)(GLDisplay hdcHandle, GLContext contextHandle, GLboolean state, GLvoid *pContextInfo);
using PFNOGLAcquireSharedBufferINTEL = GLboolean(OSAPI *)(GLDisplay hdcHandle, GLContext contextHandle, GLContext backupContextHandle, GLvoid *pBufferInfo);
using PFNOGLAcquireSharedRenderBufferINTEL = GLboolean(OSAPI *)(GLDisplay hdcHandle, GLContext contextHandle, GLContext backupContextHandle, GLvoid *pResourceInfo);
using PFNOGLAcquireSharedTextureINTEL = GLboolean(OSAPI *)(GLDisplay hdcHandle, GLContext contextHandle, GLContext backupContextHandle, GLvoid *pResourceInfo);
using PFNOGLReleaseSharedBufferINTEL = GLboolean(OSAPI *)(GLDisplay hdcHandle, GLContext contextHandle, GLContext backupContextHandle, GLvoid *pBufferInfo);
using PFNOGLReleaseSharedRenderBufferINTEL = GLboolean(OSAPI *)(GLDisplay hdcHandle, GLContext contextHandle, GLContext backupContextHandle, GLvoid *pResourceInfo);
using PFNOGLReleaseSharedTextureINTEL = GLboolean(OSAPI *)(GLDisplay hdcHandle, GLContext contextHandle, GLContext backupContextHandle, GLvoid *pResourceInfo);
using PFNOGLGetCurrentContext = GLContext(OSAPI *)();
using PFNOGLGetCurrentDisplay = GLDisplay(OSAPI *)();
using PFNOGLRetainSyncINTEL = GLboolean(OSAPI *)(GLDisplay hdcHandle, GLContext contextHandle, GLContext backupContextHandle, GLvoid *pSyncInfo);
using PFNOGLReleaseSyncINTEL = GLboolean(OSAPI *)(GLDisplay hdcHandle, GLContext contextHandle, GLContext backupContextHandle, GLvoid *pSync);
using PFNOGLGetSyncivINTEL = void(OSAPI *)(GLvoid *pSync, GLenum pname, GLint *value);

// wgl
using PFNwglMakeCurrent = BOOL(OSAPI *)(HDC, HGLRC);
using PFNwglCreateContext = GLContext(OSAPI *)(GLDisplay hdcHandle);
using PFNwglShareLists = int(OSAPI *)(GLContext contextHandle, GLContext backupContextHandle);
using PFNwglDeleteContext = BOOL(OSAPI *)(HGLRC hglrcHandle);

using PFNglArbSyncObjectSetup = bool (*)(GLSharingFunctions &sharing, OSInterface &osInterface, CL_GL_SYNC_INFO &glSyncInfo);
using PFNglArbSyncObjectCleanup = void (*)(OSInterface &osInterface, CL_GL_SYNC_INFO *glSyncInfo);
using PFNglArbSyncObjectSignal = void (*)(OsContext &osContext, CL_GL_SYNC_INFO &glSyncInfo, bool signalAtSubmission);
using PFNglArbSyncObjectWaitServer = void (*)(OSInterface &osInterface, CL_GL_SYNC_INFO &glSyncInfo, bool cpuSync);

using PFNGLGETLUIDINTEL = LUID(OSAPI *)(HGLRC hglrcHandle);

class GLSharingFunctionsWindows : public GLSharingFunctions {
  public:
    GLSharingFunctionsWindows() = default;
    GLSharingFunctionsWindows(GLContext glhglrcHandle, GLDisplay glhdcHandle);
    ~GLSharingFunctionsWindows() override;

    uint32_t getGLDeviceHandle() const { return this->glDeviceHandle; }
    uint32_t getGLContextHandle() const { return this->glContextHandle; }

    void initGLFunctions() override;
    bool isHandleCompatible(const DriverModel &driverModel, uint32_t handle) const override;
    bool isGlHdcHandleMissing(uint32_t handle) const override { return handle == 0u; }
    static bool isGlSharingEnabled();

    // Arb sync event
    GlArbSyncEvent *getOrCreateGlArbSyncEvent(Event &baseEvent);

    // Gl functions
    GLboolean acquireSharedBufferINTEL(GLvoid *pBufferInfo) {
        return glAcquireSharedBuffer(glHDCHandle, glHGLRCHandle, glHGLRCHandleBkpCtx, pBufferInfo);
    }
    GLboolean releaseSharedBufferINTEL(GLvoid *pBufferInfo) {
        return glReleaseSharedBuffer(glHDCHandle, glHGLRCHandle, glHGLRCHandleBkpCtx, pBufferInfo);
    }
    GLboolean acquireSharedRenderBuffer(GLvoid *pResourceInfo) {
        return glAcquireSharedRenderBuffer(glHDCHandle, glHGLRCHandle, glHGLRCHandleBkpCtx, pResourceInfo);
    }
    GLboolean releaseSharedRenderBuffer(GLvoid *pResourceInfo) {
        return glReleaseSharedRenderBuffer(glHDCHandle, glHGLRCHandle, glHGLRCHandleBkpCtx, pResourceInfo);
    }
    GLboolean acquireSharedTexture(GLvoid *pResourceInfo) {
        return glAcquireSharedTexture(glHDCHandle, glHGLRCHandle, glHGLRCHandleBkpCtx, pResourceInfo);
    }
    GLboolean releaseSharedTexture(GLvoid *pResourceInfo) {
        return glReleaseSharedTexture(glHDCHandle, glHGLRCHandle, glHGLRCHandleBkpCtx, pResourceInfo);
    }
    GLboolean retainSync(GLvoid *pSyncInfo) {
        return glRetainSync(glHDCHandle, glHGLRCHandle, glHGLRCHandleBkpCtx, pSyncInfo);
    }
    GLboolean releaseSync(GLvoid *pSync) {
        return glReleaseSync(glHDCHandle, glHGLRCHandle, glHGLRCHandleBkpCtx, pSync);
    }
    void getSynciv(GLvoid *pSync, GLenum pname, GLint *value) {
        return glGetSynciv(pSync, pname, value);
    }
    GLContext getCurrentContext() {
        return glGetCurrentContext();
    }
    GLDisplay getCurrentDisplay() {
        return glGetCurrentDisplay();
    }
    GLboolean makeCurrent(GLContext contextHandle, GLDisplay displayHandle = 0) {
        if (displayHandle == 0) {
            displayHandle = glHDCHandle;
        }
        return this->wglMakeCurrent(displayHandle, contextHandle);
    }
    GLContext getBackupContextHandle() {
        return glHGLRCHandleBkpCtx;
    }
    GLContext getContextHandle() {
        return glHGLRCHandle;
    }
    bool glArbSyncObjectSetup(OSInterface &osInterface, CL_GL_SYNC_INFO &glSyncInfo) {
        return pfnGlArbSyncObjectSetup(*this, osInterface, glSyncInfo);
    }
    void glArbSyncObjectCleanup(OSInterface &osInterface, CL_GL_SYNC_INFO *glSyncInfo) {
        pfnGlArbSyncObjectCleanup(osInterface, glSyncInfo);
    }
    void glArbSyncObjectSignal(OsContext &osContext, CL_GL_SYNC_INFO &glSyncInfo, bool signalAtSubmission) {
        pfnGlArbSyncObjectSignal(osContext, glSyncInfo, signalAtSubmission);
    }
    void glArbSyncObjectWaitServer(OSInterface &osInterface, CL_GL_SYNC_INFO &glSyncInfo, bool cpuSync) {
        pfnGlArbSyncObjectWaitServer(osInterface, glSyncInfo, cpuSync);
    }

    LUID getAdapterLuid(GLContext glhglrcHandle) const;

  protected:
    void updateOpenGLContext();
    void createBackupContext();

    // Handles
    GLContext glHGLRCHandle = 0;
    GLContext glHGLRCHandleBkpCtx = 0;
    GLDisplay glHDCHandle = 0;
    uint32_t glDeviceHandle = 0;
    uint32_t glContextHandle = 0;

    // GL functions
    std::unique_ptr<OsLibrary> glLibrary;
    PFNOGLSetSharedOCLContextStateINTEL glSetSharedOCLContextState = nullptr;
    PFNOGLAcquireSharedBufferINTEL glAcquireSharedBuffer = nullptr;
    PFNOGLReleaseSharedBufferINTEL glReleaseSharedBuffer = nullptr;
    PFNOGLAcquireSharedRenderBufferINTEL glAcquireSharedRenderBuffer = nullptr;
    PFNOGLReleaseSharedRenderBufferINTEL glReleaseSharedRenderBuffer = nullptr;
    PFNOGLAcquireSharedTextureINTEL glAcquireSharedTexture = nullptr;
    PFNOGLReleaseSharedTextureINTEL glReleaseSharedTexture = nullptr;
    PFNOGLGetCurrentContext glGetCurrentContext = nullptr;
    PFNOGLGetCurrentDisplay glGetCurrentDisplay = nullptr;
    PFNwglCreateContext pfnWglCreateContext = nullptr;
    PFNwglMakeCurrent wglMakeCurrent = nullptr;
    PFNwglShareLists pfnWglShareLists = nullptr;
    PFNwglDeleteContext pfnWglDeleteContext = nullptr;
    PFNOGLRetainSyncINTEL glRetainSync = nullptr;
    PFNOGLReleaseSyncINTEL glReleaseSync = nullptr;
    PFNOGLGetSyncivINTEL glGetSynciv = nullptr;
    PFNglArbSyncObjectSetup pfnGlArbSyncObjectSetup = nullptr;
    PFNglArbSyncObjectCleanup pfnGlArbSyncObjectCleanup = nullptr;
    PFNglArbSyncObjectSignal pfnGlArbSyncObjectSignal = nullptr;
    PFNglArbSyncObjectWaitServer pfnGlArbSyncObjectWaitServer = nullptr;
    PFNGLGETLUIDINTEL glGetLuid = nullptr;
};

} // namespace LEO
} // namespace NEO
