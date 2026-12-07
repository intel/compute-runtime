/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/source/helpers/debug_helpers.h"
#include "shared/source/utilities/mockable_virtual_defaults.h"

#include "level_zero/api/opencl/source/context/leo_context.h"
#include "level_zero/api/opencl/source/sharings/leo_sharing.h"

#if __clang__
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wignored-pragma-intrinsic"
#pragma clang diagnostic ignored "-Wpragma-pack"
#pragma clang diagnostic ignored "-Wignored-attributes"
#pragma clang diagnostic ignored "-Wmacro-redefined"
#pragma clang diagnostic ignored "-Wcomment"
#endif

#include <d3d10_1.h>

#include <CL/cl.h>
#include <d3d11_4.h>
#include <d3d9.h>

#include <algorithm>

#if __clang__
#pragma clang diagnostic pop
#endif

#include <map>
#include <vector>

namespace NEO {
namespace LEO {

namespace D3DTypesHelper {
struct D3D9 {
    using D3DDevice = IDirect3DDevice9;
    using D3DQuery = IDirect3DQuery9;
    using D3DFence = IUnknown;
    using D3DQueryDesc = D3DQUERYTYPE;
    using D3DResource = IDirect3DResource9;
    struct D3DBufferDesc {};
    using D3DBufferObj = void *;
    using D3DTexture2dDesc = D3DSURFACE_DESC;
    struct D3DTexture3dDesc {};
    using D3DTexture2d = IDirect3DSurface9;
    struct D3DTexture3d {};
};
struct D3D10 {
    using D3DDevice = ID3D10Device;
    using D3DQuery = ID3D10Query;
    using D3DFence = IUnknown;
    using D3DQueryDesc = D3D10_QUERY_DESC;
    using D3DResource = ID3D10Resource;
    using D3DBufferDesc = D3D10_BUFFER_DESC;
    using D3DBufferObj = ID3D10Buffer;
    using D3DTexture2dDesc = D3D10_TEXTURE2D_DESC;
    using D3DTexture3dDesc = D3D10_TEXTURE3D_DESC;
    using D3DTexture2d = ID3D10Texture2D;
    using D3DTexture3d = ID3D10Texture3D;
};
struct D3D11 {
    using D3DDevice = ID3D11Device;
    using D3DQuery = ID3D11Query;
    using D3DFence = ID3D11Fence;
    using D3DQueryDesc = D3D11_QUERY_DESC;
    using D3DResource = ID3D11Resource;
    using D3DBufferDesc = D3D11_BUFFER_DESC;
    using D3DBufferObj = ID3D11Buffer;
    using D3DTexture2dDesc = D3D11_TEXTURE2D_DESC;
    using D3DTexture3dDesc = D3D11_TEXTURE3D_DESC;
    using D3DTexture2d = ID3D11Texture2D;
    using D3DTexture3d = ID3D11Texture3D;
};
} // namespace D3DTypesHelper

enum D3DResourceFlags {
    USAGE_RENDERTARGET = 1,
    MISC_SHARED = 2,
    MISC_SHARED_KEYEDMUTEX = 256,
    MISC_SHARED_NTHANDLE = 2048
};

template <typename D3D>
class D3DSharingFunctions : public SharingFunctions {
    using D3DDevice = typename D3D::D3DDevice;
    using D3DQuery = typename D3D::D3DQuery;
    using D3DFence = typename D3D::D3DFence;
    using D3DQueryDesc = typename D3D::D3DQueryDesc;
    using D3DResource = typename D3D::D3DResource;
    using D3DBufferDesc = typename D3D::D3DBufferDesc;
    using D3DBufferObj = typename D3D::D3DBufferObj;
    using D3DTexture2dDesc = typename D3D::D3DTexture2dDesc;
    using D3DTexture3dDesc = typename D3D::D3DTexture3dDesc;
    using D3DTexture2d = typename D3D::D3DTexture2d;
    using D3DTexture3d = typename D3D::D3DTexture3d;

  public:
    using GetDxgiDescFcn = void (*)(DXGI_ADAPTER_DESC *dxgiDesc, IDXGIAdapter *adapter, D3DDevice *device);

    D3DSharingFunctions(D3DDevice *d3dDevice) : d3dDevice(d3dDevice) {
        this->trackedResources.reserve(128);
    }

    static const uint32_t sharingId;

    static void getDxgiDesc(DXGI_ADAPTER_DESC *dxgiDesc, IDXGIAdapter *adapter, D3DDevice *device) {
        if (adapter) {
            adapter->AddRef();
        } else {
            IDXGIDevice *dxgiDevice = nullptr;
            device->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void **>(&dxgiDevice));
            dxgiDevice->GetAdapter(&adapter);
            dxgiDevice->Release();
        }
        adapter->GetDesc(dxgiDesc);
        adapter->Release();
    }

