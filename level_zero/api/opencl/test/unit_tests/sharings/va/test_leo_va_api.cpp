/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/helpers/image_plane.h"
#include "shared/source/helpers/surface_format_info.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/os_interface/linux/sys_calls_linux_ult.h"
#include "shared/test/common/test_macros/test.h"

#include "level_zero/api/opencl/source/cl_device/leo_cl_device.h"
#include "level_zero/api/opencl/source/context/leo_context.h"
#include "level_zero/api/opencl/source/helpers/leo_cl_memory_properties_helpers.h"
#include "level_zero/api/opencl/source/mem_obj/leo_image.h"
#include "level_zero/api/opencl/source/platform/leo_platform.h"
#include "level_zero/api/opencl/source/sharings/va/leo_cl_va_api.h"
#include "level_zero/api/opencl/source/sharings/va/leo_va_surface.h"
#include "level_zero/api/opencl/test/common/fixtures/capturing_context.h"
#include "level_zero/api/opencl/test/common/fixtures/image_destroy_fixture.h"
#include "level_zero/api/opencl/test/common/fixtures/ocl_fixture.h"
#include "level_zero/core/source/image/image_imp.h"

#include "CL/cl.h"

#include <limits>
#include <utility>
#include <va/va_drmcommon.h>
#include <vector>

namespace NEO {
namespace LEO {
namespace ult {

struct VaContextFixture : public Test<OclFixture> {
    void SetUp() override {
        Test<OclFixture>::SetUp();
        clDevice = platform->getDevices()[0].get();
        cl_device_id clDeviceId = clDevice;
        capturingContext = std::make_unique<ViewFailingImageContext>(driverHandle.get(), clDevice->getL0Handle());
        leoContext = std::make_unique<Context>(nullptr, capturingContext->toHandle(), 1, &clDeviceId, true);
    }

    void TearDown() override {
        leoContext.reset();
        capturingContext.reset();
        Test<OclFixture>::TearDown();
    }

    ClDevice *clDevice = nullptr;
    std::unique_ptr<ViewFailingImageContext> capturingContext;
    std::unique_ptr<Context> leoContext;
};

using VaSupportedFormatsTest = VaContextFixture;

TEST_F(VaSupportedFormatsTest, givenNullContextWhenGettingSupportedFormatsThenInvalidContextIsReturned) {
    cl_uint numImageFormats = 1;
    auto retVal = clGetSupportedVA_APIMediaSurfaceFormatsINTEL(nullptr, CL_MEM_READ_WRITE, CL_MEM_OBJECT_IMAGE2D,
                                                               0, 0, nullptr, &numImageFormats);

    EXPECT_EQ(CL_INVALID_CONTEXT, retVal);
    EXPECT_EQ(0u, numImageFormats);
}

TEST_F(VaSupportedFormatsTest, givenNonContextObjectWhenGettingSupportedFormatsThenInvalidContextIsReturned) {
    auto notAContext = reinterpret_cast<cl_context>(static_cast<cl_device_id>(clDevice));
    cl_uint numImageFormats = 1;
    auto retVal = clGetSupportedVA_APIMediaSurfaceFormatsINTEL(notAContext, CL_MEM_READ_WRITE, CL_MEM_OBJECT_IMAGE2D,
                                                               0, 0, nullptr, &numImageFormats);

    EXPECT_EQ(CL_INVALID_CONTEXT, retVal);
    EXPECT_EQ(0u, numImageFormats);
}

TEST_F(VaSupportedFormatsTest, givenContextWithoutVaSharingWhenGettingSupportedFormatsThenInvalidContextIsReturned) {
    cl_uint numImageFormats = 1;
    auto retVal = clGetSupportedVA_APIMediaSurfaceFormatsINTEL(static_cast<cl_context>(leoContext.get()), CL_MEM_READ_WRITE,
                                                               CL_MEM_OBJECT_IMAGE2D, 0, 0, nullptr, &numImageFormats);

    EXPECT_EQ(CL_INVALID_CONTEXT, retVal);
    EXPECT_EQ(0u, numImageFormats);
}

using VaEnqueueSharedObjectsTest = VaContextFixture;

TEST_F(VaEnqueueSharedObjectsTest, givenInvalidCommandQueueWhenAcquiringMediaSurfacesThenInvalidCommandQueueIsReturned) {
    EXPECT_EQ(CL_INVALID_COMMAND_QUEUE, clEnqueueAcquireVA_APIMediaSurfacesINTEL(nullptr, 0, nullptr, 0, nullptr, nullptr));
}

TEST_F(VaEnqueueSharedObjectsTest, givenInvalidCommandQueueWhenReleasingMediaSurfacesThenInvalidCommandQueueIsReturned) {
    EXPECT_EQ(CL_INVALID_COMMAND_QUEUE, clEnqueueReleaseVA_APIMediaSurfacesINTEL(nullptr, 0, nullptr, 0, nullptr, nullptr));
}

struct MockL0Image : public L0::ImageImp {
    MockL0Image() {
        this->imgInfo.surfaceFormat = &mockSurfaceFormat;
        this->imgInfo.imgDesc.imageType = NEO::ImageType::image2D;
    }

