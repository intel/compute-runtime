/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/common/test_macros/test.h"

#include "level_zero/api/opencl/source/context/leo_context.h"
#include "level_zero/api/opencl/source/sharings/unified/leo_unified_image.h"
#include "level_zero/api/opencl/source/sharings/unified/leo_unified_sharing_types.h"
#include "level_zero/api/opencl/test/common/fixtures/capturing_context.h"
#include "level_zero/api/opencl/test/common/fixtures/ocl_fixture.h"

#include "CL/cl.h"

#include <memory>

namespace NEO {
namespace LEO {
namespace ult {

struct UnifiedImageTest : public Test<OclFixture> {
    void SetUp() override {
        Test<OclFixture>::SetUp();
        ClDevice *clDevice = platform->getDevices()[0].get();
        cl_device_id clDeviceId = clDevice;
        capturingContext = std::make_unique<ImageDescCapturingContext>(driverHandle.get(), clDevice->getL0Handle());
        capturingContext->getDriverHandleCallBase = true;
        leoContext = std::make_unique<Context>(nullptr, capturingContext->toHandle(), 1, &clDeviceId, true);
        ASSERT_EQ(CL_SUCCESS, leoContext->initialize());
    }

    void TearDown() override {
        leoContext.reset();
        capturingContext.reset();
        Test<OclFixture>::TearDown();
    }

    std::unique_ptr<ImageDescCapturingContext> capturingContext;
    std::unique_ptr<Context> leoContext;
};

TEST_F(UnifiedImageTest, givenImageCreateFailureWhenCreatingSharedUnifiedImageThenNullptrAndInvalidMemObjectAreReturned) {
    UnifiedSharingMemoryDescription extMem{};
    extMem.type = UnifiedSharingHandleType::linuxFd;
    extMem.handle = reinterpret_cast<void *>(0x10);
    extMem.size = 64u;
    cl_image_format imageFormat{CL_RGBA, CL_UNORM_INT8};
    cl_image_desc imageDesc{};
    imageDesc.image_type = CL_MEM_OBJECT_IMAGE2D;
    imageDesc.image_width = 4u;
    imageDesc.image_height = 4u;
    cl_int errcode = CL_SUCCESS;

    auto image = UnifiedImage::createSharedUnifiedImage(leoContext.get(), CL_MEM_READ_WRITE, extMem, &imageFormat, &imageDesc, &errcode);

    EXPECT_EQ(nullptr, image);
    EXPECT_EQ(CL_INVALID_MEM_OBJECT, errcode);
    EXPECT_EQ(1u, capturingContext->capturedImageDescs.size());
}

} // namespace ult
} // namespace LEO
} // namespace NEO
