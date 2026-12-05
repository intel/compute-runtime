/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/mocks/mock_device.h"
#include "shared/test/common/test_macros/header/common_matchers.h"
#include "shared/test/common/test_macros/hw_test.h"
#include "shared/test/common/test_macros/test.h"

#include "level_zero/api/opencl/source/api/leo_api.h"
#include "level_zero/api/opencl/source/command_queue/leo_command_queue.h"
#include "level_zero/api/opencl/source/context/leo_context.h"
#include "level_zero/api/opencl/source/helpers/leo_base_object.h"
#include "level_zero/api/opencl/source/l0_dispatch/leo_l0_dispatch.h"
#include "level_zero/api/opencl/source/mem_obj/leo_image.h"
#include "level_zero/api/opencl/test/common/fixtures/fill_image_builtin_kernel_lib.h"
#include "level_zero/api/opencl/test/common/fixtures/leo_capture_fixture.h"
#include "level_zero/core/source/image/image.h"

#include "CL/cl.h"
#include "test_traits_common.h"

#include <array>
#include <memory>

namespace NEO {
namespace LEO {
namespace ult {

struct RoutedMemoryFillStub {
    static ze_result_t appendMemoryFill(ze_command_list_handle_t hCommandList, void *ptr, const void *pattern, size_t patternSize, size_t size,
                                        ze_event_handle_t hSignalEvent, uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents) {
        calls++;
        return forwardTo(hCommandList, ptr, pattern, patternSize, size, hSignalEvent, numWaitEvents, phWaitEvents);
    }

    static inline uint32_t calls = 0;
    static inline decltype(LEO::zeCommandListAppendMemoryFill) forwardTo = nullptr;
};

struct LeoEnqueueFillImageTest : public Test<LeoCaptureFixture> {
    void SetUp() override {
        Test<LeoCaptureFixture>::SetUp();

        if (!neoDevice->getHardwareInfo().capabilityTable.supportsImages) {
            GTEST_SKIP();
        }

        auto l0Device = clDevice->getL0Object();
        auto builtInKernelLib = std::make_unique<FillImageBuiltInKernelLib>(l0Device, neoDevice->getBuiltIns());
        recordingKernel = &builtInKernelLib->recordingKernel;
        l0Device->builtins = std::move(builtInKernelLib);
    }

    cl_mem createImage2d(cl_uint numMipLevels) {
        cl_image_format imageFormat{CL_RGBA, CL_UNSIGNED_INT8};
        cl_image_desc imageDesc{};
        imageDesc.image_type = CL_MEM_OBJECT_IMAGE2D;
        imageDesc.image_width = imageWidth;
        imageDesc.image_height = imageHeight;
        imageDesc.num_mip_levels = numMipLevels;

        return clCreateImage(clContext, CL_MEM_READ_WRITE, &imageFormat, &imageDesc, nullptr, &createImageResult);
    }

    cl_mem createWrappedDriverOwnedBufferImage(ze_image_handle_t &l0Image) {
        ze_image_desc_t l0ImageDesc{ZE_STRUCTURE_TYPE_IMAGE_DESC};
        l0ImageDesc.type = ZE_IMAGE_TYPE_BUFFER;
        l0ImageDesc.format = {ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8, ZE_IMAGE_FORMAT_TYPE_UINT,
                              ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G, ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_A};
        l0ImageDesc.width = bufferImageWidthInTexels * bufferImageTexelSize;
        EXPECT_EQ(ZE_RESULT_SUCCESS, zeImageCreate(context->getL0ContextHandle(), clDevice->getL0Handle(), &l0ImageDesc, &l0Image));

        cl_mem_properties properties[] = {CL_IMAGE_L0_HANDLE_INTEL, reinterpret_cast<cl_mem_properties>(l0Image),
                                          CL_IMAGE_L0_HANDLE_LIST_END_INTEL, 0};
        cl_image_format imageFormat{CL_RGBA, CL_UNSIGNED_INT8};
        cl_image_desc imageDesc{};
        imageDesc.image_type = CL_MEM_OBJECT_IMAGE1D_BUFFER;
        imageDesc.image_width = bufferImageWidthInTexels;
        return clCreateImageWithProperties(clContext, properties, CL_MEM_READ_WRITE, &imageFormat, &imageDesc, nullptr, &createImageResult);
    }