    ze_result_t initialize(L0::Device *device, const ze_image_desc_t *desc) override {
        return ZE_RESULT_SUCCESS;
    }

    void copySurfaceStateToSSH(void *surfaceStateHeap, uint32_t surfaceStateOffset, uint32_t bindlessSlot,
                               bool isMediaBlockArg, uint32_t mipLevel) override {}

    void setImagePlane(NEO::ImagePlane plane) { this->imgInfo.plane = plane; }

    NEO::SurfaceFormatInfo mockSurfaceFormat{};
};

struct VaImagePlaneTest : public VaContextFixture {
    Image *createImageWithPlane(NEO::ImagePlane plane) {
        auto l0Image = new MockL0Image;
        l0Image->setImagePlane(plane);

        auto memoryProperties = ClMemoryPropertiesHelper::createMemoryProperties(CL_MEM_READ_WRITE, 0, 0, &clDevice->getDevice());
        cl_image_format format{CL_R, CL_UNORM_INT8};
        return new Image(leoContext.get(), memoryProperties, CL_MEM_READ_WRITE, l0Image->toHandle(), nullptr, nullptr,
                         false, format, nullptr);
    }

    cl_uint queryVaPlane(Image *image) {
        cl_uint plane = std::numeric_limits<cl_uint>::max();
        size_t retSize = 0;
        EXPECT_EQ(CL_SUCCESS, image->getImageInfo(CL_IMAGE_VA_API_PLANE_INTEL, sizeof(cl_uint), &plane, &retSize));
        EXPECT_EQ(sizeof(cl_uint), retSize);
        return plane;
    }
};

TEST_F(VaImagePlaneTest, givenImageWithoutPlaneWhenQueryingVaPlaneThenZeroIsReturned) {
    auto image = createImageWithPlane(NEO::ImagePlane::noPlane);

    EXPECT_EQ(0u, queryVaPlane(image));

    delete image;
}

TEST_F(VaImagePlaneTest, givenPlanarImageWhenQueryingVaPlaneThenZeroBasedPlaneIndexIsReturned) {
    const std::pair<NEO::ImagePlane, cl_uint> expectedPlanes[] = {
        {NEO::ImagePlane::planeY, 0u},
        {NEO::ImagePlane::planeU, 1u},
        {NEO::ImagePlane::planeV, 2u}};

    for (const auto &[imagePlane, expectedIndex] : expectedPlanes) {
        auto image = createImageWithPlane(imagePlane);

        EXPECT_EQ(expectedIndex, queryVaPlane(image));

        delete image;
    }
}

struct MockVaSharingFunctions : public VASharingFunctions {
    MockVaSharingFunctions() : VASharingFunctions(nullptr) {}

    VAStatus exportSurfaceHandle(VASurfaceID vaSurface, uint32_t memType, uint32_t flags, void *descriptor) override {
        if (!this->exportSupported) {
            return VA_STATUS_ERROR_UNIMPLEMENTED;
        }
        auto primeDescriptor = static_cast<VADRMPRIMESurfaceDescriptor *>(descriptor);
        primeDescriptor->fourcc = this->fourcc;
        primeDescriptor->width = 64;
        primeDescriptor->height = 64;
        primeDescriptor->num_objects = 1;
        primeDescriptor->objects[0].fd = this->exportedFd;
        return VA_STATUS_SUCCESS;
    }

    VAStatus deriveImage(VASurfaceID vaSurface, VAImage *vaImage) override {
        if (this->deriveImageStatus != VA_STATUS_SUCCESS) {
            return this->deriveImageStatus;
        }
        vaImage->image_id = this->derivedImageId;
        vaImage->format.fourcc = this->fourcc;
        vaImage->width = 64;
        vaImage->height = 64;
        return VA_STATUS_SUCCESS;
    }

