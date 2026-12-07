/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/api/opencl/source/sharings/gl/windows/leo_win_enable_gl.h"

#include "level_zero/api/opencl/source/context/leo_context.h"
#include "level_zero/api/opencl/source/sharings/gl/leo_gl_arb_sync_event.h"
#include "level_zero/api/opencl/source/sharings/gl/windows/leo_gl_sharing_windows.h"
#include "level_zero/api/opencl/source/sharings/leo_sharing_factory.h"
#include "level_zero/api/opencl/source/sharings/leo_sharing_factory.inl"

#include <memory>

namespace NEO {
namespace LEO {

bool GlSharingContextBuilder::processProperties(cl_context_properties &propertyType, cl_context_properties &propertyValue) {
    if (!this->contextData) {
        this->contextData = std::make_unique<GlCreateContextProperties>();
    }

    switch (propertyType) {
    case CL_GL_CONTEXT_KHR:
        this->contextData->glHGLRCHandle = reinterpret_cast<GLContext>(propertyValue);
        return true;
    case CL_WGL_HDC_KHR:
    case CL_GLX_DISPLAY_KHR:
    case CL_EGL_DISPLAY_KHR:
        this->contextData->glHDCHandle = reinterpret_cast<GLDisplay>(propertyValue);
        return true;
    }
    return false;
}

bool GlSharingContextBuilder::finalizeProperties(Context &context, int32_t &errcodeRet) {
    if (!this->contextData) {
        return true;
    }

    if (this->contextData->glHGLRCHandle) {
        context.registerSharing(new GLSharingFunctionsWindows(this->contextData->glHGLRCHandle, this->contextData->glHDCHandle));
    }

    this->contextData.reset();
    return true;
}

std::unique_ptr<SharingContextBuilder> GlSharingBuilderFactory::createContextBuilder() {
    return std::make_unique<GlSharingContextBuilder>();
}

bool GlSharingBuilderFactory::isGlSharingEnabledByDefault() {
    return GLSharingFunctionsWindows::isGlSharingEnabled();
}

void *GlSharingBuilderFactory::getExtensionFunctionAddressExtra(const std::string &functionName) {
    if (functionName == "clGetCLEventInfoINTEL") {
        return reinterpret_cast<void *>(clGetCLEventInfoINTEL);
    }
    if (functionName == "clReleaseGlSharedEventINTEL") {
        return reinterpret_cast<void *>(clReleaseGlSharedEventINTEL);
    }
    return nullptr;
}

static SharingFactory::RegisterSharing<GlSharingBuilderFactory, GLSharingFunctionsWindows> glSharing;

} // namespace LEO
} // namespace NEO
