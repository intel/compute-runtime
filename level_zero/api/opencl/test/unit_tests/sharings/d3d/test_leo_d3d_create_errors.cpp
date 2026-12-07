/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/common/test_macros/test.h"

#include "level_zero/api/opencl/source/cl_device/leo_cl_device.h"
#include "level_zero/api/opencl/source/context/leo_context.h"
#include "level_zero/api/opencl/source/os_interface/windows/leo_d3d_sharing_functions.h"
#include "level_zero/api/opencl/source/sharings/d3d/leo_d3d_buffer.h"
#include "level_zero/api/opencl/source/sharings/d3d/leo_d3d_surface.h"
#include "level_zero/api/opencl/source/sharings/d3d/leo_d3d_texture.h"
#include "level_zero/api/opencl/test/common/fixtures/capturing_context.h"
#include "level_zero/api/opencl/test/common/fixtures/image_destroy_fixture.h"
#include "level_zero/api/opencl/test/common/fixtures/ocl_fixture.h"

#include "CL/cl.h"

#include <memory>
#include <vector>

namespace NEO {
namespace LEO {
namespace ult {

struct ViewFailingL0Image : public DestroyCountingL0Image {
    explicit ViewFailingL0Image(uint32_t &destroyCount) : DestroyCountingL0Image(nullptr, destroyCount) {}

    ze_result_t createView(L0::Device *device, const ze_image_desc_t *desc, ze_image_handle_t *pImage) override {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }
};

struct ViewFailingImageContext : public ImageDescCapturingContext {
    using ImageDescCapturingContext::ImageDescCapturingContext;

    ze_result_t createImage(ze_device_handle_t hDevice, const ze_image_desc_t *desc, ze_image_handle_t *phImage) override {
        if (!createImageSucceeds) {
            return ImageDescCapturingContext::createImage(hDevice, desc, phImage);
        }
        *phImage = (new ViewFailingL0Image(baseImageDestroyCount))->toHandle();
        return ZE_RESULT_SUCCESS;
    }

    bool createImageSucceeds = false;
    uint32_t baseImageDestroyCount = 0u;
};

class MockD3D11SharingFunctions : public D3DSharingFunctions<D3DTypesHelper::D3D11> {
  public:
    MockD3D11SharingFunctions() : D3DSharingFunctions<D3DTypesHelper::D3D11>(reinterpret_cast<ID3D11Device *>(0x1)) {}

    void getBufferDesc(D3D11_BUFFER_DESC *bufferDesc, ID3D11Buffer *buffer) override {
        *bufferDesc = bufferDescToReturn;
    }

    void createBuffer(ID3D11Buffer **buffer, unsigned int width) override {
        *buffer = bufferStagingToReturn;
    }

    void getTexture2dDesc(D3D11_TEXTURE2D_DESC *textureDesc, ID3D11Texture2D *texture) override {
        *textureDesc = texture2dDescToReturn;
    }

    void createTexture2d(ID3D11Texture2D **texture, D3D11_TEXTURE2D_DESC *desc, cl_uint subresource) override {
        *texture = textureStagingToReturn;
    }

    cl_int validateFormatSupport(DXGI_FORMAT format, cl_mem_object_type type) override {
        return CL_SUCCESS;
    }

    void getSharedHandle(ID3D11Resource *resource, void **handle) override {
        *handle = reinterpret_cast<void *>(0x400);
    }

    void addRef(ID3D11Resource *resource) override {}

    void release(IUnknown *resource) override {
        releasedResources.push_back(resource);
    }

    D3D11_BUFFER_DESC bufferDescToReturn = {};
    ID3D11Buffer *bufferStagingToReturn = reinterpret_cast<ID3D11Buffer *>(0x200);
    D3D11_TEXTURE2D_DESC texture2dDescToReturn = {};
    ID3D11Texture2D *textureStagingToReturn = reinterpret_cast<ID3D11Texture2D *>(0x300);
    std::vector<IUnknown *> releasedResources;
};

struct D3D11CreateErrorTest : public Test<OclFixture> {
    void SetUp() override {
        Test<OclFixture>::SetUp();
        cl_device_id clDeviceId = platform->getDevices()[0].get();
        capturingContext = std::make_unique<ViewFailingImageContext>(driverHandle.get(), platform->getDevices()[0]->getL0Handle());
        leoContext = std::make_unique<Context>(nullptr, capturingContext->toHandle(), 1, &clDeviceId, true);
        ASSERT_EQ(CL_SUCCESS, leoContext->initialize());
        sharingFcns = new MockD3D11SharingFunctions();
        sharingFcns->bufferDescToReturn.ByteWidth = 64u;
        sharingFcns->texture2dDescToReturn.Width = 64u;
        sharingFcns->texture2dDescToReturn.Height = 32u;
        sharingFcns->texture2dDescToReturn.MipLevels = 1u;
        sharingFcns->texture2dDescToReturn.ArraySize = 1u;
        sharingFcns->texture2dDescToReturn.SampleDesc.Count = 1u;
        sharingFcns->texture2dDescToReturn.Format = DXGI_FORMAT_NV12;
        leoContext->registerSharing(sharingFcns);
    }

