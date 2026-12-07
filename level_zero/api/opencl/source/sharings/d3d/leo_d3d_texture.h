/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/source/helpers/surface_format_info.h"

#include "level_zero/api/opencl/source/sharings/d3d/leo_d3d_sharing.h"

#include <utility>

namespace NEO {
namespace LEO {

class Context;
class Image;

std::pair<cl_channel_order, cl_channel_type> dxgiToOpenCLImageFormat(DXGI_FORMAT dxgiFormat, ImagePlane plane);

template <typename D3D>
class D3DTexture : public D3DSharing<D3D> {
    using D3DTexture2dDesc = typename D3D::D3DTexture2dDesc;
    using D3DTexture3dDesc = typename D3D::D3DTexture3dDesc;
    using D3DTexture2d = typename D3D::D3DTexture2d;
    using D3DTexture3d = typename D3D::D3DTexture3d;
    using D3DResource = typename D3D::D3DResource;

  public:
    ~D3DTexture() override = default;

    static Image *create2d(Context *context, D3DTexture2d *d3dTexture, cl_mem_flags flags, cl_uint subresource, cl_int *retCode);

    static Image *create3d(Context *context, D3DTexture3d *d3dTexture, cl_mem_flags flags, cl_uint subresource, cl_int *retCode);

  protected:
    D3DTexture(Context *context, D3DResource *d3dTexture, cl_uint subresource, D3DResource *textureStaging, bool sharedResource)
        : D3DSharing<D3D>(context, d3dTexture, textureStaging, subresource, sharedResource) {}
};

} // namespace LEO
} // namespace NEO
