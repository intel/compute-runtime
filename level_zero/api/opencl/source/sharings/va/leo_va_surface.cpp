/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/api/opencl/source/sharings/va/leo_va_surface.h"

#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/helpers/debug_helpers.h"
#include "shared/source/helpers/get_info.h"
#include "shared/source/os_interface/linux/sys_calls.h"

#include "level_zero/api/opencl/extensions/public/cl_ext_private.h"
#include "level_zero/api/opencl/source/cl_device/leo_cl_device.h"
#include "level_zero/api/opencl/source/context/leo_context.h"
#include "level_zero/api/opencl/source/helpers/l0_to_cl_return_types_mapper.h"
#include "level_zero/api/opencl/source/l0_dispatch/leo_l0_dispatch.h"
#include "level_zero/api/opencl/source/mem_obj/leo_image.h"

#include <optional>
#include <va/va_drmcommon.h>

namespace NEO {
namespace LEO {

namespace {

struct SharedSurfaceInfo {
    uint32_t imageFourcc = 0;
    uint32_t imageWidth = 0;
    uint32_t imageHeight = 0;
    VAImageID imageId = VA_INVALID_ID;
    unsigned int sharedHandle = 0;
    cl_channel_order channelOrder = CL_RG;
    cl_channel_type channelType = CL_UNORM_INT8;
};

bool isSupportedPlanarFormat(uint32_t imageFourcc) {
    switch (imageFourcc) {
    case VA_FOURCC_P010:
    case VA_FOURCC_P016:
    case VA_FOURCC_RGBP:
    case VA_FOURCC_NV12:
        return true;
    default:
        return false;
    }
}

bool isSupportedSurface(uint32_t imageFourcc, cl_uint plane) {
    if (isSupportedPlanarFormat(imageFourcc)) {
        return true;
    }
    return plane == 0 && VASurface::isSupportedPackedFormat(imageFourcc);
}

VAStatus getSurfaceDescription(SharedSurfaceInfo &surfaceInfo, VASharingFunctions *sharingFunctions, VASurfaceID *surface, cl_uint plane) {
    VADRMPRIMESurfaceDescriptor vaDrmPrimeSurfaceDesc = {};
    auto vaStatus = sharingFunctions->exportSurfaceHandle(*surface,
                                                          VA_SURFACE_ATTRIB_MEM_TYPE_DRM_PRIME_2,
                                                          VA_EXPORT_SURFACE_READ_WRITE | VA_EXPORT_SURFACE_SEPARATE_LAYERS,
                                                          &vaDrmPrimeSurfaceDesc);
    if (VA_STATUS_SUCCESS == vaStatus) {
        surfaceInfo.imageWidth = vaDrmPrimeSurfaceDesc.width;
        surfaceInfo.imageHeight = vaDrmPrimeSurfaceDesc.height;
        surfaceInfo.imageFourcc = vaDrmPrimeSurfaceDesc.fourcc;
        surfaceInfo.sharedHandle = vaDrmPrimeSurfaceDesc.objects[0].fd;

        if (!isSupportedSurface(surfaceInfo.imageFourcc, plane)) {
            SysCalls::close(vaDrmPrimeSurfaceDesc.objects[0].fd);
            return VA_STATUS_ERROR_INVALID_PARAMETER;
        }
        return vaStatus;
    }

    VAImage vaImage = {};
    vaStatus = sharingFunctions->deriveImage(*surface, &vaImage);
    if (vaStatus != VA_STATUS_SUCCESS) {
        return vaStatus;
    }

    surfaceInfo.imageId = vaImage.image_id;
    surfaceInfo.imageWidth = vaImage.width;
    surfaceInfo.imageHeight = vaImage.height;
    surfaceInfo.imageFourcc = vaImage.format.fourcc;

    if (!isSupportedSurface(surfaceInfo.imageFourcc, plane)) {
        return VA_STATUS_ERROR_INVALID_PARAMETER;
    }

    return sharingFunctions->extGetSurfaceHandle(surface, &surfaceInfo.sharedHandle);
}

void applyPlanarOptions(SharedSurfaceInfo &sharedSurfaceInfo, cl_uint plane) {
    const bool isRGBPFormat = VASurface::isSupportedFourCCThreePlaneFormat(sharedSurfaceInfo.imageFourcc);

    switch (plane) {
    case 0:
        sharedSurfaceInfo.channelOrder = CL_R;
        break;
    case 1:
        sharedSurfaceInfo.channelOrder = isRGBPFormat ? CL_R : CL_RG;
        break;
    case 2:
        UNRECOVERABLE_IF(!isRGBPFormat);
        sharedSurfaceInfo.channelOrder = CL_R;
        break;
    default:
        UNRECOVERABLE_IF(true);
    }

    if (sharedSurfaceInfo.imageFourcc == VA_FOURCC_P010 || sharedSurfaceInfo.imageFourcc == VA_FOURCC_P016) {
        sharedSurfaceInfo.channelType = CL_UNORM_INT16;
    }
}

void applyPackedOptions(SharedSurfaceInfo &sharedSurfaceInfo) {
    switch (sharedSurfaceInfo.imageFourcc) {
    case VA_FOURCC_Y210:
        sharedSurfaceInfo.channelType = CL_UNORM_INT16;
        sharedSurfaceInfo.channelOrder = CL_RGBA;
        break;
    case VA_FOURCC_ARGB:
        sharedSurfaceInfo.channelType = CL_UNORM_INT8;
        sharedSurfaceInfo.channelOrder = CL_RGBA;
        break;
    default:
        sharedSurfaceInfo.channelType = CL_UNORM_INT8;
        sharedSurfaceInfo.channelOrder = CL_YUYV_INTEL;
        break;
    }
}

std::optional<ze_image_format_layout_t> getPlanarViewLayout(uint32_t imageFourcc) {
    switch (imageFourcc) {
    case VA_FOURCC_P010:
        return ZE_IMAGE_FORMAT_LAYOUT_P010;
    case VA_FOURCC_P016:
        return ZE_IMAGE_FORMAT_LAYOUT_P016;
    case VA_FOURCC_RGBP:
        return ZE_IMAGE_FORMAT_LAYOUT_RGBP;
    case VA_FOURCC_NV12:
        return ZE_IMAGE_FORMAT_LAYOUT_NV12;
    case VA_FOURCC_YUY2:
        return ZE_IMAGE_FORMAT_LAYOUT_YUY2;
    case VA_FOURCC_Y210:
        return ZE_IMAGE_FORMAT_LAYOUT_Y210;
    default:
        return std::nullopt;
    }
}

} // namespace

bool VASurface::isSupportedPackedFormat(uint32_t fourcc) {
    switch (fourcc) {
    case VA_FOURCC_YUY2:
    case VA_FOURCC_Y210:
    case VA_FOURCC_ARGB:
        return true;
    default:
        return false;
    }
}

bool VASurface::isSupportedFourCCTwoPlaneFormat(uint32_t fourcc) {
    return fourcc == VA_FOURCC_NV12 || fourcc == VA_FOURCC_P010 || fourcc == VA_FOURCC_P016;
}

bool VASurface::isSupportedFourCCThreePlaneFormat(uint32_t fourcc) {
    return debugManager.flags.EnableExtendedVaFormats.get() && fourcc == VA_FOURCC_RGBP;
}

Image *VASurface::createSharedVaSurface(Context *context, VASharingFunctions *sharingFunctions,
                                        cl_mem_flags flags, VASurfaceID *surface,
                                        cl_uint plane, cl_int *errcodeRet) {
    ErrorCodeHelper errorCode(errcodeRet, CL_SUCCESS);

    SharedSurfaceInfo sharedSurfaceInfo{};

    {
        std::lock_guard<std::mutex> lock(sharingFunctions->mutex);

        const auto result = getSurfaceDescription(sharedSurfaceInfo, sharingFunctions, surface, plane);
        if (VA_INVALID_ID != sharedSurfaceInfo.imageId) {
            sharingFunctions->destroyImage(sharedSurfaceInfo.imageId);
        }
        if (result != VA_STATUS_SUCCESS) {
            errorCode.set(static_cast<cl_int>(result));
            return nullptr;
        }
    }

    auto l0imageHandleDesc = createOpaqueFdImportDesc(sharedSurfaceInfo.sharedHandle);

    ze_image_desc_t l0imageDesc{ZE_STRUCTURE_TYPE_IMAGE_DESC};
    l0imageDesc.pNext = &l0imageHandleDesc;
    l0imageDesc.type = ZE_IMAGE_TYPE_2D;
    l0imageDesc.width = sharedSurfaceInfo.imageWidth;
    l0imageDesc.height = sharedSurfaceInfo.imageHeight;
    l0imageDesc.depth = 1;

    const auto viewLayout = getPlanarViewLayout(sharedSurfaceInfo.imageFourcc);
    const bool needsView = viewLayout.has_value();

    auto hContext = context->getL0ContextHandle();
    auto hDevice = context->getClDevice()->getL0Handle();

    ze_image_handle_t baseImageHandle{};
    ze_image_view_planar_ext_desc_t l0imagePlanarDesc{ZE_STRUCTURE_TYPE_IMAGE_VIEW_PLANAR_EXT_DESC};

    if (needsView) {
        l0imageDesc.format.layout = *viewLayout;
        const auto ret = zeImageCreate(hContext, hDevice, &l0imageDesc, &baseImageHandle);
        if (ret != ZE_RESULT_SUCCESS) {
            SysCalls::close(static_cast<int>(sharedSurfaceInfo.sharedHandle));
            errorCode.set(L0ToClResultMapper(ret));
            return nullptr;
        }

        l0imagePlanarDesc.planeIndex = plane;
        l0imageDesc.pNext = &l0imagePlanarDesc;
    }

    if (isSupportedPlanarFormat(sharedSurfaceInfo.imageFourcc)) {
        applyPlanarOptions(sharedSurfaceInfo, plane);
    } else {
        applyPackedOptions(sharedSurfaceInfo);
    }

    const cl_image_format imgFormat = {sharedSurfaceInfo.channelOrder, sharedSurfaceInfo.channelType};
    ze_image_handle_t imageHandle{};
    const auto ret = createSharedImage(context, l0imageDesc, imgFormat, baseImageHandle, imageHandle);
    if (ret != ZE_RESULT_SUCCESS) {
        if (!needsView) {
            SysCalls::close(static_cast<int>(sharedSurfaceInfo.sharedHandle));
        }
        errorCode.set(L0ToClResultMapper(ret));
        return nullptr;
    }

    auto image = createSharedImageObject(context, flags, imageHandle, baseImageHandle, imgFormat);
    image->setSharingHandler(new VASurface(sharingFunctions, *surface, context->getInteropUserSyncEnabled()));

    return image;
}

void VASurface::synchronizeObject(UpdateData &updateData) {
    updateData.synchronizationStatus = SynchronizeStatus::ACQUIRE_SUCCESFUL;
    if (!this->interopUserSync && this->sharingFunctions->syncSurface(this->surfaceId) != VA_STATUS_SUCCESS) {
        updateData.synchronizationStatus = SYNCHRONIZE_ERROR;
    }
}

void VASurface::getMemObjectInfo(size_t &paramValueSize, void *&paramValue) {
    paramValueSize = sizeof(this->surfaceIdPtr);
    paramValue = &this->surfaceIdPtr;
}

bool VASurface::validate(cl_mem_flags flags, cl_uint plane) {
    switch (flags) {
    case CL_MEM_READ_ONLY:
    case CL_MEM_WRITE_ONLY:
    case CL_MEM_READ_WRITE:
    case CL_MEM_READ_ONLY | CL_MEM_ACCESS_FLAGS_UNRESTRICTED_INTEL:
    case CL_MEM_ACCESS_FLAGS_UNRESTRICTED_INTEL:
        break;
    default:
        return false;
    }
    return plane <= 1 || debugManager.flags.EnableExtendedVaFormats.get();
}

} // namespace LEO
} // namespace NEO