    VAStatus destroyImage(VAImageID vaImageId) override {
        this->destroyedImageIds.push_back(vaImageId);
        return VA_STATUS_SUCCESS;
    }

    VAStatus extGetSurfaceHandle(VASurfaceID *vaSurface, unsigned int *handleId) override {
        this->extGetSurfaceHandleCalled++;
        *handleId = 5;
        return this->extGetSurfaceHandleStatus;
    }

    bool exportSupported = true;
    uint32_t fourcc = VA_FOURCC_NV12;
    int exportedFd = 77;
    VAStatus deriveImageStatus = VA_STATUS_SUCCESS;
    VAImageID derivedImageId = 3;
    std::vector<VAImageID> destroyedImageIds;
    uint32_t extGetSurfaceHandleCalled = 0;
    VAStatus extGetSurfaceHandleStatus = VA_STATUS_SUCCESS;
};

struct VaSurfaceErrorPathTest : public VaContextFixture {
    void SetUp() override {
        debugManager.flags.EnableVaLibCalls.set(0);
        VaContextFixture::SetUp();
        sharingFunctions = std::make_unique<MockVaSharingFunctions>();
        SysCalls::closeFuncCalled = 0u;
    }

    Image *createSurface(cl_uint plane) {
        return VASurface::createSharedVaSurface(leoContext.get(), sharingFunctions.get(), CL_MEM_READ_WRITE, &surfaceId, plane, &retVal);
    }

