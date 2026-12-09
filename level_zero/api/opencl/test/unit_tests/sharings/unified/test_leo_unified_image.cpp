/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/api/opencl/source/sharings/unified/leo_unified_image.h"
#include "level_zero/api/opencl/test/unit_tests/sharings/unified/unified_sharing_fixture.h"

namespace NEO {
namespace LEO {
namespace ult {

using UnifiedImageTest = UnifiedSharingFixture;

TEST_F(UnifiedImageTest, givenImageCreateFailureWhenCreatingSharedUnifiedImageThenNullptrAndInvalidMemObjectAreReturned) {
    cl_image_format imageFormat{CL_RGBA, CL_UNORM_INT8};
    cl_image_desc imageDesc{};
    imageDesc.image_type = CL_MEM_OBJECT_IMAGE2D;
    imageDesc.image_width = 4u;
    imageDesc.image_height = 4u;
    cl_int errcode = CL_SUCCESS;

    auto image = UnifiedImage::createSharedUnifiedImage(leoContext.get(), CL_MEM_READ_WRITE, description(UnifiedSharingHandleType::linuxFd), &imageFormat, &imageDesc, &errcode);

    EXPECT_EQ(nullptr, image);
    EXPECT_EQ(CL_INVALID_MEM_OBJECT, errcode);
    EXPECT_EQ(1u, capturingContext->capturedImageDescs.size());
}

} // namespace ult
} // namespace LEO
} // namespace NEO
