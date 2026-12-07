/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "level_zero/api/opencl/source/os_interface/windows/leo_d3d_sharing_functions.h"
#include "level_zero/api/opencl/source/sharings/leo_sharing.h"

#include <mutex>

namespace NEO {
enum class ImagePlane;
namespace LEO {

class Context;

bool isFormatWithPlane1(DXGI_FORMAT format);
int getPlanarViewPlaneIndex(ImagePlane imagePlane);

template <typename D3D>
class D3DSharing : public SharingHandler {
    using D3DQuery = typename D3D::D3DQuery;
    using D3DFence = typename D3D::D3DFence;
    using D3DResource = typename D3D::D3DResource;

  public:
    D3DSharing(Context *context, D3DResource *resource, D3DResource *resourceStaging, unsigned int subresource, bool sharedResource);

    ~D3DSharing() override;

    void synchronizeObject(UpdateData &updateData) override;
    void releaseResource(MemObj *memObject, uint32_t rootDeviceIndex) override;

    D3DResource **getResourceHandler() { return &this->resource; }
    unsigned int &getSubresource() { return this->subresource; }
    D3DQuery *getQuery() const { return this->d3dQuery; }
    D3DFence *getFence() const { return this->d3dFence; }
    bool isSharedResource() const { return this->sharedResource; }

  protected:
    void waitForD3DWork();

    Context *context = nullptr;
    D3DSharingFunctions<D3D> *sharingFunctions = nullptr;
    D3DResource *resource = nullptr;
    D3DResource *resourceStaging = nullptr;
    D3DQuery *d3dQuery = nullptr;
    D3DFence *d3dFence = nullptr;
    bool sharedResource = false;
    unsigned int subresource = 0;
    std::mutex mtx;
};

} // namespace LEO
} // namespace NEO