    void TearDown() override {
        leoContext.reset();
        capturingContext.reset();
        Test<OclFixture>::TearDown();
    }

    ID3D11Buffer *d3dBuffer = reinterpret_cast<ID3D11Buffer *>(0x100);
    ID3D11Texture2D *d3dTexture = reinterpret_cast<ID3D11Texture2D *>(0x100);
    std::unique_ptr<ViewFailingImageContext> capturingContext;
    std::unique_ptr<Context> leoContext;
    MockD3D11SharingFunctions *sharingFcns = nullptr;
};

TEST_F(D3D11CreateErrorTest, givenNonSharedBufferWhenDeviceAllocationFailsThenErrorIsReturnedAndStagingBufferIsReleased) {
    capturingContext->allocDeviceMemResult = ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY;

    cl_int retCode = CL_SUCCESS;
    auto buffer = D3DBuffer<D3DTypesHelper::D3D11>::create(leoContext.get(), d3dBuffer, CL_MEM_READ_WRITE, &retCode);

    EXPECT_EQ(nullptr, buffer);
    EXPECT_EQ(CL_OUT_OF_RESOURCES, retCode);
    ASSERT_EQ(1u, sharingFcns->releasedResources.size());
    EXPECT_EQ(reinterpret_cast<IUnknown *>(sharingFcns->bufferStagingToReturn), sharingFcns->releasedResources[0]);
}

TEST_F(D3D11CreateErrorTest, givenSharedBufferWhenDeviceAllocationFailsThenErrorIsReturnedAndNothingIsReleased) {
    capturingContext->allocDeviceMemResult = ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY;
    sharingFcns->bufferDescToReturn.MiscFlags = D3DResourceFlags::MISC_SHARED;

    cl_int retCode = CL_SUCCESS;
    auto buffer = D3DBuffer<D3DTypesHelper::D3D11>::create(leoContext.get(), d3dBuffer, CL_MEM_READ_WRITE, &retCode);

    EXPECT_EQ(nullptr, buffer);
    EXPECT_EQ(CL_OUT_OF_RESOURCES, retCode);
    EXPECT_TRUE(sharingFcns->releasedResources.empty());
}

TEST_F(D3D11CreateErrorTest, givenNonSharedPlanarTextureWhenBaseImageCreationFailsThenStagingTextureIsReleasedAndErrorIsReturned) {
    cl_int retCode = CL_SUCCESS;
    auto image = D3DTexture<D3DTypesHelper::D3D11>::create2d(leoContext.get(), d3dTexture, CL_MEM_READ_WRITE, 0u, &retCode);

    EXPECT_EQ(nullptr, image);
    EXPECT_EQ(CL_INVALID_VALUE, retCode);
    EXPECT_EQ(0u, capturingContext->baseImageDestroyCount);
    ASSERT_EQ(1u, sharingFcns->releasedResources.size());
    EXPECT_EQ(reinterpret_cast<IUnknown *>(sharingFcns->textureStagingToReturn), sharingFcns->releasedResources[0]);
}

TEST_F(D3D11CreateErrorTest, givenNonSharedPlanarTextureWhenPlaneViewCreationFailsThenBaseImageIsDestroyedAndStagingTextureIsReleased) {
    capturingContext->createImageSucceeds = true;

    cl_int retCode = CL_SUCCESS;
    auto image = D3DTexture<D3DTypesHelper::D3D11>::create2d(leoContext.get(), d3dTexture, CL_MEM_READ_WRITE, 0u, &retCode);

    EXPECT_EQ(nullptr, image);
    EXPECT_EQ(CL_INVALID_VALUE, retCode);
    EXPECT_EQ(1u, capturingContext->baseImageDestroyCount);
    ASSERT_EQ(1u, sharingFcns->releasedResources.size());
    EXPECT_EQ(reinterpret_cast<IUnknown *>(sharingFcns->textureStagingToReturn), sharingFcns->releasedResources[0]);
}

class MockD3D9SurfaceSharingFunctions : public D3DSharingFunctions<D3DTypesHelper::D3D9> {
  public:
    MockD3D9SurfaceSharingFunctions() : D3DSharingFunctions<D3DTypesHelper::D3D9>(reinterpret_cast<IDirect3DDevice9 *>(0x1)) {}