    MOCKABLE_VIRTUAL void createQuery(D3DQuery **query);
    MOCKABLE_VIRTUAL void createFence(D3DFence **fence);
    MOCKABLE_VIRTUAL void createBuffer(D3DBufferObj **buffer, unsigned int width);
    MOCKABLE_VIRTUAL void createTexture2d(D3DTexture2d **texture, D3DTexture2dDesc *desc, cl_uint subresource);
    MOCKABLE_VIRTUAL void createTexture3d(D3DTexture3d **texture, D3DTexture3dDesc *desc, cl_uint subresource);
    MOCKABLE_VIRTUAL void getBufferDesc(D3DBufferDesc *bufferDesc, D3DBufferObj *buffer);
    MOCKABLE_VIRTUAL void getTexture2dDesc(D3DTexture2dDesc *textureDesc, D3DTexture2d *texture) {
        texture->GetDesc(textureDesc);
    }
    MOCKABLE_VIRTUAL void getTexture3dDesc(D3DTexture3dDesc *textureDesc, D3DTexture3d *texture);
    MOCKABLE_VIRTUAL void getSharedHandle(D3DResource *resource, void **handle);
    MOCKABLE_VIRTUAL void getSharedNTHandle(D3DResource *resource, void **handle);
    MOCKABLE_VIRTUAL void addRef(D3DResource *resource) {
        resource->AddRef();
    }
    MOCKABLE_VIRTUAL void release(IUnknown *resource) {
        if (resource) {
            resource->Release();
        }
    }
    MOCKABLE_VIRTUAL void copySubresourceRegion(D3DResource *dst, cl_uint dstSubresource,
                                                D3DResource *src, cl_uint srcSubresource);
    MOCKABLE_VIRTUAL void flushAndWait(D3DQuery *query);
    MOCKABLE_VIRTUAL void signalAndWait(D3DFence *fence);
    MOCKABLE_VIRTUAL void getDeviceContext(D3DQuery *query);
    MOCKABLE_VIRTUAL void releaseDeviceContext(D3DQuery *query);
    MOCKABLE_VIRTUAL void lockRect(D3DTexture2d *d3dResource, D3DLOCKED_RECT *lockedRect, uint32_t flags);
    MOCKABLE_VIRTUAL void unlockRect(D3DTexture2d *d3dResource);
    MOCKABLE_VIRTUAL void getRenderTargetData(D3DTexture2d *renderTarget, D3DTexture2d *dstSurface);
    MOCKABLE_VIRTUAL void updateSurface(D3DTexture2d *src, D3DTexture2d *dst);
    MOCKABLE_VIRTUAL void updateDevice(D3DResource *resource) {
        resource->GetDevice(&this->d3dDevice);
    }
    MOCKABLE_VIRTUAL bool checkFormatSupport(DXGI_FORMAT format, UINT *pFormat);
    MOCKABLE_VIRTUAL bool memObjectFormatSupport(cl_mem_object_type object, UINT format);

    MOCKABLE_VIRTUAL cl_int validateFormatSupport(DXGI_FORMAT format, cl_mem_object_type type);

    bool isTracked(D3DResource *resource, cl_uint subresource) const {
        return std::find(this->trackedResources.begin(), this->trackedResources.end(), std::make_pair(resource, subresource)) != this->trackedResources.end();
    }

    void track(D3DResource *resource, cl_uint subresource) {
        this->trackedResources.emplace_back(resource, subresource);
    }

    void untrack(D3DResource *resource, cl_uint subresource) {
        auto element = std::find(this->trackedResources.begin(), this->trackedResources.end(), std::make_pair(resource, subresource));
        DEBUG_BREAK_IF(element == this->trackedResources.end());
        this->trackedResources.erase(element);
    }

    void setDevice(D3DDevice *d3dDevice) { this->d3dDevice = d3dDevice; }
    D3DDevice *getDevice() const { return this->d3dDevice; }

    void fillCreateBufferDesc(D3DBufferDesc &desc, unsigned int width);
    void fillCreateTexture2dDesc(D3DTexture2dDesc &desc, D3DTexture2dDesc *srcDesc, cl_uint subresource);
    void fillCreateTexture3dDesc(D3DTexture3dDesc &desc, D3DTexture3dDesc *srcDesc, cl_uint subresource);

    std::vector<DXGI_FORMAT> &retrieveTextureFormats(cl_mem_object_type imageType, cl_uint plane);

  protected:
    D3DDevice *d3dDevice = nullptr;
    ID3D11DeviceContext *d3d11DeviceContext = nullptr;

    std::vector<DXGI_FORMAT> dxgiNoFormats;
    std::vector<std::pair<D3DResource *, cl_uint>> trackedResources;
    std::map<cl_mem_object_type, std::vector<DXGI_FORMAT>> textureFormatCache;
    std::map<cl_mem_object_type, std::vector<DXGI_FORMAT>> textureFormatPlane1Cache;
};

template <typename D3D>
inline cl_int getSupportedDXTextureFormats(cl_context context, cl_mem_object_type imageType, cl_uint plane,
                                           cl_uint numEntries, DXGI_FORMAT *formats, cl_uint *numImageFormats) {
    auto pContext = castToObject<Context>(context);
    if (!pContext) {
        return CL_INVALID_CONTEXT;
    }

    auto pSharing = pContext->getSharing<D3DSharingFunctions<D3D>>();
    if (!pSharing) {
        return CL_INVALID_CONTEXT;
    }

    size_t numberOfFormats = 0;
    if (plane <= 1) {
        const auto &supportedFormats = pSharing->retrieveTextureFormats(imageType, plane);
        numberOfFormats = supportedFormats.size();

        if (formats != nullptr) {
            std::copy_n(supportedFormats.begin(), std::min(static_cast<size_t>(numEntries), numberOfFormats), formats);
        }
    }

    if (numImageFormats) {
        *numImageFormats = static_cast<cl_uint>(numberOfFormats);
    }
    return CL_SUCCESS;
}

} // namespace LEO
} // namespace NEO