    cl_int createImageResult = CL_SUCCESS;
    static constexpr size_t imageWidth = 16u;
    static constexpr size_t imageHeight = 16u;
    static constexpr size_t bufferImageWidthInTexels = 64u;
    static constexpr size_t bufferImageTexelSize = 4u;

    FillImageRecordingKernel *recordingKernel = nullptr;
};

HWTEST2_F(LeoEnqueueFillImageTest, givenMipMappedImageWhenEnqueueFillImageThenMipLevelIsPassedToRedescribedImageArgumentAndNotToDstOffset, ImageSupport) {
    constexpr cl_uint numMipLevels = 4u;
    constexpr size_t mipLevel = 2u;

    auto image = createImage2d(numMipLevels);
    ASSERT_EQ(CL_SUCCESS, createImageResult);
    ASSERT_NE(nullptr, image);

    const uint32_t fillColor[4] = {1u, 2u, 3u, 4u};
    const size_t origin[3] = {1u, 1u, mipLevel};
    const size_t region[3] = {(imageWidth >> mipLevel) - 1u, (imageHeight >> mipLevel) - 1u, 1u};

    auto retVal = clEnqueueFillImage(getCommandQueue(), image, fillColor, origin, region, 0, nullptr, nullptr);
    EXPECT_EQ(CL_SUCCESS, retVal);

    EXPECT_EQ(static_cast<uint32_t>(mipLevel), recordingKernel->redescribedImageMipLevel);

    const std::array<uint32_t, 4> expectedDstOffset{1u, 1u, 0u, 0u};
    EXPECT_EQ(expectedDstOffset, recordingKernel->dstOffset);

    clReleaseMemObject(image);
}

HWTEST2_F(LeoEnqueueFillImageTest, givenImageWithoutMipMapsWhenEnqueueFillImageThenZeroMipLevelIsPassedToRedescribedImageArgument, ImageSupport) {
    auto image = createImage2d(0u);
    ASSERT_EQ(CL_SUCCESS, createImageResult);
    ASSERT_NE(nullptr, image);

    const uint32_t fillColor[4] = {1u, 2u, 3u, 4u};
    const size_t origin[3] = {2u, 3u, 0u};
    const size_t region[3] = {4u, 4u, 1u};

    auto retVal = clEnqueueFillImage(getCommandQueue(), image, fillColor, origin, region, 0, nullptr, nullptr);
    EXPECT_EQ(CL_SUCCESS, retVal);

    EXPECT_EQ(0u, recordingKernel->redescribedImageMipLevel);

    const std::array<uint32_t, 4> expectedDstOffset{2u, 3u, 0u, 0u};
    EXPECT_EQ(expectedDstOffset, recordingKernel->dstOffset);

    clReleaseMemObject(image);
}

HWTEST2_F(LeoEnqueueFillImageTest, givenFillRegionOutsideImageWhenEnqueueFillImageThenInvalidValueIsReturnedAndNothingIsAppended, ImageSupport) {
    auto image = createImage2d(0u);
    ASSERT_EQ(CL_SUCCESS, createImageResult);
    ASSERT_NE(nullptr, image);

    const uint32_t fillColor[4] = {1u, 2u, 3u, 4u};
    const size_t origin[3] = {0u, imageHeight - 1u, 0u};
    const size_t region[3] = {1u, 2u, 1u};
    capturingCmdList.clearCaptures();

    cl_event event = nullptr;
    EXPECT_EQ(CL_INVALID_VALUE, clEnqueueFillImage(getCommandQueue(), image, fillColor, origin, region, 0, nullptr, &event));
    EXPECT_EQ(nullptr, event);
    EXPECT_EQ(0u, capturingCmdList.appendLaunchKernelArgs.count());

    clReleaseMemObject(image);
}

HWTEST2_F(LeoEnqueueFillImageTest, givenRegionInsideBaseLevelButOutsideSelectedMipLevelWhenEnqueueFillImageThenInvalidValueIsReturnedAndNothingIsAppended, ImageSupport) {
    constexpr cl_uint numMipLevels = 4u;
    constexpr size_t mipLevel = 2u;

    auto image = createImage2d(numMipLevels);
    ASSERT_EQ(CL_SUCCESS, createImageResult);
    ASSERT_NE(nullptr, image);

    const uint32_t fillColor[4] = {1u, 2u, 3u, 4u};
    const size_t origin[3] = {imageWidth >> mipLevel, 0u, mipLevel};
    const size_t region[3] = {1u, 1u, 1u};
    capturingCmdList.clearCaptures();

    EXPECT_EQ(CL_INVALID_VALUE, clEnqueueFillImage(getCommandQueue(), image, fillColor, origin, region, 0, nullptr, nullptr));
    EXPECT_EQ(0u, capturingCmdList.appendLaunchKernelArgs.count());

    clReleaseMemObject(image);
}

HWTEST2_F(LeoEnqueueFillImageTest, givenMipLevelNotPresentInImageWhenEnqueueFillImageThenInvalidMipLevelIsReturnedAndNothingIsAppended, ImageSupport) {
    constexpr cl_uint numMipLevels = 4u;

    auto image = createImage2d(numMipLevels);
    ASSERT_EQ(CL_SUCCESS, createImageResult);
    ASSERT_NE(nullptr, image);

    const uint32_t fillColor[4] = {1u, 2u, 3u, 4u};
    const size_t origin[3] = {0u, 0u, numMipLevels};
    const size_t region[3] = {1u, 1u, 1u};
    capturingCmdList.clearCaptures();

    EXPECT_EQ(CL_INVALID_MIP_LEVEL, clEnqueueFillImage(getCommandQueue(), image, fillColor, origin, region, 0, nullptr, nullptr));
    EXPECT_EQ(0u, capturingCmdList.appendLaunchKernelArgs.count());

    clReleaseMemObject(image);
}

HWTEST2_F(LeoEnqueueFillImageTest, givenWrappedDriverOwnedBufferImageWhenEnqueueFillImageThenFillTargetsImageAllocationExplicitly, ImageSupport) {
    ze_image_handle_t l0Image = nullptr;
    auto image = createWrappedDriverOwnedBufferImage(l0Image);
    ASSERT_EQ(CL_SUCCESS, createImageResult);
    ASSERT_NE(nullptr, image);

    const uint32_t fillColor[4] = {1u, 2u, 3u, 4u};
    const size_t origin[3] = {0u, 0u, 0u};
    const size_t region[3] = {bufferImageWidthInTexels, 1u, 1u};
    capturingCmdList.clearCaptures();
    VariableBackup<decltype(RoutedMemoryFillStub::forwardTo)> forwardBackup{&RoutedMemoryFillStub::forwardTo, LEO::zeCommandListAppendMemoryFill};
    VariableBackup<decltype(LEO::zeCommandListAppendMemoryFill)> entryBackup{&LEO::zeCommandListAppendMemoryFill, &RoutedMemoryFillStub::appendMemoryFill};
    VariableBackup<uint32_t> callsBackup{&RoutedMemoryFillStub::calls, 0u};

    EXPECT_EQ(CL_SUCCESS, clEnqueueFillImage(getCommandQueue(), image, fillColor, origin, region, 0, nullptr, nullptr));
    ASSERT_EQ(1u, capturingCmdList.explicitDstAllocAtMemoryFill.size());
    EXPECT_EQ(L0::Image::fromHandle(l0Image)->getAllocation(), capturingCmdList.explicitDstAllocAtMemoryFill[0]);
    EXPECT_EQ(0u, RoutedMemoryFillStub::calls);

    clReleaseMemObject(image);
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeImageDestroy(l0Image));
}

HWTEST2_F(LeoEnqueueFillImageTest, givenFillRegionOutsideWrappedDriverOwnedBufferImageWhenEnqueueFillImageThenInvalidValueIsReturnedAndNothingIsAppended, ImageSupport) {
    ze_image_handle_t l0Image = nullptr;
    auto image = createWrappedDriverOwnedBufferImage(l0Image);
    ASSERT_EQ(CL_SUCCESS, createImageResult);
    ASSERT_NE(nullptr, image);

    const uint32_t fillColor[4] = {1u, 2u, 3u, 4u};
    const size_t originPastEnd[3] = {bufferImageWidthInTexels, 0u, 0u};
    const size_t singleTexelRegion[3] = {1u, 1u, 1u};
    const size_t zeroOrigin[3] = {0u, 0u, 0u};
    const size_t tooWideRegion[3] = {bufferImageWidthInTexels + 1u, 1u, 1u};
    capturingCmdList.clearCaptures();

    cl_event event = nullptr;
    EXPECT_EQ(CL_INVALID_VALUE, clEnqueueFillImage(getCommandQueue(), image, fillColor, originPastEnd, singleTexelRegion, 0, nullptr, &event));
    EXPECT_EQ(nullptr, event);
    EXPECT_EQ(CL_INVALID_VALUE, clEnqueueFillImage(getCommandQueue(), image, fillColor, zeroOrigin, tooWideRegion, 0, nullptr, &event));
    EXPECT_EQ(nullptr, event);
    EXPECT_TRUE(capturingCmdList.explicitDstAllocAtMemoryFill.empty());

    clReleaseMemObject(image);
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeImageDestroy(l0Image));
}

HWTEST2_F(LeoEnqueueFillImageTest, givenImage1dBufferCreatedFromBufferWhenEnqueueFillImageThenFillGoesThroughRoutedLevelZeroEntryWithoutExplicitAllocation, ImageSupport) {
    constexpr size_t widthInTexels = 64u;
    constexpr size_t texelSize = 4u;

    auto buffer = createBuffer(widthInTexels * texelSize);
    ASSERT_NE(nullptr, buffer);

    cl_image_format imageFormat{CL_RGBA, CL_UNSIGNED_INT8};
    cl_image_desc imageDesc{};
    imageDesc.image_type = CL_MEM_OBJECT_IMAGE1D_BUFFER;
    imageDesc.image_width = widthInTexels;
    imageDesc.mem_object = buffer;
    auto image = clCreateImage(clContext, CL_MEM_READ_WRITE, &imageFormat, &imageDesc, nullptr, &createImageResult);
    ASSERT_EQ(CL_SUCCESS, createImageResult);
    ASSERT_NE(nullptr, image);

    const uint32_t fillColor[4] = {1u, 2u, 3u, 4u};
    const size_t origin[3] = {0u, 0u, 0u};
    const size_t region[3] = {widthInTexels, 1u, 1u};
    capturingCmdList.clearCaptures();
    VariableBackup<decltype(RoutedMemoryFillStub::forwardTo)> forwardBackup{&RoutedMemoryFillStub::forwardTo, LEO::zeCommandListAppendMemoryFill};
    VariableBackup<decltype(LEO::zeCommandListAppendMemoryFill)> entryBackup{&LEO::zeCommandListAppendMemoryFill, &RoutedMemoryFillStub::appendMemoryFill};
    VariableBackup<uint32_t> callsBackup{&RoutedMemoryFillStub::calls, 0u};

    EXPECT_EQ(CL_SUCCESS, clEnqueueFillImage(getCommandQueue(), image, fillColor, origin, region, 0, nullptr, nullptr));
    EXPECT_EQ(1u, RoutedMemoryFillStub::calls);
    ASSERT_EQ(1u, capturingCmdList.explicitDstAllocAtMemoryFill.size());
    EXPECT_EQ(nullptr, capturingCmdList.explicitDstAllocAtMemoryFill[0]);

    clReleaseMemObject(image);
    clReleaseMemObject(buffer);
}

} // namespace ult
} // namespace LEO
} // namespace NEO
