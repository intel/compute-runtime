/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/gmm_helper/gmm_format.h"
#include "shared/source/gmm_helper/resource_info.h"
#include "shared/source/helpers/image_plane.h"
#include "shared/test/common/mocks/mock_device.h"
#include "shared/test/common/mocks/mock_gmm.h"
#include "shared/test/common/mocks/mock_gmm_resource_info.h"
#include "shared/test/common/mocks/mock_graphics_allocation.h"
#include "shared/test/common/test_macros/hw_test_family_macros.h"

#include "opencl/source/cl_device/cl_device.h"
#include "opencl/source/context/context.h"
#include "opencl/source/helpers/cl_memory_properties_helpers.h"
#include "opencl/source/mem_obj/image.h"
#include "opencl/test/unit_test/command_queue/command_queue_fixture.h"
#include "opencl/test/unit_test/fixtures/cl_device_fixture.h"
#include "opencl/test/unit_test/mocks/mock_cl_device.h"
#include "opencl/test/unit_test/mocks/mock_context.h"

#include "gtest/gtest.h"

using namespace NEO;

static const auto dimension = 16;
static auto channelType = CL_UNORM_INT8;
static auto channelOrder = CL_RGBA;

class CreateTiledImageTest : public ClDeviceFixture,
                             public ::testing::Test,
                             public CommandQueueHwFixture {
    typedef CommandQueueHwFixture CommandQueueFixture;

  public:
    CreateTiledImageTest() {
    }

  protected:
    void SetUp() override {
        ClDeviceFixture::setUp();
        CommandQueueFixture::setUp(pClDevice, 0);

        // clang-format off
        imageFormat.image_channel_data_type = channelType;
        imageFormat.image_channel_order     = channelOrder;

        imageDesc.image_type        = 0;
        imageDesc.image_width       = dimension;
        imageDesc.image_height      = dimension;
        imageDesc.image_depth       = 1;
        imageDesc.image_array_size  = 1;
        imageDesc.image_row_pitch   = 0;
        imageDesc.image_slice_pitch = 0;
        imageDesc.num_mip_levels    = 0;
        imageDesc.num_samples       = 0;
        imageDesc.mem_object        = NULL;
        // clang-format on
    }

    void TearDown() override {
        CommandQueueFixture::tearDown();
        ClDeviceFixture::tearDown();
    }

    cl_image_format imageFormat;
    cl_image_desc imageDesc;
};

using CreateNonTiledImageTest = CreateTiledImageTest;

static uint32_t tiledImageTypes[] = {
    CL_MEM_OBJECT_IMAGE2D,
    CL_MEM_OBJECT_IMAGE2D_ARRAY,
    CL_MEM_OBJECT_IMAGE3D};

static uint32_t nonTiledImageTypes[] = {
    CL_MEM_OBJECT_IMAGE1D};

HWTEST_F(CreateTiledImageTest, GivenImageTypeWhenCheckingIsTiledThenTrueReturnedForTiledImage) {
    for (auto type : tiledImageTypes) {
        imageDesc.image_type = type;
        MockContext context;
        cl_mem_flags flags = CL_MEM_READ_WRITE;
        auto surfaceFormat = Image::getSurfaceFormatFromTable(flags, &imageFormat);
        cl_int retVal = CL_SUCCESS;
        auto image = Image::create(
            &context,
            ClMemoryPropertiesHelper::createMemoryProperties(flags, 0, 0, pDevice),
            flags,
            0,
            surfaceFormat,
            &imageDesc,
            nullptr,
            retVal);
        ASSERT_NE(nullptr, image);

        EXPECT_EQ(defaultHwInfo->capabilityTable.supportsImages, image->isTiledAllocation());

        delete image;
    }
}

TEST_F(CreateTiledImageTest, GivenSharedTiledImageWhenCheckingIsTiledThenTrueReturned) {
    for (auto type : tiledImageTypes) {
        imageDesc.image_type = type;
        MockContext context;
        MockGraphicsAllocation *alloc = new MockGraphicsAllocation(0, 0x1000);
        ImageInfo info = {};
        McsSurfaceInfo msi = {};
        ClSurfaceFormatInfo surfaceFormat;
        surfaceFormat.surfaceFormat.gmmSurfaceFormat = GmmFormat::b8g8r8a8Unorm;
        info.surfaceFormat = &surfaceFormat.surfaceFormat;

        info.imgDesc = Image::convertDescriptor(imageDesc);
        info.plane = ImagePlane::noPlane;

        alloc->setDefaultGmm(MockGmm::queryImgParams(context.getDevice(0)->getGmmHelper(), info, false));

        auto image = Image::createSharedImage(
            &context,
            nullptr,
            msi,
            GraphicsAllocationHelper::toMultiGraphicsAllocation(alloc),
            nullptr,
            CL_MEM_READ_WRITE,
            0,
            &surfaceFormat,
            info,
            0, 0, 0, false, nullptr);

        ASSERT_NE(nullptr, image);

        EXPECT_TRUE(image->isTiledAllocation());

        delete image;
    }
}

TEST_F(CreateNonTiledImageTest, GivenSharedNonTiledImageWhenCheckingIsTiledThenFalseReturned) {
    for (auto type : nonTiledImageTypes) {
        imageDesc.image_type = type;
        imageDesc.image_height = 1;
        MockContext context;
        MockGraphicsAllocation *alloc = new MockGraphicsAllocation(0, 0x1000);
        ImageInfo info = {};
        McsSurfaceInfo msi = {};
        ClSurfaceFormatInfo surfaceFormat;

        surfaceFormat.surfaceFormat.gmmSurfaceFormat = GmmFormat::b8g8r8a8Unorm;
        info.surfaceFormat = &surfaceFormat.surfaceFormat;

        info.imgDesc = Image::convertDescriptor(imageDesc);
        info.plane = ImagePlane::noPlane;
        info.linearStorage = true;

        alloc->setDefaultGmm(MockGmm::queryImgParams(context.getDevice(0)->getGmmHelper(), info, false));

        auto image = Image::createSharedImage(
            &context,
            nullptr,
            msi,
            GraphicsAllocationHelper::toMultiGraphicsAllocation(alloc),
            nullptr,
            CL_MEM_READ_WRITE,
            0,
            &surfaceFormat,
            info,
            0, 0, 0, false, nullptr);

        ASSERT_NE(nullptr, image);

        EXPECT_FALSE(image->isTiledAllocation());
        EXPECT_EQ(ImageTilingMode::notTiled, image->getGraphicsAllocation(context.getDevice(0)->getRootDeviceIndex())->getDefaultGmm()->gmmResourceInfo->getTilingMode());

        delete image;
    }
}
