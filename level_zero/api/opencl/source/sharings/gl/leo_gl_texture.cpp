/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/api/opencl/source/sharings/gl/leo_gl_texture.h"

#include "shared/source/helpers/get_info.h"
#include "shared/source/os_interface/gl_wrapper.h"

#include "level_zero/api/opencl/source/cl_device/leo_cl_device.h"
#include "level_zero/api/opencl/source/context/leo_context.h"
#include "level_zero/api/opencl/source/l0_dispatch/leo_l0_dispatch.h"
#include "level_zero/api/opencl/source/mem_obj/leo_image.h"
#include "level_zero/core/source/image/internal_core_image_ext.h"

#include "CL/cl_gl.h"

#include <utility>

namespace NEO {
namespace LEO {

namespace {

std::pair<cl_gl_object_type, cl_mem_object_type> getClObjectTypes(cl_GLenum glType) {
    switch (glType) {
    case GL_TEXTURE_1D:
        return {CL_GL_OBJECT_TEXTURE1D, CL_MEM_OBJECT_IMAGE1D};
    case GL_TEXTURE_1D_ARRAY:
        return {CL_GL_OBJECT_TEXTURE1D_ARRAY, CL_MEM_OBJECT_IMAGE1D_ARRAY};
    case GL_TEXTURE_2D:
    case GL_TEXTURE_RECTANGLE:
    case GL_TEXTURE_CUBE_MAP_NEGATIVE_X:
    case GL_TEXTURE_CUBE_MAP_POSITIVE_X:
    case GL_TEXTURE_CUBE_MAP_NEGATIVE_Y:
    case GL_TEXTURE_CUBE_MAP_POSITIVE_Y:
    case GL_TEXTURE_CUBE_MAP_NEGATIVE_Z:
    case GL_TEXTURE_CUBE_MAP_POSITIVE_Z:
    case GL_TEXTURE_2D_MULTISAMPLE:
        return {CL_GL_OBJECT_TEXTURE2D, CL_MEM_OBJECT_IMAGE2D};
    case GL_TEXTURE_2D_ARRAY:
    case GL_TEXTURE_2D_MULTISAMPLE_ARRAY:
        return {CL_GL_OBJECT_TEXTURE2D_ARRAY, CL_MEM_OBJECT_IMAGE2D_ARRAY};
    case GL_TEXTURE_3D:
        return {CL_GL_OBJECT_TEXTURE3D, CL_MEM_OBJECT_IMAGE3D};
    case GL_TEXTURE_BUFFER:
        return {CL_GL_OBJECT_TEXTURE_BUFFER, CL_MEM_OBJECT_IMAGE1D_BUFFER};
    case GL_RENDERBUFFER_EXT:
        return {CL_GL_OBJECT_RENDERBUFFER, CL_MEM_OBJECT_IMAGE2D};
    default:
        return {0, 0};
    }
}

} // namespace

bool GlTexture::setClImageFormat(int glFormat, cl_image_format &clImgFormat) {
    const auto clFormat = GlSharing::glToCLFormats.find(static_cast<GLenum>(glFormat));
    if (clFormat == GlSharing::glToCLFormats.end()) {
        return false;
    }
    clImgFormat = clFormat->second;
    return true;
}

cl_mem_object_type GlTexture::getClMemObjectType(cl_GLenum glType) {
    return getClObjectTypes(glType).second;
}

cl_gl_object_type GlTexture::getClGlObjectType(cl_GLenum glType) {
    return getClObjectTypes(glType).first;
}

cl_GLenum GlTexture::getBaseTargetType(cl_GLenum target) {
    switch (target) {
    case GL_TEXTURE_CUBE_MAP_NEGATIVE_X:
    case GL_TEXTURE_CUBE_MAP_POSITIVE_X:
    case GL_TEXTURE_CUBE_MAP_NEGATIVE_Y:
    case GL_TEXTURE_CUBE_MAP_POSITIVE_Y:
    case GL_TEXTURE_CUBE_MAP_NEGATIVE_Z:
    case GL_TEXTURE_CUBE_MAP_POSITIVE_Z:
        return GL_TEXTURE_CUBE_MAP_ARB;
    default:
        return target;
    }
}

cl_int GlTexture::getGlTextureInfo(cl_gl_texture_info paramName, size_t paramValueSize, void *paramValue, size_t *paramValueSizeRet) const {
    GetInfoHelper info(paramValue, paramValueSize, paramValueSizeRet);

    switch (paramName) {
    case CL_GL_TEXTURE_TARGET:
        info.set<GLenum>(this->target);
        return CL_SUCCESS;
    case CL_GL_MIPMAP_LEVEL:
        info.set<GLenum>(this->miplevel);
        return CL_SUCCESS;
    case CL_GL_NUM_SAMPLES:
        info.set<GLsizei>(this->textureInfo.numberOfSamples > 1 ? this->textureInfo.numberOfSamples : 0);
        return CL_SUCCESS;
    default:
        return CL_INVALID_VALUE;
    }
}

Image *GlTexture::createImage(Context *context, cl_mem_flags flags, ze_image_desc_t imageDesc, cl_image_format imageFormat, ze_result_t &result) {
    Image::clToL0ImageFormat(imageDesc.format, imageFormat.image_channel_order, imageFormat.image_channel_data_type);

    ze_srgb_ext_desc_t srgbExtDesc{ZE_STRUCTURE_TYPE_SRGB_EXT_DESC, imageDesc.pNext, Image::isSRGB(imageFormat.image_channel_order)};
    imageDesc.pNext = &srgbExtDesc;

    L0::ze_depth_stencil_format_ext_desc_t depthStencilDesc{};
    if (imageFormat.image_channel_order == CL_DEPTH_STENCIL) {
        depthStencilDesc.format = imageFormat.image_channel_data_type == CL_UNORM_INT24
                                      ? L0::ZE_DEPTH_STENCIL_FORMAT_D24_UNORM_S8_UINT
                                      : L0::ZE_DEPTH_STENCIL_FORMAT_D32_FLOAT_S8X24_UINT;
        depthStencilDesc.pNext = imageDesc.pNext;
        imageDesc.pNext = &depthStencilDesc;
        imageFormat.image_channel_order = CL_DEPTH;
    }

    ze_image_handle_t imageHandle{};
    result = zeImageCreate(context->getL0ContextHandle(), context->getClDevice()->getL0Handle(), &imageDesc, &imageHandle);
    if (result != ZE_RESULT_SUCCESS) {
        return nullptr;
    }

    return createSharedImageObject(context, flags, imageHandle, nullptr, imageFormat);
}

} // namespace LEO
} // namespace NEO
