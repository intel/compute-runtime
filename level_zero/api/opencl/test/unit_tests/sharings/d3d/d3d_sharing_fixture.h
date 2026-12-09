/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/test/common/test_macros/mock_method_macros.h"

#include "level_zero/api/opencl/source/os_interface/windows/leo_d3d_sharing_functions.h"
#include "level_zero/api/opencl/test/common/fixtures/leo_context_fixture.h"

#include <vector>

namespace NEO {
namespace LEO {
namespace ult {

template <typename D3D>
class MockD3DSharingFunctions : public D3DSharingFunctions<D3D> {
    using D3DDevice = typename D3D::D3DDevice;
    using D3DQuery = typename D3D::D3DQuery;
    using D3DFence = typename D3D::D3DFence;
    using D3DResource = typename D3D::D3DResource;
    using D3DBufferDesc = typename D3D::D3DBufferDesc;
    using D3DBufferObj = typename D3D::D3DBufferObj;
    using D3DTexture2dDesc = typename D3D::D3DTexture2dDesc;
    using D3DTexture3dDesc = typename D3D::D3DTexture3dDesc;
    using D3DTexture2d = typename D3D::D3DTexture2d;
    using D3DTexture3d = typename D3D::D3DTexture3d;

  public:
    using BaseClass = D3DSharingFunctions<D3D>;

    MockD3DSharingFunctions() : BaseClass(reinterpret_cast<D3DDevice *>(0x1)) {}

    void createQuery(D3DQuery **query) override {
        createQueryCalled++;
        *query = queryToReturn;
    }

    void createFence(D3DFence **fence) override {
        createFenceCalled++;
        *fence = fenceToReturn;
    }

    void createBuffer(D3DBufferObj **buffer, unsigned int width) override {
        *buffer = bufferStagingToReturn;
    }

    void createTexture2d(D3DTexture2d **texture, D3DTexture2dDesc *desc, cl_uint subresource) override {
        createTexture2dCalled++;
        *texture = texture2dStagingToReturn;
    }

    void createTexture3d(D3DTexture3d **texture, D3DTexture3dDesc *desc, cl_uint subresource) override {
        createTexture3dCalled++;
        *texture = texture3dStagingToReturn;
    }

    void getBufferDesc(D3DBufferDesc *bufferDesc, D3DBufferObj *buffer) override {
        *bufferDesc = bufferDescToReturn;
    }

    void getTexture2dDesc(D3DTexture2dDesc *textureDesc, D3DTexture2d *texture) override {
        *textureDesc = texture2dDescToReturn;
    }

    void getTexture3dDesc(D3DTexture3dDesc *textureDesc, D3DTexture3d *texture) override {
        *textureDesc = texture3dDescToReturn;
    }

    void getSharedHandle(D3DResource *resource, void **handle) override {
        *handle = reinterpret_cast<void *>(0x400);
    }

    void addRef(D3DResource *resource) override {}

    void release(IUnknown *resource) override {
        releasedResources.push_back(resource);
    }

    void copySubresourceRegion(D3DResource *dst, cl_uint dstSubresource, D3DResource *src, cl_uint srcSubresource) override {
        copySubresourceRegionCalled++;
    }

    void updateDevice(D3DResource *resource) override {}

    bool checkFormatSupport(DXGI_FORMAT format, UINT *pFormat) override {
        *pFormat = formatSupportToReturn;
        return true;
    }

    ADDMETHOD(validateFormatSupport, cl_int, true, CL_SUCCESS, (DXGI_FORMAT format, cl_mem_object_type type), (format, type));
    ADDMETHOD_NOBASE_VOIDRETURN(flushAndWait, (D3DQuery * query));
    ADDMETHOD_NOBASE_VOIDRETURN(signalAndWait, (D3DFence * fence));
    ADDMETHOD_NOBASE_VOIDRETURN(getDeviceContext, (D3DQuery * query));
    ADDMETHOD_NOBASE_VOIDRETURN(releaseDeviceContext, (D3DQuery * query));

    D3DQuery *queryToReturn = nullptr;
    D3DFence *fenceToReturn = nullptr;
    D3DBufferObj *bufferStagingToReturn = reinterpret_cast<D3DBufferObj *>(0x500);
    D3DTexture2d *texture2dStagingToReturn = reinterpret_cast<D3DTexture2d *>(0x200);
    D3DTexture3d *texture3dStagingToReturn = reinterpret_cast<D3DTexture3d *>(0x300);
    D3DBufferDesc bufferDescToReturn = {};
    D3DTexture2dDesc texture2dDescToReturn = {};
    D3DTexture3dDesc texture3dDescToReturn = {};
    UINT formatSupportToReturn = D3D11_FORMAT_SUPPORT_TEXTURE2D | D3D11_FORMAT_SUPPORT_TEXTURE3D;

    uint32_t createQueryCalled = 0u;
    uint32_t createFenceCalled = 0u;
    uint32_t createTexture2dCalled = 0u;
    uint32_t createTexture3dCalled = 0u;
    uint32_t copySubresourceRegionCalled = 0u;
    std::vector<IUnknown *> releasedResources;
};

template <typename D3D, typename CapturingContextT>
struct D3DCreateTest : public LeoContextFixture<CapturingContextT> {
    void SetUp() override {
        LeoContextFixture<CapturingContextT>::SetUp();
        sharingFcns = new MockD3DSharingFunctions<D3D>();
        sharingFcns->validateFormatSupportCallBase = false;
        this->leoContext->registerSharing(sharingFcns);
    }

    MockD3DSharingFunctions<D3D> *sharingFcns = nullptr;
};

} // namespace ult
} // namespace LEO
} // namespace NEO
