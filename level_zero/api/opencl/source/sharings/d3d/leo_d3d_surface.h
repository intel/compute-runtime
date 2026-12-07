/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "level_zero/api/opencl/source/helpers/leo_properties_helper.h"
#include "level_zero/api/opencl/source/sharings/d3d/leo_d3d_sharing.h"

#include "CL/cl_dx9_media_sharing.h"

#include <map>

struct ErrorCodeHelper;
namespace NEO {
namespace LEO {

class Image;
class Context;

class D3DSurface : public D3DSharing<D3DTypesHelper::D3D9> {
    using D3D9SurfaceDesc = D3DTypesHelper::D3D9::D3DTexture2dDesc;
    using D3D9Surface = D3DTypesHelper::D3D9::D3DTexture2d;
    using D3DDevice = D3DTypesHelper::D3D9::D3DDevice;

  public:
    static Image *create(Context *context, cl_dx9_surface_info_khr *surfaceInfo, cl_mem_flags flags,
                         cl_dx9_media_adapter_type_khr adapterType, cl_uint plane, cl_int *retCode);
    static const std::map<const D3DFORMAT, const cl_image_format> D3DtoClFormatConversions;
    static const std::vector<D3DFORMAT> D3DPlane1Formats;
    static const std::vector<D3DFORMAT> D3DPlane2Formats;
    static cl_int findImgFormat(D3DFORMAT d3dFormat, cl_image_format &imgFormat, cl_uint plane, ImagePlane &imagePlane);
    void synchronizeObject(UpdateData &updateData) override;
    void releaseResource(MemObj *memObject, uint32_t rootDeviceIndex) override;
    int validateUpdateData(UpdateData &updateData) override;

    cl_dx9_surface_info_khr &getSurfaceInfo() { return this->surfaceInfo; }
    cl_dx9_media_adapter_type_khr &getAdapterType() { return this->adapterType; }
    cl_uint &getPlane() { return this->getSubresource(); }

    ~D3DSurface() override = default;
    const bool lockable = false;

  protected:
    D3DSurface(Context *context, cl_dx9_surface_info_khr *surfaceInfo, D3D9Surface *surfaceStaging, cl_uint plane,
               ImagePlane imagePlane, cl_dx9_media_adapter_type_khr adapterType, bool sharedResource, bool lockable);

    D3D9Surface *getSurfaceStaging() const { return static_cast<D3D9Surface *>(this->resourceStaging); }
    void copySurfaceData(Image &image, uint32_t rootDeviceIndex, uint32_t lockFlags, bool upload);

    cl_dx9_media_adapter_type_khr adapterType = 0u;
    cl_dx9_surface_info_khr surfaceInfo = {};
    ImagePlane imagePlane;

    D3DDevice *resourceDevice = nullptr;
};

} // namespace LEO
} // namespace NEO
