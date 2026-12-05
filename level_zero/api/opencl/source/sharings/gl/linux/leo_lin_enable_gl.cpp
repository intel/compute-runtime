/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/api/opencl/source/sharings/gl/linux/leo_lin_enable_gl.h"

#include "level_zero/api/opencl/source/context/leo_context.h"
#include "level_zero/api/opencl/source/sharings/gl/linux/leo_gl_sharing_linux.h"
#include "level_zero/api/opencl/source/sharings/leo_sharing_factory.h"
#include "level_zero/api/opencl/source/sharings/leo_sharing_factory.inl"

#include <memory>

namespace NEO {
namespace LEO {

struct GlCreateContextProperties {
    GLType glHDCType = 0;
    GLContext glHGLRCHandle = 0;
    GLDisplay glHDCHandle = 0;
};

GlSharingContextBuilder::GlSharingContextBuilder() = default;
GlSharingContextBuilder::~GlSharingContextBuilder() = default;

bool GlSharingContextBuilder::processProperties(cl_context_properties &propertyType, cl_context_properties &propertyValue) {
    if (!this->contextData) {
        this->contextData = std::make_unique<GlCreateContextProperties>();
    }

    switch (propertyType) {
    case CL_GL_CONTEXT_KHR:
        this->contextData->glHGLRCHandle = reinterpret_cast<GLContext>(propertyValue);
        return true;
    case CL_GLX_DISPLAY_KHR:
    case CL_EGL_DISPLAY_KHR:
        this->contextData->glHDCType = static_cast<GLType>(propertyType);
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
        context.registerSharing(new GLSharingFunctionsLinux(this->contextData->glHDCType, this->contextData->glHGLRCHandle, this->contextData->glHDCHandle));
    }

    this->contextData.reset();
    return true;
}

std::unique_ptr<SharingContextBuilder> GlSharingBuilderFactory::createContextBuilder() {
    return std::make_unique<GlSharingContextBuilder>();
}

bool GlSharingBuilderFactory::isGlSharingEnabledByDefault() {
    return true;
}

void *GlSharingBuilderFactory::getExtensionFunctionAddressExtra(const std::string &functionName) {
    return nullptr;
}

static SharingFactory::RegisterSharing<GlSharingBuilderFactory, GLSharingFunctionsLinux> glSharing;

} // namespace LEO
} // namespace NEO