    DebugManagerStateRestore restorer;
    VariableBackup<uint32_t> closeFuncCalledBackup{&SysCalls::closeFuncCalled, 0u};
    VariableBackup<int> closeFuncArgPassedBackup{&SysCalls::closeFuncArgPassed, 0};
    std::unique_ptr<MockVaSharingFunctions> sharingFunctions;
    VASurfaceID surfaceId = 1;
    cl_int retVal = CL_SUCCESS;
};

TEST_F(VaSurfaceErrorPathTest, givenDerivedImageWithPackedFormatWhenCreatingSurfaceForPlaneOneThenDerivedImageIsDestroyedAndErrorIsReturned) {
    sharingFunctions->exportSupported = false;
    sharingFunctions->fourcc = VA_FOURCC_YUY2;

    EXPECT_EQ(nullptr, createSurface(1));

    EXPECT_EQ(static_cast<cl_int>(VA_STATUS_ERROR_INVALID_PARAMETER), retVal);
    EXPECT_EQ(std::vector<VAImageID>{sharingFunctions->derivedImageId}, sharingFunctions->destroyedImageIds);
    EXPECT_EQ(0u, sharingFunctions->extGetSurfaceHandleCalled);
}

TEST_F(VaSurfaceErrorPathTest, givenDerivedImageWhenGettingSurfaceHandleFailsThenDerivedImageIsDestroyedAndErrorIsReturned) {
    sharingFunctions->exportSupported = false;
    sharingFunctions->extGetSurfaceHandleStatus = VA_STATUS_ERROR_INVALID_SURFACE;

    EXPECT_EQ(nullptr, createSurface(0));

    EXPECT_EQ(static_cast<cl_int>(VA_STATUS_ERROR_INVALID_SURFACE), retVal);
    EXPECT_EQ(std::vector<VAImageID>{sharingFunctions->derivedImageId}, sharingFunctions->destroyedImageIds);
}

TEST_F(VaSurfaceErrorPathTest, givenDerivedImageWithUnsupportedFormatWhenCreatingSurfaceThenSurfaceHandleIsNotRequestedAndDerivedImageIsDestroyed) {
    sharingFunctions->exportSupported = false;
    sharingFunctions->fourcc = VA_FOURCC_RGBA;

    EXPECT_EQ(nullptr, createSurface(0));

    EXPECT_EQ(static_cast<cl_int>(VA_STATUS_ERROR_INVALID_PARAMETER), retVal);
    EXPECT_EQ(0u, sharingFunctions->extGetSurfaceHandleCalled);
    EXPECT_EQ(std::vector<VAImageID>{sharingFunctions->derivedImageId}, sharingFunctions->destroyedImageIds);
}

TEST_F(VaSurfaceErrorPathTest, givenDeriveImageFailureWhenCreatingSurfaceThenNoImageIsDestroyed) {
    sharingFunctions->exportSupported = false;
    sharingFunctions->deriveImageStatus = VA_STATUS_ERROR_INVALID_SURFACE;

    EXPECT_EQ(nullptr, createSurface(0));

    EXPECT_EQ(static_cast<cl_int>(VA_STATUS_ERROR_INVALID_SURFACE), retVal);
    EXPECT_TRUE(sharingFunctions->destroyedImageIds.empty());
}

TEST_F(VaSurfaceErrorPathTest, givenExportedSurfaceWithPackedFormatWhenCreatingSurfaceForPlaneOneThenExportedFdIsClosedAndErrorIsReturned) {
    sharingFunctions->fourcc = VA_FOURCC_YUY2;

    EXPECT_EQ(nullptr, createSurface(1));

    EXPECT_EQ(static_cast<cl_int>(VA_STATUS_ERROR_INVALID_PARAMETER), retVal);
    EXPECT_EQ(1u, SysCalls::closeFuncCalled);
    EXPECT_EQ(sharingFunctions->exportedFd, SysCalls::closeFuncArgPassed);
    EXPECT_TRUE(sharingFunctions->destroyedImageIds.empty());
}

TEST_F(VaSurfaceErrorPathTest, givenExportedSurfaceWithUnsupportedFormatWhenCreatingSurfaceThenExportedFdIsClosedAndErrorIsReturned) {
    sharingFunctions->fourcc = VA_FOURCC_RGBA;

    EXPECT_EQ(nullptr, createSurface(0));

    EXPECT_EQ(static_cast<cl_int>(VA_STATUS_ERROR_INVALID_PARAMETER), retVal);
    EXPECT_EQ(1u, SysCalls::closeFuncCalled);
    EXPECT_EQ(sharingFunctions->exportedFd, SysCalls::closeFuncArgPassed);
}

TEST_F(VaSurfaceErrorPathTest, givenExportedPackedSurfaceWhenImageImportFailsThenExportedFdIsClosedAndErrorIsReturned) {
    sharingFunctions->fourcc = VA_FOURCC_ARGB;

    EXPECT_EQ(nullptr, createSurface(0));

    EXPECT_EQ(CL_INVALID_VALUE, retVal);
    EXPECT_EQ(1u, capturingContext->capturedImageDescs.size());
    EXPECT_EQ(1u, SysCalls::closeFuncCalled);
    EXPECT_EQ(sharingFunctions->exportedFd, SysCalls::closeFuncArgPassed);
}

TEST_F(VaSurfaceErrorPathTest, givenExportedPlanarSurfaceWhenBaseImageImportFailsThenExportedFdIsClosedAndErrorIsReturned) {
    EXPECT_EQ(nullptr, createSurface(0));

    EXPECT_EQ(CL_INVALID_VALUE, retVal);
    EXPECT_EQ(1u, capturingContext->capturedImageDescs.size());
    EXPECT_EQ(1u, SysCalls::closeFuncCalled);
    EXPECT_EQ(sharingFunctions->exportedFd, SysCalls::closeFuncArgPassed);
}

TEST_F(VaSurfaceErrorPathTest, givenExportedPlanarSurfaceWhenPlaneViewCreationFailsThenBaseImageIsDestroyedAndExportedFdIsNotClosed) {
    capturingContext->createImageSucceeds = true;

    EXPECT_EQ(nullptr, createSurface(0));

    EXPECT_EQ(CL_INVALID_VALUE, retVal);
    EXPECT_EQ(1u, capturingContext->baseImageDestroyCount);
    EXPECT_EQ(0u, SysCalls::closeFuncCalled);
}

TEST_F(VaSurfaceErrorPathTest, givenDerivedPackedImageWhenImageImportFailsThenSurfaceHandleIsClosedAndErrorIsReturned) {
    sharingFunctions->exportSupported = false;
    sharingFunctions->fourcc = VA_FOURCC_ARGB;

    EXPECT_EQ(nullptr, createSurface(0));

    EXPECT_EQ(CL_INVALID_VALUE, retVal);
    EXPECT_EQ(1u, SysCalls::closeFuncCalled);
    EXPECT_EQ(5, SysCalls::closeFuncArgPassed);
}

} // namespace ult
} // namespace LEO
} // namespace NEO
