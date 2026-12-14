/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/source/gmm_helper/client_context/gmm_client_context.h"
#include "shared/source/gmm_helper/gmm_helper.h"
#include "shared/source/gmm_helper/resource_info.h"
#include "shared/source/helpers/get_info.h"
#include "shared/source/memory_manager/graphics_allocation.h"
#include "shared/source/os_interface/gl_wrapper.h"

#include "level_zero/api/opencl/extensions/public/cl_gl_private_intel.h"
#include "level_zero/api/opencl/source/cl_device/leo_cl_device.h"
#include "level_zero/api/opencl/source/context/leo_context.h"
#include "level_zero/api/opencl/source/helpers/leo_gmm_types_converter.h"
#include "level_zero/api/opencl/source/helpers/leo_surface_formats.h"
#include "level_zero/api/opencl/source/mem_obj/leo_image.h"
#include "level_zero/api/opencl/source/sharings/gl/leo_gl_texture.h"
#include "level_zero/api/opencl/source/sharings/gl/windows/leo_gl_sharing_windows.h"
#include "level_zero/core/source/image/internal_core_image_ext.h"

#include "CL/cl_gl.h"
#include "config.h"

namespace NEO {
namespace LEO {

Image *GlTexture::createSharedGlTexture(Context *context, cl_mem_flags flags, cl_GLenum target, cl_GLint miplevel, cl_GLuint texture,
                                        cl_int *errcodeRet) {
    CL_GL_RESOURCE_INFO texInfo = {};
    texInfo.name = texture;
    texInfo.target = getBaseTargetType(target);

    auto sharingFunctions = context->getSharing<GLSharingFunctionsWindows>();

    const bool isRenderBuffer = target == GL_RENDERBUFFER_EXT;
    if (isRenderBuffer) {
        sharingFunctions->acquireSharedRenderBuffer(&texInfo);
    } else {
        sharingFunctions->acquireSharedTexture(&texInfo);
    }

    ze_external_memory_import_win32_handle_t l0imageHandleDesc{ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMPORT_WIN32};
    l0imageHandleDesc.handle = reinterpret_cast<void *>(static_cast<uintptr_t>(texInfo.globalShareHandle));
    l0imageHandleDesc.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_OPAQUE_WIN32;

    auto gmmHelper = context->getClDevice()->getDevice().getRootDeviceEnvironment().getGmmHelper();
    auto gmmResInfo = gmmHelper->getClientContext()->getGmmResInfoFromExternalResourceHandle(texInfo.pGmmResInfo);
    auto gmmResInfoMcs = gmmHelper->getClientContext()->getGmmResInfoFromExternalResourceHandle(texInfo.pGmmResInfoMCS);

    L0::ze_external_gl_texture_ext_desc_t l0glTextureExtDesc{};
    l0glTextureExtDesc.pNext = &l0imageHandleDesc;
    l0glTextureExtDesc.pGmmResInfo = gmmResInfo;
    l0glTextureExtDesc.textureBufferOffset = isRenderBuffer ? 0u : static_cast<uint64_t>(texInfo.textureBufferOffset);
    l0glTextureExtDesc.glHWFormat = static_cast<uint32_t>(texInfo.glHWFormat);
    l0glTextureExtDesc.cubeFaceIndex = static_cast<uint32_t>(GmmTypesConverter::getCubeFaceIndex(target));
    l0glTextureExtDesc.isAuxEnabled = texInfo.isAuxEnabled != 0;

    l0glTextureExtDesc.numberOfSamples = static_cast<uint32_t>(texInfo.numberOfSamples);
    l0glTextureExtDesc.mcsNtHandle = reinterpret_cast<void *>(static_cast<uintptr_t>(texInfo.globalShareHandleMCS));
    l0glTextureExtDesc.pGmmResInfoMcs = gmmResInfoMcs;

    ze_image_desc_t l0imageDesc{ZE_STRUCTURE_TYPE_IMAGE_DESC};
    l0imageDesc.pNext = &l0glTextureExtDesc;
    l0imageDesc.miplevels = miplevel;
    l0imageDesc.type = Image::clToL0ImageType(getClMemObjectType(target));

    cl_image_format imgFormat{};
    if (!setClImageFormat(texInfo.glInternalFormat, imgFormat)) {
        ErrorCodeHelper errorCode(errcodeRet, CL_INVALID_GL_OBJECT);
        return nullptr;
    }
    const auto surfaceFormat = Image::getSurfaceFormatFromTable(flags, &imgFormat);
    if (surfaceFormat == nullptr) {
        ErrorCodeHelper errorCode(errcodeRet, CL_INVALID_GL_OBJECT);
        return nullptr;
    }

    l0imageDesc.width = 1u;
    l0imageDesc.height = 1u;
    l0imageDesc.depth = 1u;
    l0imageDesc.arraylevels = 0u;
    if (target == GL_TEXTURE_BUFFER) {
        l0imageDesc.width = static_cast<uint64_t>(texInfo.textureBufferWidth) * surfaceFormat->surfaceFormat.imageElementSizeInBytes;
    } else if (gmmResInfo) {
        auto gmmResourceInfo = std::unique_ptr<NEO::GmmResourceInfo>(NEO::GmmResourceInfo::create(gmmHelper->getClientContext(), gmmResInfo));
        l0imageDesc.width = gmmResourceInfo->getBaseWidth();
        l0imageDesc.height = static_cast<uint32_t>(gmmResourceInfo->getBaseHeight());
        l0imageDesc.depth = static_cast<uint32_t>(gmmResourceInfo->getBaseDepth());
        l0imageDesc.arraylevels = static_cast<uint32_t>(gmmResourceInfo->getArraySize());
        l0glTextureExtDesc.hasUnifiedMcsSurface = (texInfo.numberOfSamples > 1) &&
                                                  (texInfo.globalShareHandleMCS == 0) &&
                                                  gmmResourceInfo->isMCS();
    }

    ze_result_t result = ZE_RESULT_SUCCESS;
    auto image = createImage(context, flags, l0imageDesc, imgFormat, result);
    if (image == nullptr) {
        ErrorCodeHelper errorCode(errcodeRet, CL_INVALID_GL_OBJECT);
        return nullptr;
    }

    image->setSharingHandler(new GlTexture(sharingFunctions, getClGlObjectType(target), texture, texInfo, target, std::max(miplevel, 0)));
    return image;
}

void GlTexture::synchronizeObject(UpdateData &updateData) {
    auto sharingFunctions = static_cast<GLSharingFunctionsWindows *>(this->sharingFunctions);
    CL_GL_RESOURCE_INFO resourceInfo = {};
    resourceInfo.name = this->clGlObjectId;
    if (this->target == GL_RENDERBUFFER_EXT) {
        sharingFunctions->acquireSharedRenderBuffer(&resourceInfo);
    } else {
        sharingFunctions->acquireSharedTexture(&resourceInfo);
        // Set texture buffer offset acquired from OpenGL layer in graphics allocation
        updateData.memObject->getGraphicsAllocation(updateData.rootDeviceIndex)->setAllocationOffset(resourceInfo.textureBufferOffset);
    }
    updateData.sharedHandle = resourceInfo.globalShareHandle;
    updateData.synchronizationStatus = SynchronizeStatus::ACQUIRE_SUCCESFUL;
}

void GlTexture::releaseResource(MemObj *memObject, uint32_t rootDeviceIndex) {
    auto sharingFunctions = static_cast<GLSharingFunctionsWindows *>(this->sharingFunctions);
    if (this->target == GL_RENDERBUFFER_EXT) {
        sharingFunctions->releaseSharedRenderBuffer(&this->textureInfo);
    } else {
        sharingFunctions->releaseSharedTexture(&this->textureInfo);
    }
}

} // namespace LEO
} // namespace NEO
