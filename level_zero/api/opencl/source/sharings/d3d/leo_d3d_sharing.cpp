/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/api/opencl/source/sharings/d3d/leo_d3d_sharing.h"

#include "shared/source/helpers/image_plane.h"

#include "level_zero/api/opencl/source/context/leo_context.h"
#include "level_zero/api/opencl/source/helpers/leo_gmm_types_converter.h"
#include "level_zero/api/opencl/source/mem_obj/leo_mem_obj.h"

#include <type_traits>

namespace NEO {
namespace LEO {

bool isFormatWithPlane1(DXGI_FORMAT format) {
    switch (format) {
    case DXGI_FORMAT_NV12:
    case DXGI_FORMAT_P010:
    case DXGI_FORMAT_P016:
    case DXGI_FORMAT_420_OPAQUE:
    case DXGI_FORMAT_NV11:
    case DXGI_FORMAT_P208:
        return true;
    default:
        return false;
    }
}

int getPlanarViewPlaneIndex(ImagePlane imagePlane) {
    return static_cast<int>(GmmTypesConverter::convertPlane(imagePlane)) - 1;
}

template <typename D3D>
D3DSharing<D3D>::D3DSharing(Context *context, D3DResource *resource, D3DResource *resourceStaging, unsigned int subresource, bool sharedResource)
    : context(context), sharingFunctions(context->getSharing<D3DSharingFunctions<D3D>>()), resource(resource), resourceStaging(resourceStaging),
      sharedResource(sharedResource), subresource(subresource) {
    if (this->sharingFunctions) {
        this->sharingFunctions->addRef(resource);
        this->sharingFunctions->createQuery(&this->d3dQuery);
        this->sharingFunctions->createFence(&this->d3dFence);
        this->sharingFunctions->track(resource, subresource);
    }
}

template <typename D3D>
D3DSharing<D3D>::~D3DSharing() {
    if (!this->sharingFunctions) {
        return;
    }
    this->sharingFunctions->untrack(this->resource, this->subresource);
    if (!this->sharedResource) {
        this->sharingFunctions->release(this->resourceStaging);
    }
    this->sharingFunctions->release(this->resource);
    this->sharingFunctions->release(this->d3dQuery);
    this->sharingFunctions->release(this->d3dFence);
}

template <typename D3D>
void D3DSharing<D3D>::waitForD3DWork() {
    if constexpr (std::is_same_v<D3D, D3DTypesHelper::D3D11>) {
        if (this->d3dFence) {
            this->sharingFunctions->signalAndWait(this->d3dFence);
            return;
        }
    }
    this->sharingFunctions->flushAndWait(this->d3dQuery);
}

template <typename D3D>
void D3DSharing<D3D>::synchronizeObject(UpdateData &updateData) {
    std::lock_guard<std::mutex> lock(this->mtx);
    this->sharingFunctions->getDeviceContext(this->d3dQuery);
    if (!this->sharedResource) {
        this->sharingFunctions->copySubresourceRegion(this->resourceStaging, 0, this->resource, this->subresource);
    }
    if (!this->sharedResource || !this->context->getInteropUserSyncEnabled()) {
        this->waitForD3DWork();
    }
    this->sharingFunctions->releaseDeviceContext(this->d3dQuery);

    updateData.synchronizationStatus = SynchronizeStatus::ACQUIRE_SUCCESFUL;
}

template <typename D3D>
void D3DSharing<D3D>::releaseResource(MemObj *memObject, uint32_t rootDeviceIndex) {
    if (this->sharedResource) {
        return;
    }
    std::lock_guard<std::mutex> lock(this->mtx);
    this->sharingFunctions->getDeviceContext(this->d3dQuery);
    this->sharingFunctions->copySubresourceRegion(this->resource, this->subresource, this->resourceStaging, 0);
    if (!this->context->getInteropUserSyncEnabled()) {
        this->sharingFunctions->flushAndWait(this->d3dQuery);
    }
    this->sharingFunctions->releaseDeviceContext(this->d3dQuery);
}

template class D3DSharing<D3DTypesHelper::D3D9>;
template class D3DSharing<D3DTypesHelper::D3D10>;
template class D3DSharing<D3DTypesHelper::D3D11>;

} // namespace LEO
} // namespace NEO
