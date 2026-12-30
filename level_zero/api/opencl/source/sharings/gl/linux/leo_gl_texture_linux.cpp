/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/helpers/get_info.h"
#include "shared/source/helpers/surface_format_info.h"
#include "shared/source/os_interface/gl_wrapper.h"
#include "shared/source/os_interface/linux/file_descriptor.h"

#include "level_zero/api/opencl/source/context/leo_context.h"
#include "level_zero/api/opencl/source/helpers/l0_to_cl_return_types_mapper.h"
#include "level_zero/api/opencl/source/helpers/leo_gmm_types_converter.h"
#include "level_zero/api/opencl/source/helpers/leo_surface_formats.h"
#include "level_zero/api/opencl/source/mem_obj/leo_image.h"
#include "level_zero/api/opencl/source/sharings/gl/leo_gl_texture.h"
#include "level_zero/api/opencl/source/sharings/gl/linux/leo_gl_sharing_linux.h"
#include "level_zero/core/source/image/internal_core_image_ext.h"

#include "CL/cl_gl.h"
#include "config.h"
#include "drm_fourcc.h"

namespace NEO {
namespace LEO {

Image *GlTexture::createSharedGlTexture(Context *context, cl_mem_flags flags, cl_GLenum target, cl_GLint miplevel, cl_GLuint texture,
                                        cl_int *errcodeRet) {
    ErrorCodeHelper errorCode(errcodeRet, CL_SUCCESS);

    mesa_glinterop_export_in texIn = {};
    mesa_glinterop_export_out texOut = {};

    texIn.version = 2;
    texIn.target = getBaseTargetType(target);
    texIn.obj = texture;
    texIn.miplevel = miplevel;

    if (!GLSharingFunctionsLinux::getGlInteropAccess(flags, texIn.access)) {
        errorCode.set(CL_INVALID_VALUE);
        return nullptr;
    }

    auto clMemObjectType = getClMemObjectType(target);
    if (clMemObjectType == 0) {
        PRINT_STRING(debugManager.flags.PrintDebugMessages.get(), stderr, "target %x not supported\n", target);
        errorCode.set(CL_INVALID_GL_OBJECT);
        return nullptr;
    }

    auto sharingFunctions = context->getSharing<GLSharingFunctionsLinux>();
    int retValue = 0;
    if (!sharingFunctions->flushAndExportObject(texIn, texOut, retValue)) {
        switch (retValue) {
        case MESA_GLINTEROP_INVALID_DISPLAY:
        case MESA_GLINTEROP_INVALID_CONTEXT:
            errorCode.set(CL_INVALID_CONTEXT);
            break;
        case MESA_GLINTEROP_INVALID_TARGET:
            errorCode.set(CL_INVALID_VALUE);
            break;
        case MESA_GLINTEROP_INVALID_MIP_LEVEL:
            errorCode.set(CL_INVALID_MIP_LEVEL);
            break;
        case MESA_GLINTEROP_INVALID_OBJECT:
            errorCode.set(CL_INVALID_GL_OBJECT);
            break;
        case MESA_GLINTEROP_UNSUPPORTED:
            errorCode.set(CL_INVALID_IMAGE_FORMAT_DESCRIPTOR);
            break;
        case MESA_GLINTEROP_INVALID_OPERATION:
            errorCode.set(CL_INVALID_OPERATION);
            break;
        case MESA_GLINTEROP_OUT_OF_HOST_MEMORY:
            errorCode.set(CL_OUT_OF_HOST_MEMORY);
            break;
        case MESA_GLINTEROP_OUT_OF_RESOURCES:
        default:
            errorCode.set(CL_OUT_OF_RESOURCES);
            break;
        }
        return nullptr;
    }

    FileDescriptor exportedFd{static_cast<int>(texOut.dmabuf_fd)};

    CL_GL_RESOURCE_INFO texInfo = {};
    texInfo.name = texIn.obj;
    texInfo.globalShareHandle = static_cast<unsigned int>(exportedFd);
    texInfo.glInternalFormat = static_cast<GLint>(texOut.internal_format);
    texInfo.textureBufferSize = static_cast<GLint>(texOut.buf_size);
    texInfo.textureBufferOffset = static_cast<GLint>(texOut.buf_offset);

    cl_image_format imgFormat{};
    if (!setClImageFormat(texInfo.glInternalFormat, imgFormat)) {
        errorCode.set(CL_INVALID_GL_OBJECT);
        return nullptr;
    }

    L0::ze_image_tiling_ext_desc_t l0TilingDesc{};
    switch (texOut.modifier) {
    case DRM_FORMAT_MOD_LINEAR:
        l0TilingDesc.linearStorage = true;
        break;
    case I915_FORMAT_MOD_X_TILED:
        l0TilingDesc.forceTiling = ImageTilingMode::tiledX;
        break;
    case I915_FORMAT_MOD_Y_TILED:
        l0TilingDesc.forceTiling = ImageTilingMode::tiledY;
        break;
    case I915_FORMAT_MOD_Yf_TILED:
        l0TilingDesc.forceTiling = ImageTilingMode::tiledYf;
        break;
    case I915_FORMAT_MOD_4_TILED:
        l0TilingDesc.forceTiling = ImageTilingMode::tiled4;
        break;
    default:
        PRINT_STRING(debugManager.flags.PrintDebugMessages.get(), stderr,
                     "Unsupported DRM format modifier 0x%llx in CL-GL sharing\n",
                     static_cast<unsigned long long>(texOut.modifier));
        errorCode.set(CL_INVALID_GL_OBJECT);
        return nullptr;
    }
    l0TilingDesc.rowPitch = static_cast<uint64_t>(texOut.stride);

    ze_external_memory_import_fd_t l0imageHandleDesc{ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMPORT_FD};
    l0imageHandleDesc.fd = exportedFd;
    l0imageHandleDesc.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_DMA_BUF;
    l0imageHandleDesc.pNext = &l0TilingDesc;

    L0::ze_external_gl_texture_ext_desc_t l0glTextureExtDesc{};
    l0glTextureExtDesc.pNext = &l0imageHandleDesc;
    l0glTextureExtDesc.textureBufferOffset = static_cast<uint64_t>(texOut.buf_offset);
    l0glTextureExtDesc.cubeFaceIndex = static_cast<uint32_t>(GmmTypesConverter::getCubeFaceIndex(target));

    ze_image_desc_t l0imageDesc{ZE_STRUCTURE_TYPE_IMAGE_DESC};
    l0imageDesc.pNext = &l0glTextureExtDesc;
    l0imageDesc.type = Image::clToL0ImageType(clMemObjectType);
    l0imageDesc.miplevels = std::max(miplevel, 0);

    const auto exportWidth = static_cast<uint32_t>(texOut.width);
    const auto exportHeight = static_cast<uint32_t>(texOut.height);
    const auto exportDepth = static_cast<uint32_t>(texOut.depth);

    switch (clMemObjectType) {
    case CL_MEM_OBJECT_IMAGE1D:
        l0imageDesc.width = exportWidth;
        l0imageDesc.height = 1;
        l0imageDesc.depth = 1;
        l0imageDesc.arraylevels = 0;
        break;
    case CL_MEM_OBJECT_IMAGE1D_BUFFER: {
        const auto surfaceFormat = Image::getSurfaceFormatFromTable(flags, &imgFormat);
        if (surfaceFormat == nullptr) {
            errorCode.set(CL_INVALID_GL_OBJECT);
            return nullptr;
        }
        const uint64_t elementSize = surfaceFormat->surfaceFormat.imageElementSizeInBytes;
        l0imageDesc.width = (static_cast<uint64_t>(texOut.buf_size) / elementSize) * elementSize;
        l0imageDesc.height = 1;
        l0imageDesc.depth = 1;
        l0imageDesc.arraylevels = 0;
        break;
    }
    case CL_MEM_OBJECT_IMAGE1D_ARRAY:
        l0imageDesc.width = exportWidth;
        l0imageDesc.height = 1;
        l0imageDesc.depth = 1;
        l0imageDesc.arraylevels = exportHeight;
        l0TilingDesc.slicePitch = l0TilingDesc.rowPitch;
        break;
    case CL_MEM_OBJECT_IMAGE2D:
        l0imageDesc.width = exportWidth;
        l0imageDesc.height = exportHeight;
        l0imageDesc.depth = 1;
        l0imageDesc.arraylevels = 0;
        break;
    case CL_MEM_OBJECT_IMAGE2D_ARRAY:
        l0imageDesc.width = exportWidth;
        l0imageDesc.height = exportHeight;
        l0imageDesc.depth = 1;
        l0imageDesc.arraylevels = exportDepth;
        break;
    case CL_MEM_OBJECT_IMAGE3D:
        l0imageDesc.width = exportWidth;
        l0imageDesc.height = exportHeight;
        l0imageDesc.depth = std::max(exportDepth, 1u);
        l0imageDesc.arraylevels = 0;
        break;
    default:
        errorCode.set(CL_INVALID_GL_OBJECT);
        return nullptr;
    }

    ze_result_t result = ZE_RESULT_SUCCESS;
    auto image = createImage(context, flags, l0imageDesc, imgFormat, result);
    if (image == nullptr) {
        errorCode.set(L0ToClResultMapper(result));
        return nullptr;
    }

    exportedFd.release();
    image->setSharingHandler(new GlTexture(sharingFunctions, getClGlObjectType(target), texture, texInfo, target, std::max(miplevel, 0)));
    return image;
}

void GlTexture::synchronizeObject(UpdateData &updateData) {
    /* Prepare flush request */
    mesa_glinterop_export_in texIn = {};
    texIn.version = 2;
    texIn.target = this->target;
    texIn.obj = this->clGlObjectId;
    texIn.miplevel = this->miplevel;

    const bool success = static_cast<GLSharingFunctionsLinux *>(this->sharingFunctions)->flushObject(texIn);
    updateData.synchronizationStatus = success ? SynchronizeStatus::ACQUIRE_SUCCESFUL : SynchronizeStatus::SYNCHRONIZE_ERROR;
}

void GlTexture::releaseResource(MemObj *memObject, uint32_t rootDeviceIndex) {}

} // namespace LEO
} // namespace NEO
