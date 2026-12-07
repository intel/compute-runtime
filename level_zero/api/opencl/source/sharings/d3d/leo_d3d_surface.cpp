/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/api/opencl/source/sharings/d3d/leo_d3d_surface.h"

#include "shared/source/gmm_helper/gmm.h"
#include "shared/source/helpers/get_info.h"
#include "shared/source/helpers/image_plane.h"
#include "shared/source/memory_manager/memory_manager.h"

#include "level_zero/api/opencl/source/cl_device/leo_cl_device.h"
#include "level_zero/api/opencl/source/context/leo_context.h"
#include "level_zero/api/opencl/source/helpers/l0_to_cl_return_types_mapper.h"
#include "level_zero/api/opencl/source/l0_dispatch/leo_l0_dispatch.h"
#include "level_zero/api/opencl/source/mem_obj/leo_image.h"
#include "level_zero/core/source/image/image_imp.h"
#include "level_zero/core/source/image/internal_core_image_ext.h"

#include "mmsystem.h"

namespace NEO {
namespace LEO {

D3DSurface::D3DSurface(Context *context, cl_dx9_surface_info_khr *surfaceInfo, D3D9Surface *surfaceStaging, cl_uint plane,
                       ImagePlane imagePlane, cl_dx9_media_adapter_type_khr adapterType, bool sharedResource, bool lockable)
    : D3DSharing(context, surfaceInfo->resource, surfaceStaging, plane, sharedResource), lockable(lockable), adapterType(adapterType),
      surfaceInfo(*surfaceInfo), imagePlane(imagePlane) {
    if (this->sharingFunctions) {
        this->resourceDevice = this->sharingFunctions->getDevice();
    }
}

Image *D3DSurface::create(Context *context, cl_dx9_surface_info_khr *surfaceInfo, cl_mem_flags flags,
                          cl_dx9_media_adapter_type_khr adapterType, cl_uint plane, cl_int *retCode) {
    ErrorCodeHelper err(retCode, CL_SUCCESS);

    auto sharingFcns = context ? context->getSharing<D3DSharingFunctions<D3DTypesHelper::D3D9>>() : nullptr;
    if (!sharingFcns || !sharingFcns->getDevice()) {
        err.set(CL_INVALID_CONTEXT);
        return nullptr;
    }
    if (sharingFcns->isTracked(surfaceInfo->resource, plane)) {
        err.set(CL_INVALID_DX9_RESOURCE_INTEL);
        return nullptr;
    }

    sharingFcns->updateDevice(surfaceInfo->resource);

    D3D9SurfaceDesc surfaceDesc = {};
    sharingFcns->getTexture2dDesc(&surfaceDesc, surfaceInfo->resource);

    if (surfaceDesc.Pool != D3DPOOL_DEFAULT) {
        err.set(CL_INVALID_DX9_RESOURCE_INTEL);
        return nullptr;
    }

    cl_image_format imgFormat = {};
    auto imagePlane = ImagePlane::noPlane;
    findImgFormat(surfaceDesc.Format, imgFormat, plane, imagePlane);

    ze_image_desc_t l0imageDesc{ZE_STRUCTURE_TYPE_IMAGE_DESC};
    l0imageDesc.type = ZE_IMAGE_TYPE_2D;
    l0imageDesc.width = surfaceDesc.Width;
    l0imageDesc.height = surfaceDesc.Height;
    l0imageDesc.depth = 1;

    auto l0imageHandleDesc = createWin32HandleImportDesc(surfaceInfo->shared_handle);
    L0::ze_image_allocation_type_ext_desc_t l0imageAllocationTypeDesc{};
    D3D9Surface *surfaceStaging = nullptr;
    const bool isSharedResource = surfaceInfo->shared_handle != nullptr;
    bool lockable = false;

    if (isSharedResource) {
        l0imageDesc.pNext = &l0imageHandleDesc;
    } else {
        lockable = !(surfaceDesc.Usage & D3DResourceFlags::USAGE_RENDERTARGET) || imagePlane != ImagePlane::noPlane;
        if (!lockable) {
            sharingFcns->createTexture2d(&surfaceStaging, &surfaceDesc, 0u);
        }

        l0imageAllocationTypeDesc.allocationType = NEO::AllocationType::sharedResourceCopy;
        l0imageDesc.pNext = &l0imageAllocationTypeDesc;

        if (imagePlane == ImagePlane::planeU || imagePlane == ImagePlane::planeV || imagePlane == ImagePlane::planeUV) {
            l0imageDesc.width /= 2;
            l0imageDesc.height /= 2;
        }
    }

    ze_image_handle_t baseImageHandle{};
    ze_image_view_planar_ext_desc_t l0imagePlanarDesc{ZE_STRUCTURE_TYPE_IMAGE_VIEW_PLANAR_EXT_DESC};
    if (imagePlane != ImagePlane::noPlane && isSharedResource) {
        switch (static_cast<int>(surfaceDesc.Format)) {
        case MAKEFOURCC('N', 'V', '1', '2'):
            l0imageDesc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_NV12;
            break;
        case MAKEFOURCC('Y', 'V', '1', '2'):
            l0imageDesc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_YV12;
            break;
        default:
            UNRECOVERABLE_IF(true);
            break;
        }

        const auto ret = zeImageCreate(context->getL0ContextHandle(), context->getClDevice()->getL0Handle(), &l0imageDesc, &baseImageHandle);
        if (ret != ZE_RESULT_SUCCESS) {
            err.set(L0ToClResultMapper(ret));
            return nullptr;
        }

        l0imagePlanarDesc.planeIndex = getPlanarViewPlaneIndex(imagePlane);
        l0imagePlanarDesc.pNext = l0imageDesc.pNext;
        l0imageDesc.pNext = &l0imagePlanarDesc;
    }

    ze_image_handle_t imageHandle{};
    const auto ret = createSharedImage(context, l0imageDesc, imgFormat, baseImageHandle, imageHandle);
    if (ret != ZE_RESULT_SUCCESS) {
        if (baseImageHandle != nullptr) {
            zeImageDestroy(baseImageHandle);
        }
        if (surfaceStaging != nullptr) {
            sharingFcns->release(surfaceStaging);
        }
        err.set(L0ToClResultMapper(ret));
        return nullptr;
    }

    auto image = createSharedImageObject(context, flags, imageHandle, baseImageHandle, imgFormat);
    image->setSharingHandler(new D3DSurface(context, surfaceInfo, surfaceStaging, plane, imagePlane, adapterType, isSharedResource, lockable));
    return image;
}

void D3DSurface::copySurfaceData(Image &image, uint32_t rootDeviceIndex, uint32_t lockFlags, bool upload) {
    auto surface = this->lockable ? this->surfaceInfo.resource : this->getSurfaceStaging();
    D3DLOCKED_RECT lockedRect = {};
    this->sharingFunctions->lockRect(surface, &lockedRect, lockFlags);

    auto graphicsAllocation = image.getGraphicsAllocation(rootDeviceIndex);
    auto memoryManager = this->context->getClDevice()->getDevice().getMemoryManager();
    auto gpu = memoryManager->lockResource(graphicsAllocation);
    auto pitch = static_cast<ULONG>(lockedRect.Pitch);
    auto height = static_cast<ULONG>(image.getL0Object()->getImageInfo().imgDesc.imageHeight);
    graphicsAllocation->getDefaultGmm()->resourceCopyBlt(lockedRect.pBits, gpu, pitch, height, upload, this->imagePlane);
    memoryManager->unlockResource(graphicsAllocation);

    this->sharingFunctions->unlockRect(surface);
}

void D3DSurface::synchronizeObject(UpdateData &updateData) {
    this->sharingFunctions->setDevice(this->resourceDevice);
    if (this->sharedResource) {
        if (!this->context->getInteropUserSyncEnabled()) {
            this->sharingFunctions->flushAndWait(this->d3dQuery);
        }
    } else {
        if (!this->lockable) {
            this->sharingFunctions->getRenderTargetData(this->surfaceInfo.resource, this->getSurfaceStaging());
        }
        this->copySurfaceData(*castToObject<Image>(updateData.memObject), updateData.rootDeviceIndex, D3DLOCK_READONLY, true);
        this->sharingFunctions->flushAndWait(this->d3dQuery);
    }
    updateData.synchronizationStatus = SynchronizeStatus::ACQUIRE_SUCCESFUL;
}

void D3DSurface::releaseResource(MemObj *memObject, uint32_t rootDeviceIndex) {
    auto image = castToObject<Image>(memObject);
    if (!image) {
        return;
    }

    this->sharingFunctions->setDevice(this->resourceDevice);
    if (this->sharedResource) {
        return;
    }

    this->copySurfaceData(*image, rootDeviceIndex, 0, false);
    if (!this->lockable) {
        this->sharingFunctions->updateSurface(this->getSurfaceStaging(), this->surfaceInfo.resource);
    }
}

const std::map<const D3DFORMAT, const cl_image_format> D3DSurface::D3DtoClFormatConversions = {
    {D3DFMT_R32F, {CL_R, CL_FLOAT}},
    {D3DFMT_R16F, {CL_R, CL_HALF_FLOAT}},
    {D3DFMT_L16, {CL_R, CL_UNORM_INT16}},
    {D3DFMT_A8, {CL_A, CL_UNORM_INT8}},
    {D3DFMT_L8, {CL_R, CL_UNORM_INT8}},
    {D3DFMT_G32R32F, {CL_RG, CL_FLOAT}},
    {D3DFMT_G16R16F, {CL_RG, CL_HALF_FLOAT}},
    {D3DFMT_G16R16, {CL_RG, CL_UNORM_INT16}},
    {D3DFMT_A8L8, {CL_RG, CL_UNORM_INT8}},
    {D3DFMT_A32B32G32R32F, {CL_RGBA, CL_FLOAT}},
    {D3DFMT_A16B16G16R16F, {CL_RGBA, CL_HALF_FLOAT}},
    {D3DFMT_A16B16G16R16, {CL_RGBA, CL_UNORM_INT16}},
    {D3DFMT_X8B8G8R8, {CL_RGBA, CL_UNORM_INT8}},
    {D3DFMT_A8B8G8R8, {CL_RGBA, CL_UNORM_INT8}},
    {D3DFMT_A8R8G8B8, {CL_BGRA, CL_UNORM_INT8}},
    {D3DFMT_X8R8G8B8, {CL_BGRA, CL_UNORM_INT8}},
    {D3DFMT_YUY2, {CL_YUYV_INTEL, CL_UNORM_INT8}},
    {D3DFMT_UYVY, {CL_UYVY_INTEL, CL_UNORM_INT8}},

    // The specific channel_order for NV12 is selected in findImgFormat
    {static_cast<D3DFORMAT>(MAKEFOURCC('N', 'V', '1', '2')), {CL_R | CL_RG, CL_UNORM_INT8}},
    {static_cast<D3DFORMAT>(MAKEFOURCC('Y', 'V', '1', '2')), {CL_R, CL_UNORM_INT8}},
    {static_cast<D3DFORMAT>(MAKEFOURCC('Y', 'V', 'Y', 'U')), {CL_YVYU_INTEL, CL_UNORM_INT8}},
    {static_cast<D3DFORMAT>(MAKEFOURCC('V', 'Y', 'U', 'Y')), {CL_VYUY_INTEL, CL_UNORM_INT8}}};

const std::vector<D3DFORMAT> D3DSurface::D3DPlane1Formats = {
    static_cast<D3DFORMAT>(MAKEFOURCC('N', 'V', '1', '2')),
    static_cast<D3DFORMAT>(MAKEFOURCC('Y', 'V', '1', '2'))};

const std::vector<D3DFORMAT> D3DSurface::D3DPlane2Formats =
    {static_cast<D3DFORMAT>(MAKEFOURCC('Y', 'V', '1', '2'))};

cl_int D3DSurface::findImgFormat(D3DFORMAT d3dFormat, cl_image_format &imgFormat, cl_uint plane, ImagePlane &imagePlane) {
    imagePlane = ImagePlane::noPlane;
    constexpr cl_image_format unknownFormat = {0, 0};

    auto element = D3DtoClFormatConversions.find(d3dFormat);
    if (element == D3DtoClFormatConversions.end()) {
        imgFormat = unknownFormat;
        return CL_INVALID_IMAGE_FORMAT_DESCRIPTOR;
    }

    imgFormat = element->second;
    switch (static_cast<int>(d3dFormat)) {
    case MAKEFOURCC('N', 'V', '1', '2'):
        switch (plane) {
        case 0:
            imgFormat.image_channel_order = CL_R;
            imagePlane = ImagePlane::planeY;
            return CL_SUCCESS;
        case 1:
            imgFormat.image_channel_order = CL_RG;
            imagePlane = ImagePlane::planeUV;
            return CL_SUCCESS;
        default:
            imgFormat = unknownFormat;
            return CL_INVALID_VALUE;
        }

    case MAKEFOURCC('Y', 'V', '1', '2'):
        switch (plane) {
        case 0:
            imagePlane = ImagePlane::planeY;
            return CL_SUCCESS;

        case 1:
            imagePlane = ImagePlane::planeV;
            return CL_SUCCESS;

        case 2:
            imagePlane = ImagePlane::planeU;
            return CL_SUCCESS;

        default:
            imgFormat = unknownFormat;
            return CL_INVALID_VALUE;
        }
    }

    return plane > 0 ? CL_INVALID_VALUE : CL_SUCCESS;
}

int D3DSurface::validateUpdateData(UpdateData &updateData) {
    return castToObject<Image>(updateData.memObject) ? CL_SUCCESS : CL_INVALID_MEM_OBJECT;
}

} // namespace LEO
} // namespace NEO
