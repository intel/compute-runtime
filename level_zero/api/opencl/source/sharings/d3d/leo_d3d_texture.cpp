/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/api/opencl/source/sharings/d3d/leo_d3d_texture.h"

#include "shared/source/helpers/get_info.h"
#include "shared/source/helpers/image_plane.h"

#include "level_zero/api/opencl/source/context/leo_context.h"
#include "level_zero/api/opencl/source/helpers/l0_to_cl_return_types_mapper.h"
#include "level_zero/api/opencl/source/l0_dispatch/leo_l0_dispatch.h"
#include "level_zero/api/opencl/source/mem_obj/leo_image.h"
#include "level_zero/core/source/image/internal_core_image_ext.h"

namespace NEO {
namespace LEO {

std::pair<cl_channel_order, cl_channel_type>
dxgiToOpenCLImageFormat(DXGI_FORMAT dxgiFormat, ImagePlane plane) {
    switch (dxgiFormat) {
    case DXGI_FORMAT_R8_UNORM:
        return {CL_R, CL_UNORM_INT8};
    case DXGI_FORMAT_R8_SNORM:
        return {CL_R, CL_SNORM_INT8};
    case DXGI_FORMAT_R8_UINT:
        return {CL_R, CL_UNSIGNED_INT8};
    case DXGI_FORMAT_R8_SINT:
        return {CL_R, CL_SIGNED_INT8};

    case DXGI_FORMAT_A8_UNORM:
        return {CL_A, CL_UNORM_INT8};

    case DXGI_FORMAT_R8G8_UNORM:
        return {CL_RG, CL_UNORM_INT8};
    case DXGI_FORMAT_R8G8_SNORM:
        return {CL_RG, CL_SNORM_INT8};
    case DXGI_FORMAT_R8G8_UINT:
        return {CL_RG, CL_UNSIGNED_INT8};
    case DXGI_FORMAT_R8G8_SINT:
        return {CL_RG, CL_SIGNED_INT8};

    case DXGI_FORMAT_R8G8B8A8_UNORM:
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
        return {CL_RGBA, CL_UNORM_INT8};
    case DXGI_FORMAT_R8G8B8A8_SNORM:
        return {CL_RGBA, CL_SNORM_INT8};
    case DXGI_FORMAT_R8G8B8A8_UINT:
        return {CL_RGBA, CL_UNSIGNED_INT8};
    case DXGI_FORMAT_R8G8B8A8_SINT:
        return {CL_RGBA, CL_SIGNED_INT8};

    case DXGI_FORMAT_B8G8R8A8_UNORM:
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
        return {CL_BGRA, CL_UNORM_INT8};

    case DXGI_FORMAT_R16_UNORM:
        return {CL_R, CL_UNORM_INT16};
    case DXGI_FORMAT_R16_SNORM:
        return {CL_R, CL_SNORM_INT16};
    case DXGI_FORMAT_R16_UINT:
        return {CL_R, CL_UNSIGNED_INT16};
    case DXGI_FORMAT_R16_SINT:
        return {CL_R, CL_SIGNED_INT16};
    case DXGI_FORMAT_R16_FLOAT:
        return {CL_R, CL_HALF_FLOAT};

    case DXGI_FORMAT_R16G16_UNORM:
        return {CL_RG, CL_UNORM_INT16};
    case DXGI_FORMAT_R16G16_SNORM:
        return {CL_RG, CL_SNORM_INT16};
    case DXGI_FORMAT_R16G16_UINT:
        return {CL_RG, CL_UNSIGNED_INT16};
    case DXGI_FORMAT_R16G16_SINT:
        return {CL_RG, CL_SIGNED_INT16};
    case DXGI_FORMAT_R16G16_FLOAT:
        return {CL_RG, CL_HALF_FLOAT};

    case DXGI_FORMAT_R16G16B16A16_UNORM:
        return {CL_RGBA, CL_UNORM_INT16};
    case DXGI_FORMAT_R16G16B16A16_SNORM:
        return {CL_RGBA, CL_SNORM_INT16};
    case DXGI_FORMAT_R16G16B16A16_UINT:
        return {CL_RGBA, CL_UNSIGNED_INT16};
    case DXGI_FORMAT_R16G16B16A16_SINT:
        return {CL_RGBA, CL_SIGNED_INT16};
    case DXGI_FORMAT_R16G16B16A16_FLOAT:
        return {CL_RGBA, CL_HALF_FLOAT};

    case DXGI_FORMAT_R32_FLOAT:
        return {CL_R, CL_FLOAT};
    case DXGI_FORMAT_R32_UINT:
        return {CL_R, CL_UNSIGNED_INT32};
    case DXGI_FORMAT_R32_SINT:
        return {CL_R, CL_SIGNED_INT32};

    case DXGI_FORMAT_R32G32_FLOAT:
        return {CL_RG, CL_FLOAT};
    case DXGI_FORMAT_R32G32_UINT:
        return {CL_RG, CL_UNSIGNED_INT32};
    case DXGI_FORMAT_R32G32_SINT:
        return {CL_RG, CL_SIGNED_INT32};

    case DXGI_FORMAT_R32G32B32A32_FLOAT:
        return {CL_RGBA, CL_FLOAT};
    case DXGI_FORMAT_R32G32B32A32_UINT:
        return {CL_RGBA, CL_UNSIGNED_INT32};
    case DXGI_FORMAT_R32G32B32A32_SINT:
        return {CL_RGBA, CL_SIGNED_INT32};

    case DXGI_FORMAT_P010:
        return {plane == ImagePlane::planeY ? CL_R : CL_RG, CL_UNORM_INT16};
    case DXGI_FORMAT_P016:
        return {plane == ImagePlane::planeY ? CL_R : CL_RG, CL_UNORM_INT16};
    case DXGI_FORMAT_NV12:
        return {plane == ImagePlane::planeY ? CL_R : CL_RG, CL_UNORM_INT8};

    case DXGI_FORMAT_YUY2:
        return {CL_YUYV_INTEL, CL_UNORM_INT8};
    case DXGI_FORMAT_AYUV:
        return {CL_RGBA, CL_UNORM_INT8};
    case DXGI_FORMAT_Y210:
    case DXGI_FORMAT_Y216:
    case DXGI_FORMAT_Y416:
        return {CL_RGBA, CL_UNORM_INT16};
    case DXGI_FORMAT_Y410:
        return {CL_RGBA, CL_UNORM_INT_101010_2};

    default:
        return {0, 0};
    }
}

namespace {

bool isSharedTexture(UINT miscFlags) {
    return miscFlags & (D3DResourceFlags::MISC_SHARED | D3DResourceFlags::MISC_SHARED_KEYEDMUTEX);
}

template <typename D3D>
void *getTextureSharedHandle(D3DSharingFunctions<D3D> *sharingFcns, typename D3D::D3DResource *texture, UINT miscFlags) {
    void *sharedHandle = nullptr;
    if (miscFlags & D3DResourceFlags::MISC_SHARED_NTHANDLE) {
        sharingFcns->getSharedNTHandle(texture, &sharedHandle);
    } else {
        sharingFcns->getSharedHandle(texture, &sharedHandle);
    }
    return sharedHandle;
}

ze_image_format_layout_t getPlanarImageLayout(DXGI_FORMAT format) {
    switch (format) {
    case DXGI_FORMAT_NV12:
        return ZE_IMAGE_FORMAT_LAYOUT_NV12;
    case DXGI_FORMAT_P010:
        return ZE_IMAGE_FORMAT_LAYOUT_P010;
    case DXGI_FORMAT_P016:
        return ZE_IMAGE_FORMAT_LAYOUT_P016;
    case DXGI_FORMAT_420_OPAQUE:
        return ZE_IMAGE_FORMAT_LAYOUT_I420;
    default:
        UNRECOVERABLE_IF(true);
        return ZE_IMAGE_FORMAT_LAYOUT_FORCE_UINT32;
    }
}

} // namespace

template <typename D3D>
Image *D3DTexture<D3D>::create2d(Context *context, D3DTexture2d *d3dTexture, cl_mem_flags flags, cl_uint subresource, cl_int *retCode) {
    ErrorCodeHelper err(retCode, CL_SUCCESS);
    auto sharingFcns = context->getSharing<D3DSharingFunctions<D3D>>();

    D3DTexture2dDesc textureDesc = {};
    sharingFcns->getTexture2dDesc(&textureDesc, d3dTexture);

    const auto formatSupportError = sharingFcns->validateFormatSupport(textureDesc.Format, CL_MEM_OBJECT_IMAGE2D);
    if (formatSupportError != CL_SUCCESS) {
        err.set(formatSupportError);
        return nullptr;
    }

    const bool needsView = isFormatWithPlane1(textureDesc.Format);
    auto imagePlane = ImagePlane::noPlane;
    cl_uint arrayIndex = 0u;
    if (needsView) {
        imagePlane = (subresource % 2 == 0) ? ImagePlane::planeY : ImagePlane::planeUV;
        arrayIndex = subresource / 2u;
    } else if (subresource >= textureDesc.MipLevels * textureDesc.ArraySize) {
        err.set(CL_INVALID_VALUE);
        return nullptr;
    }

    const bool sharedResource = isSharedTexture(textureDesc.MiscFlags) && subresource % textureDesc.MipLevels == 0;
    D3DTexture2d *textureStaging = nullptr;
    if (sharedResource) {
        textureStaging = d3dTexture;
    } else {
        sharingFcns->createTexture2d(&textureStaging, &textureDesc, subresource);
    }

    auto l0imageHandleDesc = createWin32HandleImportDesc(getTextureSharedHandle(sharingFcns, textureStaging, textureDesc.MiscFlags));

    D3DTexture2dDesc subresourceDesc = {};
    sharingFcns->fillCreateTexture2dDesc(subresourceDesc, &textureDesc, subresource);

    L0::ze_external_d3d_texture_ext_desc_t l0d3dTextureExtDesc{};
    l0d3dTextureExtDesc.pNext = &l0imageHandleDesc;
    l0d3dTextureExtDesc.arrayIndex = arrayIndex;

    ze_image_desc_t l0imageDesc{ZE_STRUCTURE_TYPE_IMAGE_DESC};
    l0imageDesc.pNext = &l0d3dTextureExtDesc;
    l0imageDesc.type = ZE_IMAGE_TYPE_2D;
    l0imageDesc.width = subresourceDesc.Width;
    l0imageDesc.height = subresourceDesc.Height;
    l0imageDesc.depth = 1;

    ze_image_handle_t baseImageHandle{};
    const auto releaseOnFailure = [&](ze_result_t result) -> Image * {
        if (baseImageHandle != nullptr) {
            zeImageDestroy(baseImageHandle);
        }
        if (!sharedResource) {
            sharingFcns->release(textureStaging);
        }
        err.set(L0ToClResultMapper(result));
        return nullptr;
    };

    ze_image_view_planar_ext_desc_t l0imagePlanarDesc{ZE_STRUCTURE_TYPE_IMAGE_VIEW_PLANAR_EXT_DESC};
    if (needsView) {
        l0imageDesc.format.layout = getPlanarImageLayout(textureDesc.Format);

        const auto ret = zeImageCreate(context->getL0ContextHandle(), context->getClDevice()->getL0Handle(), &l0imageDesc, &baseImageHandle);
        if (ret != ZE_RESULT_SUCCESS) {
            return releaseOnFailure(ret);
        }

        l0imagePlanarDesc.planeIndex = getPlanarViewPlaneIndex(imagePlane);
        l0d3dTextureExtDesc.pNext = nullptr;
        l0imagePlanarDesc.pNext = &l0d3dTextureExtDesc;
        l0imageDesc.pNext = &l0imagePlanarDesc;
    }

    const auto [clChannelOrder, clChannelType] = dxgiToOpenCLImageFormat(textureDesc.Format, imagePlane);
    const cl_image_format imageFormat{clChannelOrder, clChannelType};

    ze_image_handle_t imageHandle{};
    const auto ret = createSharedImage(context, l0imageDesc, imageFormat, baseImageHandle, imageHandle);
    if (ret != ZE_RESULT_SUCCESS) {
        return releaseOnFailure(ret);
    }

    auto image = createSharedImageObject(context, flags, imageHandle, baseImageHandle, imageFormat);
    image->setSharingHandler(new D3DTexture<D3D>(context, d3dTexture, subresource, textureStaging, sharedResource));
    return image;
}

template <typename D3D>
Image *D3DTexture<D3D>::create3d(Context *context, D3DTexture3d *d3dTexture, cl_mem_flags flags, cl_uint subresource, cl_int *retCode) {
    ErrorCodeHelper err(retCode, CL_SUCCESS);
    auto sharingFcns = context->getSharing<D3DSharingFunctions<D3D>>();

    D3DTexture3dDesc textureDesc = {};
    sharingFcns->getTexture3dDesc(&textureDesc, d3dTexture);

    const auto formatSupportError = sharingFcns->validateFormatSupport(textureDesc.Format, CL_MEM_OBJECT_IMAGE3D);
    if (formatSupportError != CL_SUCCESS) {
        err.set(formatSupportError);
        return nullptr;
    }

    if (subresource >= textureDesc.MipLevels) {
        err.set(CL_INVALID_VALUE);
        return nullptr;
    }

    const bool sharedResource = isSharedTexture(textureDesc.MiscFlags) && subresource == 0;
    D3DTexture3d *textureStaging = nullptr;
    if (sharedResource) {
        textureStaging = d3dTexture;
    } else {
        sharingFcns->createTexture3d(&textureStaging, &textureDesc, subresource);
    }

    auto l0imageHandleDesc = createWin32HandleImportDesc(getTextureSharedHandle(sharingFcns, textureStaging, textureDesc.MiscFlags));

    D3DTexture3dDesc subresourceDesc = {};
    sharingFcns->fillCreateTexture3dDesc(subresourceDesc, &textureDesc, subresource);

    ze_image_desc_t l0imageDesc{ZE_STRUCTURE_TYPE_IMAGE_DESC};
    l0imageDesc.pNext = &l0imageHandleDesc;
    l0imageDesc.type = ZE_IMAGE_TYPE_3D;
    l0imageDesc.width = subresourceDesc.Width;
    l0imageDesc.height = subresourceDesc.Height;
    l0imageDesc.depth = subresourceDesc.Depth;

    const auto [clChannelOrder, clChannelType] = dxgiToOpenCLImageFormat(textureDesc.Format, ImagePlane::noPlane);
    const cl_image_format imageFormat{clChannelOrder, clChannelType};

    ze_image_handle_t imageHandle{};
    const auto ret = createSharedImage(context, l0imageDesc, imageFormat, nullptr, imageHandle);
    if (ret != ZE_RESULT_SUCCESS) {
        if (!sharedResource) {
            sharingFcns->release(textureStaging);
        }
        err.set(L0ToClResultMapper(ret));
        return nullptr;
    }

    auto image = createSharedImageObject(context, flags, imageHandle, nullptr, imageFormat);
    image->setSharingHandler(new D3DTexture<D3D>(context, d3dTexture, subresource, textureStaging, sharedResource));
    return image;
}

template class D3DTexture<D3DTypesHelper::D3D10>;
template class D3DTexture<D3DTypesHelper::D3D11>;

} // namespace LEO
} // namespace NEO