    void updateDevice(IDirect3DResource9 *resource) override {}

    void getTexture2dDesc(D3DSURFACE_DESC *textureDesc, IDirect3DSurface9 *texture) override {
        *textureDesc = surfaceDescToReturn;
    }

    void createTexture2d(IDirect3DSurface9 **texture, D3DSURFACE_DESC *desc, cl_uint subresource) override {
        *texture = surfaceStagingToReturn;
    }

    void addRef(IDirect3DResource9 *resource) override {}

    void release(IUnknown *resource) override {
        releasedResources.push_back(resource);
    }

    D3DSURFACE_DESC surfaceDescToReturn = {};
    IDirect3DSurface9 *surfaceStagingToReturn = reinterpret_cast<IDirect3DSurface9 *>(0x200);
    std::vector<IUnknown *> releasedResources;
};

struct D3D9SurfaceCreateTest : public Test<OclFixture> {
    void SetUp() override {
        Test<OclFixture>::SetUp();
        cl_device_id clDeviceId = platform->getDevices()[0].get();
        capturingContext = std::make_unique<ViewFailingImageContext>(driverHandle.get(), platform->getDevices()[0]->getL0Handle());
        leoContext = std::make_unique<Context>(nullptr, capturingContext->toHandle(), 1, &clDeviceId, true);
        ASSERT_EQ(CL_SUCCESS, leoContext->initialize());
        sharingFcns = new MockD3D9SurfaceSharingFunctions();
        sharingFcns->surfaceDescToReturn.Width = 64u;
        sharingFcns->surfaceDescToReturn.Height = 32u;
        sharingFcns->surfaceDescToReturn.Pool = D3DPOOL_DEFAULT;
        leoContext->registerSharing(sharingFcns);
        surfaceInfo.resource = reinterpret_cast<IDirect3DSurface9 *>(0x100);
    }

    void TearDown() override {
        leoContext.reset();
        capturingContext.reset();
        Test<OclFixture>::TearDown();
    }

    cl_dx9_surface_info_khr surfaceInfo = {};
    std::unique_ptr<ViewFailingImageContext> capturingContext;
    std::unique_ptr<Context> leoContext;
    MockD3D9SurfaceSharingFunctions *sharingFcns = nullptr;
};

TEST_F(D3D9SurfaceCreateTest, givenSharedPlanarSurfaceWhenPlaneViewCreationFailsThenBaseImageIsDestroyedAndErrorIsReturned) {
    capturingContext->createImageSucceeds = true;
    sharingFcns->surfaceDescToReturn.Format = static_cast<D3DFORMAT>(MAKEFOURCC('N', 'V', '1', '2'));
    surfaceInfo.shared_handle = reinterpret_cast<HANDLE>(0x300);

    cl_int retCode = CL_SUCCESS;
    auto image = D3DSurface::create(leoContext.get(), &surfaceInfo, CL_MEM_READ_WRITE, CL_ADAPTER_D3D9EX_KHR, 1u, &retCode);

    EXPECT_EQ(nullptr, image);
    EXPECT_EQ(CL_INVALID_VALUE, retCode);
    EXPECT_EQ(1u, capturingContext->baseImageDestroyCount);
    EXPECT_TRUE(sharingFcns->releasedResources.empty());
}

TEST_F(D3D9SurfaceCreateTest, givenNonSharedRenderTargetSurfaceWhenImageCreationFailsThenStagingSurfaceIsReleasedAndErrorIsReturned) {
    sharingFcns->surfaceDescToReturn.Format = D3DFMT_A8R8G8B8;
    sharingFcns->surfaceDescToReturn.Usage = D3DResourceFlags::USAGE_RENDERTARGET;

    cl_int retCode = CL_SUCCESS;
    auto image = D3DSurface::create(leoContext.get(), &surfaceInfo, CL_MEM_READ_WRITE, CL_ADAPTER_D3D9EX_KHR, 0u, &retCode);

    EXPECT_EQ(nullptr, image);
    EXPECT_EQ(CL_INVALID_VALUE, retCode);
    EXPECT_EQ(1u, capturingContext->capturedImageDescs.size());
    ASSERT_EQ(1u, sharingFcns->releasedResources.size());
    EXPECT_EQ(reinterpret_cast<IUnknown *>(sharingFcns->surfaceStagingToReturn), sharingFcns->releasedResources[0]);
}

} // namespace ult
} // namespace LEO
} // namespace NEO
