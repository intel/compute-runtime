/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/helpers/image_plane.h"

#include "level_zero/api/opencl/source/context/leo_context.h"
#include "level_zero/api/opencl/source/mem_obj/leo_image.h"
#include "level_zero/api/opencl/source/sharings/leo_sharing.h"
#include "level_zero/core/source/image/image_imp.h"

#ifdef LIBVA
#include "CL/cl_va_api_media_sharing_intel.h"
#endif

void NEO::LEO::MemObj::getOsSpecificMemObjectInfo(const cl_mem_info &paramName, size_t *srcParamSize, void **srcParam) {
    switch (paramName) {
#ifdef LIBVA
    case CL_MEM_VA_API_MEDIA_SURFACE_INTEL:
        peekSharingHandler()->getMemObjectInfo(*srcParamSize, *srcParam);
        break;
#endif
    default:
        break;
    }
}

void NEO::LEO::Image::getOsSpecificImageInfo(const cl_image_info &paramName, size_t *srcParamSize, void **srcParam) {
    switch (paramName) {
#ifdef LIBVA
    case CL_IMAGE_VA_API_PLANE_INTEL: {
        auto imagePlane = static_cast<L0::ImageImp *>(L0::Image::fromHandle(this->imageHandle))->getImageInfo().plane;
        this->mediaPlane = (imagePlane == NEO::ImagePlane::noPlane) ? 0u : static_cast<cl_uint>(imagePlane) - 1u;
        *srcParamSize = sizeof(cl_uint);
        *srcParam = &this->mediaPlane;
        break;
    }
#endif
    default:
        break;
    }
}

const void *NEO::LEO::Context::getOsContextInfo(cl_context_info paramName, size_t &srcParamSize) const {
    return nullptr;
}
