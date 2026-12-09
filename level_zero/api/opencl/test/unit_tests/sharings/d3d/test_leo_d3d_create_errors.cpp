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
#include "level_zero/api/opencl/test/unit_tests/sharings/d3d/d3d_sharing_fixture.h"

#include "CL/cl.h"

namespace NEO {
namespace LEO {
namespace ult {

struct D3D11CreateErrorTest : public D3DCreateTest<D3DTypesHelper::D3D11, ViewFailingImageContext> {
    void SetUp() override {
        D3DCreateTest::SetUp();
        sharingFcns->bufferDescToReturn.ByteWidth = 64u;
        sharingFcns->texture2dDescToReturn.Width = 64u;
        sharingFcns->texture2dDescToReturn.Height = 32u;
        sharingFcns->texture2dDescToReturn.MipLevels = 1u;
        sharingFcns->texture2dDescToReturn.ArraySize = 1u;
        sharingFcns->texture2dDescToReturn.SampleDesc.Count = 1u;
        sharingFcns->texture2dDescToReturn.Format = DXGI_FORMAT_NV12;
    }

    ID3D11Buffer *d3dBuffer = reinterpret_cast<ID3D11Buffer *>(0x100);
    ID3D11Texture2D *d3dTexture = reinterpret_cast<ID3D11Texture2D *>(0x100);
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
    EXPECT_EQ(reinterpret_cast<IUnknown *>(sharingFcns->texture2dStagingToReturn), sharingFcns->releasedResources[0]);
}

TEST_F(D3D11CreateErrorTest, givenNonSharedPlanarTextureWhenPlaneViewCreationFailsThenBaseImageIsDestroyedAndStagingTextureIsReleased) {
    capturingContext->createImageSucceeds = true;

    cl_int retCode = CL_SUCCESS;
    auto image = D3DTexture<D3DTypesHelper::D3D11>::create2d(leoContext.get(), d3dTexture, CL_MEM_READ_WRITE, 0u, &retCode);

    EXPECT_EQ(nullptr, image);
    EXPECT_EQ(CL_INVALID_VALUE, retCode);
    EXPECT_EQ(1u, capturingContext->baseImageDestroyCount);
    ASSERT_EQ(1u, sharingFcns->releasedResources.size());
    EXPECT_EQ(reinterpret_cast<IUnknown *>(sharingFcns->texture2dStagingToReturn), sharingFcns->releasedResources[0]);
}

struct D3D9SurfaceCreateTest : public D3DCreateTest<D3DTypesHelper::D3D9, ViewFailingImageContext> {
    void SetUp() override {
        D3DCreateTest::SetUp();
        sharingFcns->texture2dDescToReturn.Width = 64u;
        sharingFcns->texture2dDescToReturn.Height = 32u;
        sharingFcns->texture2dDescToReturn.Pool = D3DPOOL_DEFAULT;
        surfaceInfo.resource = reinterpret_cast<IDirect3DSurface9 *>(0x100);
    }

    cl_dx9_surface_info_khr surfaceInfo = {};
};

TEST_F(D3D9SurfaceCreateTest, givenSharedPlanarSurfaceWhenPlaneViewCreationFailsThenBaseImageIsDestroyedAndErrorIsReturned) {
    capturingContext->createImageSucceeds = true;
    sharingFcns->texture2dDescToReturn.Format = static_cast<D3DFORMAT>(MAKEFOURCC('N', 'V', '1', '2'));
    surfaceInfo.shared_handle = reinterpret_cast<HANDLE>(0x300);

    cl_int retCode = CL_SUCCESS;
    auto image = D3DSurface::create(leoContext.get(), &surfaceInfo, CL_MEM_READ_WRITE, CL_ADAPTER_D3D9EX_KHR, 1u, &retCode);

    EXPECT_EQ(nullptr, image);
    EXPECT_EQ(CL_INVALID_VALUE, retCode);
    EXPECT_EQ(1u, capturingContext->baseImageDestroyCount);
    EXPECT_TRUE(sharingFcns->releasedResources.empty());
}

TEST_F(D3D9SurfaceCreateTest, givenNonSharedRenderTargetSurfaceWhenImageCreationFailsThenStagingSurfaceIsReleasedAndErrorIsReturned) {
    sharingFcns->texture2dDescToReturn.Format = D3DFMT_A8R8G8B8;
    sharingFcns->texture2dDescToReturn.Usage = D3DResourceFlags::USAGE_RENDERTARGET;

    cl_int retCode = CL_SUCCESS;
    auto image = D3DSurface::create(leoContext.get(), &surfaceInfo, CL_MEM_READ_WRITE, CL_ADAPTER_D3D9EX_KHR, 0u, &retCode);

    EXPECT_EQ(nullptr, image);
    EXPECT_EQ(CL_INVALID_VALUE, retCode);
    EXPECT_EQ(1u, capturingContext->capturedImageDescs.size());
    ASSERT_EQ(1u, sharingFcns->releasedResources.size());
    EXPECT_EQ(reinterpret_cast<IUnknown *>(sharingFcns->texture2dStagingToReturn), sharingFcns->releasedResources[0]);
}

} // namespace ult
} // namespace LEO
} // namespace NEO
