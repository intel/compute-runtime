/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/command_container/command_encoder.h"
#include "shared/source/execution_environment/execution_environment.h"
#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/source/gmm_helper/gmm.h"
#include "shared/source/gmm_helper/gmm_helper.h"
#include "shared/source/gmm_helper/gmm_resource_usage_type.h"
#include "shared/source/gmm_helper/resource_info.h"
#include "shared/source/helpers/gfx_core_helper.h"
#include "shared/source/helpers/image_implicit_args_tag_node.h"
#include "shared/source/helpers/image_plane.h"
#include "shared/source/helpers/surface_format_info.h"
#include "shared/source/indirect_heap/indirect_heap.h"
#include "shared/source/memory_manager/external_memory_type.h"
#include "shared/source/memory_manager/memory_allocation.h"
#include "shared/source/memory_manager/multi_graphics_allocation.h"
#include "shared/source/memory_manager/os_agnostic_memory_manager.h"
#include "shared/source/os_interface/product_helper.h"
#include "shared/source/utilities/tag_allocator.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/mocks/mock_bindless_heaps_helper.h"
#include "shared/test/common/mocks/mock_gmm_client_context.h"
#include "shared/test/common/mocks/mock_gmm_resource_info.h"
#include "shared/test/common/mocks/mock_memory_manager.h"
#include "shared/test/common/mocks/mock_memory_operations_handler.h"
#include "shared/test/common/mocks/mock_sip.h"
#include "shared/test/common/mocks/mock_usm_memory_pool.h"
#include "shared/test/common/test_macros/hw_test.h"

#include "level_zero/core/source/context/context.h"
#include "level_zero/core/source/gfx_core_helpers/l0_gfx_core_helper.h"
#include "level_zero/core/source/image/image_format_desc_helper.h"
#include "level_zero/core/source/image/image_formats.h"
#include "level_zero/core/source/image/image_implicit_args.h"
#include "level_zero/core/source/image/internal_core_image_ext.h"
#include "level_zero/core/test/common/ult_helpers_l0.h"
#include "level_zero/core/test/unit_tests/fixtures/device_fixture_extended.h"
#include "level_zero/core/test/unit_tests/mocks/mock_image.h"

#include "test_traits_common.h"
#include "third_party/opencl_headers/CL/cl_ext.h"

namespace L0 {
namespace ult {

using ImageCreate = Test<DeviceFixture>;
using ImageView = Test<DeviceFixture>;
using ImageAllocationDeviceQuery = Test<SingleRootMultiSubDeviceFixture>;

ze_image_desc_t createUint32Image2dDesc() {
    ze_image_desc_t imageDesc{ZE_STRUCTURE_TYPE_IMAGE_DESC};
    imageDesc.type = ZE_IMAGE_TYPE_2D;
    imageDesc.format = {ZE_IMAGE_FORMAT_LAYOUT_32, ZE_IMAGE_FORMAT_TYPE_UINT,
                        ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G,
                        ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_A};
    imageDesc.width = 4;
    imageDesc.height = 4;
    imageDesc.depth = 1;
    return imageDesc;
}

struct ImageUsmPoolTest : ::testing::TestWithParam<int>, public DeviceFixture {
    void SetUp() override {
        NEO::debugManager.flags.EnableDeviceUsmAllocationPool.set(GetParam());
        DeviceFixture::setUp();
    }
    void TearDown() override {
        DeviceFixture::tearDown();
    }
    DebugManagerStateRestore restorer;
};

using ImageCreateUsmPool = ImageUsmPoolTest;

HWTEST_F(ImageCreate, givenValidImageDescriptionWhenImageCreateThenImageIsCreatedCorrectly) {
    ze_image_desc_t zeDesc = {};
    zeDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    zeDesc.arraylevels = 1u;
    zeDesc.depth = 1u;
    zeDesc.height = 1u;
    zeDesc.width = 1u;
    zeDesc.miplevels = 0u;
    zeDesc.type = ZE_IMAGE_TYPE_2DARRAY;
    zeDesc.flags = ZE_IMAGE_FLAG_BIAS_UNCACHED;

    zeDesc.format = {ZE_IMAGE_FORMAT_LAYOUT_32,
                     ZE_IMAGE_FORMAT_TYPE_UINT,
                     ZE_IMAGE_FORMAT_SWIZZLE_R,
                     ZE_IMAGE_FORMAT_SWIZZLE_G,
                     ZE_IMAGE_FORMAT_SWIZZLE_B,
                     ZE_IMAGE_FORMAT_SWIZZLE_A};

    Image *imagePtr;
    auto result = Image::create(device, &zeDesc, &imagePtr);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
    std::unique_ptr<L0::Image> image(imagePtr);

    ASSERT_NE(image, nullptr);

    auto imageInfo = image->getImageInfo();

    EXPECT_EQ(imageInfo.imgDesc.fromParent, false);
    EXPECT_EQ(imageInfo.imgDesc.imageArraySize, zeDesc.arraylevels);
    EXPECT_EQ(imageInfo.imgDesc.imageDepth, zeDesc.depth);
    EXPECT_EQ(imageInfo.imgDesc.imageHeight, zeDesc.height);
    EXPECT_EQ(imageInfo.imgDesc.imageType, NEO::ImageType::image2DArray);
    EXPECT_EQ(imageInfo.imgDesc.imageWidth, zeDesc.width);
    EXPECT_EQ(imageInfo.imgDesc.numMipLevels, zeDesc.miplevels);
    EXPECT_EQ(imageInfo.imgDesc.numSamples, 0u);
    EXPECT_EQ(imageInfo.baseMipLevel, 0u);
    EXPECT_EQ(imageInfo.linearStorage, false);
    EXPECT_EQ(imageInfo.mipCount, 0u);
    EXPECT_EQ(imageInfo.plane, NEO::ImagePlane::noPlane);
    EXPECT_EQ(imageInfo.useLocalMemory, false);
}

HWTEST_F(ImageCreate, givenMipLevelsGreaterThanOneWhenImageCreateThenMipCountEqualsNumMipLevels) {
    ze_image_desc_t zeDesc = {};
    zeDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    zeDesc.arraylevels = 1u;
    zeDesc.depth = 1u;
    zeDesc.height = 1u;
    zeDesc.width = 1u;
    zeDesc.miplevels = 4u;
    zeDesc.type = ZE_IMAGE_TYPE_2DARRAY;
    zeDesc.flags = ZE_IMAGE_FLAG_BIAS_UNCACHED;

    zeDesc.format = {ZE_IMAGE_FORMAT_LAYOUT_32,
                     ZE_IMAGE_FORMAT_TYPE_UINT,
                     ZE_IMAGE_FORMAT_SWIZZLE_R,
                     ZE_IMAGE_FORMAT_SWIZZLE_G,
                     ZE_IMAGE_FORMAT_SWIZZLE_B,
                     ZE_IMAGE_FORMAT_SWIZZLE_A};

    Image *imagePtr;
    auto result = Image::create(device, &zeDesc, &imagePtr);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
    std::unique_ptr<L0::Image> image(imagePtr);

    ASSERT_NE(image, nullptr);

    auto imageInfo = image->getImageInfo();

    EXPECT_EQ(imageInfo.imgDesc.numMipLevels, zeDesc.miplevels);
    EXPECT_EQ(imageInfo.mipCount, zeDesc.miplevels);
}

HWTEST_F(ImageCreate, givenMipLevelsEqualToOneWhenImageCreateThenMipCountIsZero) {
    ze_image_desc_t zeDesc = {};
    zeDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    zeDesc.arraylevels = 1u;
    zeDesc.depth = 1u;
    zeDesc.height = 1u;
    zeDesc.width = 1u;
    zeDesc.miplevels = 1u;
    zeDesc.type = ZE_IMAGE_TYPE_2DARRAY;
    zeDesc.flags = ZE_IMAGE_FLAG_BIAS_UNCACHED;

    zeDesc.format = {ZE_IMAGE_FORMAT_LAYOUT_32,
                     ZE_IMAGE_FORMAT_TYPE_UINT,
                     ZE_IMAGE_FORMAT_SWIZZLE_R,
                     ZE_IMAGE_FORMAT_SWIZZLE_G,
                     ZE_IMAGE_FORMAT_SWIZZLE_B,
                     ZE_IMAGE_FORMAT_SWIZZLE_A};

    Image *imagePtr;
    auto result = Image::create(device, &zeDesc, &imagePtr);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
    std::unique_ptr<L0::Image> image(imagePtr);

    ASSERT_NE(image, nullptr);

    auto imageInfo = image->getImageInfo();

    EXPECT_EQ(imageInfo.imgDesc.numMipLevels, 1u);
    EXPECT_EQ(imageInfo.mipCount, 0u);
}

HWTEST_F(ImageCreate, givenMipLevelsEqualToZeroWhenImageCreateThenMipCountIsZero) {
    ze_image_desc_t zeDesc = {};
    zeDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    zeDesc.arraylevels = 1u;
    zeDesc.depth = 1u;
    zeDesc.height = 1u;
    zeDesc.width = 1u;
    zeDesc.miplevels = 0u;
    zeDesc.type = ZE_IMAGE_TYPE_2DARRAY;
    zeDesc.flags = ZE_IMAGE_FLAG_BIAS_UNCACHED;

    zeDesc.format = {ZE_IMAGE_FORMAT_LAYOUT_32,
                     ZE_IMAGE_FORMAT_TYPE_UINT,
                     ZE_IMAGE_FORMAT_SWIZZLE_R,
                     ZE_IMAGE_FORMAT_SWIZZLE_G,
                     ZE_IMAGE_FORMAT_SWIZZLE_B,
                     ZE_IMAGE_FORMAT_SWIZZLE_A};

    Image *imagePtr;
    auto result = Image::create(device, &zeDesc, &imagePtr);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
    std::unique_ptr<L0::Image> image(imagePtr);

    ASSERT_NE(image, nullptr);

    auto imageInfo = image->getImageInfo();

    EXPECT_EQ(imageInfo.imgDesc.numMipLevels, 0u);
    EXPECT_EQ(imageInfo.mipCount, 0u);
}

HWTEST2_F(ImageCreate, givenBufferTypeWithoutPitchedPtrWhenImageCreateThenImageIsBackedByDriverOwnedBuffer, ImageSupport) {
    const size_t width = 256;

    ze_image_desc_t zeDesc = {ZE_STRUCTURE_TYPE_IMAGE_DESC,
                              nullptr,
                              ZE_IMAGE_FLAG_KERNEL_WRITE,
                              ZE_IMAGE_TYPE_BUFFER,
                              {ZE_IMAGE_FORMAT_LAYOUT_32, ZE_IMAGE_FORMAT_TYPE_UINT,
                               ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G,
                               ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_A},
                              width,
                              0,
                              0,
                              7,
                              0};

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &zeDesc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    EXPECT_FALSE(imageHW->imageFromBuffer);
    EXPECT_TRUE(imageHW->imgInfo.linearStorage);
    EXPECT_EQ(NEO::ImageType::image1DBuffer, imageHW->imgInfo.imgDesc.imageType);

    auto expectedRowPitch = width;
    EXPECT_EQ(expectedRowPitch, imageHW->imgInfo.rowPitch);
    EXPECT_EQ(imageHW->imgInfo.rowPitch, imageHW->imgInfo.slicePitch);
    EXPECT_EQ(0u, imageHW->imgInfo.offset);
    EXPECT_EQ(width / sizeof(uint32_t), imageHW->imgInfo.imgDesc.imageWidth);
    EXPECT_EQ(1u, imageHW->imgInfo.imgDesc.imageHeight);
    EXPECT_EQ(1u, imageHW->imgInfo.imgDesc.imageDepth);
    EXPECT_EQ(0u, imageHW->imgInfo.imgDesc.imageArraySize);
    EXPECT_EQ(width / sizeof(uint32_t), imageHW->getImageDesc().width);
    EXPECT_EQ(1u, imageHW->getImageDesc().height);
    EXPECT_EQ(1u, imageHW->getImageDesc().depth);

    ze_image_memory_properties_exp_t memoryProperties = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, imageHW->getMemoryProperties(&memoryProperties));
    EXPECT_EQ(width, memoryProperties.size);
    EXPECT_EQ(width, memoryProperties.rowPitch);
    EXPECT_EQ(width, memoryProperties.slicePitch);

    auto allocation = imageHW->getAllocation();
    ASSERT_NE(nullptr, allocation);
    EXPECT_EQ(NEO::AllocationType::buffer, allocation->getAllocationType());
    EXPECT_GE(allocation->getUnderlyingBufferSize(), expectedRowPitch);
    EXPECT_EQ(nullptr, device->getDriverHandle()->getSvmAllocsManager()->getSVMAlloc(reinterpret_cast<void *>(allocation->getGpuAddress())));
}

HWTEST2_F(ImageCreate, givenBufferTypeWithoutPitchedPtrWhenCreatingImageViewThenUnsupportedFeatureReturned, ImageSupport) {
    ze_image_desc_t zeDesc = {};
    zeDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    zeDesc.type = ZE_IMAGE_TYPE_BUFFER;
    zeDesc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_32;
    zeDesc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
    zeDesc.width = 256;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    ASSERT_EQ(ZE_RESULT_SUCCESS, imageHW->initialize(device, &zeDesc));
    ASSERT_FALSE(imageHW->imageFromBuffer);

    ze_image_desc_t viewDesc = zeDesc;
    viewDesc.width = zeDesc.width / sizeof(uint32_t);
    viewDesc.height = 1;
    viewDesc.depth = 1;
    for (const auto viewType : {ZE_IMAGE_TYPE_1D, ZE_IMAGE_TYPE_2D}) {
        viewDesc.type = viewType;
        ze_image_handle_t viewHandle = nullptr;
        EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, imageHW->createView(device, &viewDesc, &viewHandle)) << viewType;
        EXPECT_EQ(nullptr, viewHandle);
    }
}

HWTEST2_F(ImageCreate, givenLargeBufferImageWhenCreatingCopySurfaceThenBufferTypeAndFullLengthArePreserved, ImageSupport) {
    using RENDER_SURFACE_STATE = typename FamilyType::RENDER_SURFACE_STATE;
    if (device->getGfxCoreHelper().isReducedSurfaceStateInUse(device->getNEODevice()->getRootDeviceEnvironment())) {
        GTEST_SKIP();
    }
    ze_image_desc_t zeDesc = {};
    zeDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    zeDesc.type = ZE_IMAGE_TYPE_BUFFER;
    zeDesc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8;
    zeDesc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
    zeDesc.width = 32768;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    ASSERT_EQ(ZE_RESULT_SUCCESS, imageHW->initialize(device, &zeDesc));

    const auto &surface = imageHW->getSurfaceState();
    const auto &copySurface = imageHW->getRedescribedSurfaceState();
    EXPECT_EQ(RENDER_SURFACE_STATE::SURFACE_TYPE_SURFTYPE_BUFFER, surface.getSurfaceType());
    EXPECT_EQ(RENDER_SURFACE_STATE::SURFACE_TYPE_SURFTYPE_BUFFER, copySurface.getSurfaceType());
    EXPECT_EQ(surface.getWidth(), copySurface.getWidth());
    EXPECT_EQ(surface.getHeight(), copySurface.getHeight());
    EXPECT_EQ(surface.getDepth(), copySurface.getDepth());
    EXPECT_EQ(surface.getSurfaceBaseAddress(), copySurface.getSurfaceBaseAddress());
    EXPECT_EQ(zeDesc.width, imageHW->getImageInfo().imgDesc.imageWidth);
    EXPECT_EQ(zeDesc.width, imageHW->getImageInfo().size);
}

HWTEST2_F(ImageCreate, givenBufferImageLargerThanMaxMemAllocSizeWhenImageCreateThenUnsupportedSizeReturned, ImageSupport) {
    constexpr uint64_t texelSize = sizeof(uint32_t);
    const uint64_t maxMemAllocSize = device->getNEODevice()->getDeviceInfo().maxMemAllocSize;

    ze_image_desc_t zeDesc = {};
    zeDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    zeDesc.type = ZE_IMAGE_TYPE_BUFFER;
    zeDesc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_32;
    zeDesc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
    zeDesc.width = (maxMemAllocSize / texelSize + 1u) * texelSize;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_SIZE, imageHW->initialize(device, &zeDesc));
    EXPECT_EQ(nullptr, imageHW->getAllocation());
}

HWTEST2_F(ImageCreate, givenBufferTypeWithoutPitchedPtrWhenImportingSharedHandleThenInvalidArgumentReturned, ImageSupport) {
    ze_external_memory_import_fd_t importFd = {};
    importFd.stype = ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMPORT_FD;
    importFd.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_DMA_BUF;
    importFd.fd = 1;

    ze_image_desc_t zeDesc = {ZE_STRUCTURE_TYPE_IMAGE_DESC,
                              &importFd,
                              0,
                              ZE_IMAGE_TYPE_BUFFER,
                              {ZE_IMAGE_FORMAT_LAYOUT_32, ZE_IMAGE_FORMAT_TYPE_UINT,
                               ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G,
                               ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_A},
                              256,
                              1,
                              1,
                              0,
                              0};

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &zeDesc);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, ret);
    EXPECT_EQ(nullptr, imageHW->getAllocation());
}

HWTEST2_F(ImageCreate, givenBindlessBufferTypeWithoutPitchedPtrWhenImageCreateThenImageSizedBindlessSlotIsAllocated, ImageSupport) {
    auto bindlessHelper = new MockBindlesHeapsHelper(neoDevice,
                                                     neoDevice->getNumGenericSubDevices() > 1);
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->bindlessHeapsHelper.reset(bindlessHelper);

    ze_image_bindless_exp_desc_t bindlessExtDesc = {};
    bindlessExtDesc.stype = ZE_STRUCTURE_TYPE_BINDLESS_IMAGE_EXP_DESC;
    bindlessExtDesc.pNext = nullptr;
    bindlessExtDesc.flags = ZE_IMAGE_BINDLESS_EXP_FLAG_BINDLESS;

    ze_image_desc_t zeDesc = {ZE_STRUCTURE_TYPE_IMAGE_DESC,
                              &bindlessExtDesc,
                              ZE_IMAGE_FLAG_KERNEL_WRITE,
                              ZE_IMAGE_TYPE_BUFFER,
                              {ZE_IMAGE_FORMAT_LAYOUT_32, ZE_IMAGE_FORMAT_TYPE_UINT,
                               ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G,
                               ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_A},
                              256,
                              1,
                              1,
                              0,
                              0};

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &zeDesc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    EXPECT_TRUE(imageHW->bindlessImage);
    EXPECT_FALSE(imageHW->imageFromBuffer);
    ASSERT_NE(nullptr, imageHW->getAllocation());
    EXPECT_EQ(NEO::AllocationType::buffer, imageHW->getAllocation()->getAllocationType());

    auto ssHeapInfo = imageHW->getBindlessSlot();
    ASSERT_NE(nullptr, ssHeapInfo);
    const auto surfaceStateSize = device->getGfxCoreHelper().getRenderSurfaceStateSize(neoDevice->getRootDeviceEnvironment());
    EXPECT_EQ(NEO::BindlessImageSlot::max * surfaceStateSize, ssHeapInfo->ssSize);
    EXPECT_EQ(std::numeric_limits<uint64_t>::max(), imageHW->getAllocation()->getBindlessOffset());

    uint64_t deviceOffset = 0;
    ret = imageHW->getDeviceOffset(&deviceOffset);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);
    EXPECT_EQ(ssHeapInfo->surfaceStateOffset, deviceOffset);
}

HWTEST2_F(ImageCreate, givenBufferSizeWithoutWholeTexelsWhenImageCreateThenInvalidArgumentReturned, ImageSupport) {
    constexpr size_t storageSize = MemoryConstants::pageSize;
    void *ptr = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocDeviceMem(device, &deviceDesc, storageSize, 0, &ptr));

    ze_image_pitched_exp_desc_t pitchedDesc = {ZE_STRUCTURE_TYPE_PITCHED_IMAGE_EXP_DESC};
    pitchedDesc.ptr = ptr;

    ze_image_desc_t zeDesc = {};
    zeDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    zeDesc.pNext = &pitchedDesc;
    zeDesc.type = ZE_IMAGE_TYPE_BUFFER;
    zeDesc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_32;
    zeDesc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;

    for (const uint64_t width : {uint64_t{0u}, uint64_t{6u}}) {
        zeDesc.width = width;
        auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
        EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, imageHW->initialize(device, &zeDesc)) << width;
        EXPECT_FALSE(imageHW->imageFromBuffer) << width;
    }

    zeDesc.width = 8u;
    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    EXPECT_EQ(ZE_RESULT_SUCCESS, imageHW->initialize(device, &zeDesc));
    EXPECT_EQ(2u, imageHW->getImageInfo().imgDesc.imageWidth);
    imageHW.reset();

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(ptr));
}

HWTEST2_F(ImageCreate, givenBufferTypeWithMipLevelsWhenImageCreateThenInvalidArgumentReturned, ImageSupport) {
    constexpr size_t storageSize = 256u;
    void *ptr = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocDeviceMem(device, &deviceDesc, storageSize, 0, &ptr));

    ze_image_pitched_exp_desc_t pitchedDesc = {ZE_STRUCTURE_TYPE_PITCHED_IMAGE_EXP_DESC};
    pitchedDesc.ptr = ptr;

    ze_image_desc_t zeDesc = {};
    zeDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    zeDesc.pNext = &pitchedDesc;
    zeDesc.type = ZE_IMAGE_TYPE_BUFFER;
    zeDesc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_32;
    zeDesc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
    zeDesc.width = storageSize;
    zeDesc.miplevels = 4;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, imageHW->initialize(device, &zeDesc));
    EXPECT_FALSE(imageHW->imageFromBuffer);

    zeDesc.miplevels = 1;
    imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    EXPECT_EQ(ZE_RESULT_SUCCESS, imageHW->initialize(device, &zeDesc));
    imageHW.reset();

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(ptr));
}

HWTEST2_F(ImageCreate, givenBufferImageWhoseTexelWidthExceedsUint32WhenImageCreateThenUnsupportedSizeReturned, ImageSupport) {
    ze_image_desc_t zeDesc = {};
    zeDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    zeDesc.type = ZE_IMAGE_TYPE_BUFFER;
    zeDesc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8;
    zeDesc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
    zeDesc.width = static_cast<uint64_t>(std::numeric_limits<uint32_t>::max()) + 1u;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_SIZE, imageHW->initialize(device, &zeDesc));
    EXPECT_EQ(nullptr, imageHW->getAllocation());
}

HWTEST2_F(ImageCreate, givenBufferTypeWithMediaLayoutWhenImageCreateThenUnsupportedImageFormatReturned, ImageSupport) {
    ze_image_desc_t zeDesc = {};
    zeDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    zeDesc.type = ZE_IMAGE_TYPE_BUFFER;
    zeDesc.width = 256;

    for (uint32_t layout = ZE_IMAGE_FORMAT_LAYOUT_Y8; layout <= ZE_IMAGE_FORMAT_LAYOUT_BRGP; ++layout) {
        zeDesc.format.layout = static_cast<ze_image_format_layout_t>(layout);
        auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
        EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_IMAGE_FORMAT, imageHW->initialize(device, &zeDesc)) << layout;
        EXPECT_EQ(nullptr, imageHW->getAllocation());
    }
}

HWTEST2_P(ImageCreateUsmPool, givenBufferTypeWithPitchedPtrWhenCreatingImageViewThenUnsupportedFeatureReturned, ImageSupport) {
    const size_t width = 64;
    const size_t size = width * sizeof(uint32_t);
    void *ptr = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocDeviceMem(device, &deviceDesc, size, 0, &ptr));

    ze_image_pitched_exp_desc_t pitchedDesc = {};
    pitchedDesc.stype = ZE_STRUCTURE_TYPE_PITCHED_IMAGE_EXP_DESC;
    pitchedDesc.ptr = ptr;

    ze_image_desc_t zeDesc = {};
    zeDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    zeDesc.pNext = &pitchedDesc;
    zeDesc.type = ZE_IMAGE_TYPE_BUFFER;
    zeDesc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_32;
    zeDesc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
    zeDesc.width = size;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    ASSERT_EQ(ZE_RESULT_SUCCESS, imageHW->initialize(device, &zeDesc));
    EXPECT_TRUE(imageHW->imageFromBuffer);

    ze_image_desc_t viewDesc = zeDesc;
    viewDesc.pNext = nullptr;
    viewDesc.type = ZE_IMAGE_TYPE_1D;
    viewDesc.width = width;
    viewDesc.height = 1;
    viewDesc.depth = 1;
    ze_image_handle_t viewHandle = nullptr;
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, imageHW->createView(device, &viewDesc, &viewHandle));
    EXPECT_EQ(nullptr, viewHandle);

    imageHW.reset(nullptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(ptr));
}

HWTEST2_F(ImageCreate, givenBufferTypeWithThreeChannelLayoutWithPitchedPtrWhenImageCreateThenUnsupportedImageFormatReturned, ImageSupport) {
    constexpr size_t width = 64u;
    void *ptr = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocDeviceMem(device, &deviceDesc, width * 6, 0, &ptr));

    ze_image_pitched_exp_desc_t pitchedDesc = {};
    pitchedDesc.stype = ZE_STRUCTURE_TYPE_PITCHED_IMAGE_EXP_DESC;
    pitchedDesc.ptr = ptr;

    for (auto layout : {ZE_IMAGE_FORMAT_LAYOUT_8_8_8, ZE_IMAGE_FORMAT_LAYOUT_16_16_16}) {
        ze_image_desc_t desc = {ZE_STRUCTURE_TYPE_IMAGE_DESC,
                                &pitchedDesc,
                                0,
                                ZE_IMAGE_TYPE_BUFFER,
                                {layout, ZE_IMAGE_FORMAT_TYPE_UINT,
                                 ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G,
                                 ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_1},
                                width * 6,
                                1,
                                1,
                                0,
                                0};

        Image *imagePtr = nullptr;
        EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_IMAGE_FORMAT, Image::create(device, &desc, &imagePtr));
        EXPECT_EQ(nullptr, imagePtr);
    }

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(ptr));
}

HWTEST2_F(ImageCreate, givenBufferTypeWithThreeChannelLayoutWithoutPitchedPtrWhenImageCreateThenWidthIsCountedInPackedTexels, ImageSupport) {
    constexpr uint64_t widthInTexels = 5u;

    for (auto [layout, hostTexelSize] : {std::pair{ZE_IMAGE_FORMAT_LAYOUT_8_8_8, 3u}, std::pair{ZE_IMAGE_FORMAT_LAYOUT_16_16_16, 6u}}) {
        ze_image_desc_t desc = {ZE_STRUCTURE_TYPE_IMAGE_DESC,
                                nullptr,
                                0,
                                ZE_IMAGE_TYPE_BUFFER,
                                {layout, ZE_IMAGE_FORMAT_TYPE_UINT,
                                 ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G,
                                 ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_1},
                                widthInTexels * hostTexelSize,
                                1,
                                1,
                                0,
                                0};

        Image *imagePtr = nullptr;
        ASSERT_EQ(ZE_RESULT_SUCCESS, Image::create(device, &desc, &imagePtr)) << layout;
        EXPECT_EQ(widthInTexels, imagePtr->getImageInfo().imgDesc.imageWidth) << layout;
        imagePtr->destroy();
    }
}

HWTEST2_F(ImageCreate, givenBufferTypeWiderThanMax1dWidthWhenImageCreatedThenRedescribedSurfaceStateIsBufferMatchingImageSurfaceState, SupportsLegacyRenderSurfaceStateAndImageSupport) {
    using RENDER_SURFACE_STATE = typename FamilyType::RENDER_SURFACE_STATE;

    constexpr size_t width = 65536u;
    void *ptr = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocDeviceMem(device, &deviceDesc, width, 0, &ptr));

    ze_image_pitched_exp_desc_t pitchedDesc = {};
    pitchedDesc.stype = ZE_STRUCTURE_TYPE_PITCHED_IMAGE_EXP_DESC;
    pitchedDesc.ptr = ptr;

    ze_image_desc_t desc = {ZE_STRUCTURE_TYPE_IMAGE_DESC,
                            &pitchedDesc,
                            0,
                            ZE_IMAGE_TYPE_BUFFER,
                            {ZE_IMAGE_FORMAT_LAYOUT_8, ZE_IMAGE_FORMAT_TYPE_UINT,
                             ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_0,
                             ZE_IMAGE_FORMAT_SWIZZLE_0, ZE_IMAGE_FORMAT_SWIZZLE_1},
                            width,
                            1,
                            1,
                            0,
                            0};
    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    ASSERT_EQ(ZE_RESULT_SUCCESS, imageHW->initialize(device, &desc));

    const auto &imageSurfaceState = imageHW->getSurfaceState();
    const auto &redescribedSurfaceState = imageHW->getRedescribedSurfaceState();
    EXPECT_EQ(RENDER_SURFACE_STATE::SURFACE_TYPE_SURFTYPE_BUFFER, imageSurfaceState.getSurfaceType());
    EXPECT_EQ(RENDER_SURFACE_STATE::SURFACE_TYPE_SURFTYPE_BUFFER, redescribedSurfaceState.getSurfaceType());
    EXPECT_EQ(imageSurfaceState.getWidth(), redescribedSurfaceState.getWidth());
    EXPECT_EQ(imageSurfaceState.getHeight(), redescribedSurfaceState.getHeight());
    EXPECT_EQ(imageSurfaceState.getDepth(), redescribedSurfaceState.getDepth());
    EXPECT_EQ(imageSurfaceState.getSurfacePitch(), redescribedSurfaceState.getSurfacePitch());

    imageHW.reset();
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(ptr));
}

HWTEST2_P(ImageCreateUsmPool, GivenBufferTypeWithPitchedPtrWhenImageCreatedThenImageFromBufferIsCreated, ImageSupport) {
    const size_t width = 256;
    const size_t depth = 1;

    const size_t size = width * sizeof(uint32_t);
    void *ptr = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    auto ret = context->allocDeviceMem(device,
                                       &deviceDesc,
                                       size,
                                       0,
                                       &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, ret);

    auto allocData = device->getDriverHandle()->getSvmAllocsManager()->getSVMAlloc(ptr);
    ASSERT_NE(nullptr, allocData);

    ze_image_pitched_exp_desc_t pitchedDesc = {};
    pitchedDesc.stype = ZE_STRUCTURE_TYPE_PITCHED_IMAGE_EXP_DESC;
    pitchedDesc.ptr = ptr;

    ze_image_desc_t srcImgDesc = {ZE_STRUCTURE_TYPE_IMAGE_DESC,
                                  &pitchedDesc,
                                  ZE_IMAGE_FLAG_KERNEL_WRITE,
                                  ZE_IMAGE_TYPE_BUFFER,
                                  {ZE_IMAGE_FORMAT_LAYOUT_32, ZE_IMAGE_FORMAT_TYPE_UINT,
                                   ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G,
                                   ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_A},
                                  size,
                                  1,
                                  depth,
                                  0,
                                  0};
    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    ret = imageHW->initialize(device, &srcImgDesc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    EXPECT_FALSE(imageHW->bindlessImage);
    EXPECT_TRUE(imageHW->imageFromBuffer);
    EXPECT_TRUE(imageHW->imgInfo.linearStorage);

    auto expectedRowPitch = width * imageHW->imgInfo.surfaceFormat->imageElementSizeInBytes;
    EXPECT_EQ(expectedRowPitch, imageHW->imgInfo.rowPitch);
    EXPECT_EQ(imageHW->imgInfo.rowPitch, imageHW->imgInfo.slicePitch);

    EXPECT_EQ(allocData->gpuAllocations.getGraphicsAllocation(device->getNEODevice()->getRootDeviceIndex()), imageHW->getAllocation());

    imageHW.reset(nullptr);

    ret = context->freeMem(ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, ret);
}

HWTEST2_P(ImageCreateUsmPool, Given2dTypeWithPitchedPtrWhenImageCreatedThenImageFromBufferIsCreated, ImageSupport) {
    const size_t width = 256;
    const size_t height = 64;
    const size_t depth = 1;

    const size_t size = width * height * sizeof(uint32_t);
    void *ptr = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    auto ret = context->allocDeviceMem(device,
                                       &deviceDesc,
                                       size,
                                       0,
                                       &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, ret);

    auto allocData = device->getDriverHandle()->getSvmAllocsManager()->getSVMAlloc(ptr);
    ASSERT_NE(nullptr, allocData);

    ze_image_pitched_exp_desc_t pitchedDesc = {};
    pitchedDesc.stype = ZE_STRUCTURE_TYPE_PITCHED_IMAGE_EXP_DESC;
    pitchedDesc.ptr = ptr;

    ze_image_desc_t srcImgDesc = {ZE_STRUCTURE_TYPE_IMAGE_DESC,
                                  &pitchedDesc,
                                  ZE_IMAGE_FLAG_KERNEL_WRITE,
                                  ZE_IMAGE_TYPE_2D,
                                  {ZE_IMAGE_FORMAT_LAYOUT_32, ZE_IMAGE_FORMAT_TYPE_UINT,
                                   ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G,
                                   ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_A},
                                  width,
                                  height,
                                  depth,
                                  0,
                                  0};
    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    ret = imageHW->initialize(device, &srcImgDesc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    EXPECT_FALSE(imageHW->bindlessImage);
    EXPECT_TRUE(imageHW->imageFromBuffer);
    EXPECT_TRUE(imageHW->imgInfo.linearStorage);

    auto minRowPitch = width * imageHW->imgInfo.surfaceFormat->imageElementSizeInBytes;
    EXPECT_GE(imageHW->imgInfo.rowPitch, minRowPitch);
    EXPECT_EQ(imageHW->imgInfo.rowPitch * height, imageHW->imgInfo.slicePitch);

    EXPECT_EQ(allocData->gpuAllocations.getGraphicsAllocation(device->getNEODevice()->getRootDeviceIndex()), imageHW->getAllocation());

    imageHW.reset(nullptr);

    ret = context->freeMem(ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, ret);
}

HWTEST2_P(ImageCreateUsmPool, Given2dTypeWithPitchedPtrWhenImageCreatedThenQPitchIsNotProgrammed, SupportsLegacyRenderSurfaceStateAndImageSupport) {
    // A non-array 2D surface has a single slice, so there is no slice distance
    // to describe and QPitch stays out of the surface state.
    const size_t width = 256;
    const size_t height = 64;

    const size_t size = width * height * sizeof(uint32_t) * 2;
    void *ptr = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    auto ret = context->allocDeviceMem(device, &deviceDesc, size, 0, &ptr);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    ze_image_pitched_exp_desc_t pitchedDesc = {};
    pitchedDesc.stype = ZE_STRUCTURE_TYPE_PITCHED_IMAGE_EXP_DESC;
    pitchedDesc.ptr = ptr;

    ze_image_desc_t srcImgDesc = {ZE_STRUCTURE_TYPE_IMAGE_DESC,
                                  &pitchedDesc,
                                  ZE_IMAGE_FLAG_KERNEL_WRITE,
                                  ZE_IMAGE_TYPE_2D,
                                  {ZE_IMAGE_FORMAT_LAYOUT_32, ZE_IMAGE_FORMAT_TYPE_UINT,
                                   ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G,
                                   ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_A},
                                  width,
                                  height,
                                  1,
                                  0,
                                  0};
    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    ret = imageHW->initialize(device, &srcImgDesc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    EXPECT_TRUE(imageHW->imageFromBuffer);
    EXPECT_EQ(0u, imageHW->imgInfo.qPitch);
    EXPECT_EQ(0u, imageHW->getSurfaceState().getSurfaceQPitch());

    imageHW.reset(nullptr);

    ret = context->freeMem(ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, ret);
}

HWTEST2_P(ImageCreateUsmPool, Given3dTypeWithPitchedPtrWhenImageCreatedThenQPitchDescribesTheSlicePitch, SupportsLegacyRenderSurfaceStateAndImageSupport) {
    using RENDER_SURFACE_STATE = typename FamilyType::RENDER_SURFACE_STATE;

    // A 3D surface reaches its slices through QPitch rather than a byte slice
    // pitch, so the rows per slice have to end up in the surface state.
    const size_t width = 256;
    const size_t height = 64; // whole number of QPitch-aligned rows
    const size_t depth = 8;

    auto bindlessHelper = new MockBindlesHeapsHelper(neoDevice,
                                                     neoDevice->getNumGenericSubDevices() > 1);
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->bindlessHeapsHelper.reset(bindlessHelper);

    const size_t size = width * height * depth * sizeof(uint32_t) * 2;
    void *ptr = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    auto ret = context->allocDeviceMem(device, &deviceDesc, size, 0, &ptr);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    ze_image_pitched_exp_desc_t pitchedDesc = {};
    pitchedDesc.stype = ZE_STRUCTURE_TYPE_PITCHED_IMAGE_EXP_DESC;
    pitchedDesc.ptr = ptr;

    ze_image_bindless_exp_desc_t bindlessExtDesc = {};
    bindlessExtDesc.stype = ZE_STRUCTURE_TYPE_BINDLESS_IMAGE_EXP_DESC;
    bindlessExtDesc.pNext = &pitchedDesc;
    bindlessExtDesc.flags = ZE_IMAGE_BINDLESS_EXP_FLAG_BINDLESS;

    ze_image_desc_t srcImgDesc = {ZE_STRUCTURE_TYPE_IMAGE_DESC,
                                  &bindlessExtDesc,
                                  ZE_IMAGE_FLAG_KERNEL_WRITE,
                                  ZE_IMAGE_TYPE_3D,
                                  {ZE_IMAGE_FORMAT_LAYOUT_32, ZE_IMAGE_FORMAT_TYPE_UINT,
                                   ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G,
                                   ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_A},
                                  width,
                                  height,
                                  depth,
                                  0,
                                  0};
    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    ret = imageHW->initialize(device, &srcImgDesc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    EXPECT_TRUE(imageHW->imageFromBuffer);
    ASSERT_NE(0u, imageHW->imgInfo.rowPitch);
    EXPECT_EQ(imageHW->imgInfo.rowPitch * height, imageHW->imgInfo.slicePitch);

    const uint32_t expectedQPitch = static_cast<uint32_t>(imageHW->imgInfo.slicePitch / imageHW->imgInfo.rowPitch);
    EXPECT_EQ(expectedQPitch, imageHW->imgInfo.qPitch);
    EXPECT_EQ(0u, expectedQPitch % RENDER_SURFACE_STATE::SURFACEQPITCH_ALIGN_SIZE);
    EXPECT_EQ(expectedQPitch, imageHW->getSurfaceState().getSurfaceQPitch());

    imageHW.reset(nullptr);

    ret = context->freeMem(ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, ret);
}

HWTEST2_P(ImageCreateUsmPool, Given3dTypeWithPitchedPtrAndCustomPitchesWhenImageCreatedThenQPitchDescribesTheCustomSlicePitch, SupportsLegacyRenderSurfaceStateAndImageSupport) {
    const size_t width = 256;
    const size_t height = 64;
    const size_t depth = 8;
    const size_t customRowPitch = 2048; // wider than the tight row
    const size_t rowsPerSlice = 68;     // taller than the image, still QPitch aligned
    const size_t customSlicePitch = customRowPitch * rowsPerSlice;

    auto bindlessHelper = new MockBindlesHeapsHelper(neoDevice,
                                                     neoDevice->getNumGenericSubDevices() > 1);
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->bindlessHeapsHelper.reset(bindlessHelper);

    const size_t size = customSlicePitch * depth;
    void *ptr = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    auto ret = context->allocDeviceMem(device, &deviceDesc, size, 0, &ptr);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    ze_custom_pitch_exp_desc_t customPitchDesc = {};
    customPitchDesc.stype = ZE_STRUCTURE_TYPE_CUSTOM_PITCH_EXP_DESC;
    customPitchDesc.rowPitch = customRowPitch;
    customPitchDesc.slicePitch = customSlicePitch;

    ze_image_pitched_exp_desc_t pitchedDesc = {};
    pitchedDesc.stype = ZE_STRUCTURE_TYPE_PITCHED_IMAGE_EXP_DESC;
    pitchedDesc.pNext = &customPitchDesc;
    pitchedDesc.ptr = ptr;

    ze_image_bindless_exp_desc_t bindlessExtDesc = {};
    bindlessExtDesc.stype = ZE_STRUCTURE_TYPE_BINDLESS_IMAGE_EXP_DESC;
    bindlessExtDesc.pNext = &pitchedDesc;
    bindlessExtDesc.flags = ZE_IMAGE_BINDLESS_EXP_FLAG_BINDLESS;

    ze_image_desc_t srcImgDesc = {ZE_STRUCTURE_TYPE_IMAGE_DESC,
                                  &bindlessExtDesc,
                                  ZE_IMAGE_FLAG_KERNEL_WRITE,
                                  ZE_IMAGE_TYPE_3D,
                                  {ZE_IMAGE_FORMAT_LAYOUT_32, ZE_IMAGE_FORMAT_TYPE_UINT,
                                   ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G,
                                   ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_A},
                                  width,
                                  height,
                                  depth,
                                  0,
                                  0};
    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    ret = imageHW->initialize(device, &srcImgDesc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    EXPECT_TRUE(imageHW->imageFromBuffer);
    EXPECT_EQ(customRowPitch, imageHW->imgInfo.rowPitch);
    EXPECT_EQ(customSlicePitch, imageHW->imgInfo.slicePitch);
    EXPECT_EQ(rowsPerSlice, imageHW->imgInfo.qPitch);
    EXPECT_EQ(rowsPerSlice, imageHW->getSurfaceState().getSurfaceQPitch());

    imageHW.reset(nullptr);

    ret = context->freeMem(ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, ret);
}

HWTEST2_P(ImageCreateUsmPool, Given3dTypeWithPitchedPtrAndIndescribableSlicePitchWhenImageCreatedThenErrorIsReturned, ImageSupport) {
    const size_t width = 256;
    const size_t height = 64;
    const size_t depth = 8;
    const size_t customRowPitch = 2048;

    auto bindlessHelper = new MockBindlesHeapsHelper(neoDevice,
                                                     neoDevice->getNumGenericSubDevices() > 1);
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->bindlessHeapsHelper.reset(bindlessHelper);

    const size_t size = customRowPitch * (height + 4) * depth;
    void *ptr = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    auto ret = context->allocDeviceMem(device, &deviceDesc, size, 0, &ptr);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    // QPitch is programmed in units of SURFACEQPITCH_ALIGN_SIZE rows and drops
    // the remainder, so neither of these slice pitches can be described.
    const size_t indescribableSlicePitches[] = {
        customRowPitch * 19,   // whole rows, but not a multiple of the alignment
        customRowPitch * 4 + 1 // not a whole number of rows at all
    };

    for (const size_t slicePitch : indescribableSlicePitches) {
        ze_custom_pitch_exp_desc_t customPitchDesc = {};
        customPitchDesc.stype = ZE_STRUCTURE_TYPE_CUSTOM_PITCH_EXP_DESC;
        customPitchDesc.rowPitch = customRowPitch;
        customPitchDesc.slicePitch = slicePitch;

        ze_image_pitched_exp_desc_t pitchedDesc = {};
        pitchedDesc.stype = ZE_STRUCTURE_TYPE_PITCHED_IMAGE_EXP_DESC;
        pitchedDesc.pNext = &customPitchDesc;
        pitchedDesc.ptr = ptr;

        ze_image_bindless_exp_desc_t bindlessExtDesc = {};
        bindlessExtDesc.stype = ZE_STRUCTURE_TYPE_BINDLESS_IMAGE_EXP_DESC;
        bindlessExtDesc.pNext = &pitchedDesc;
        bindlessExtDesc.flags = ZE_IMAGE_BINDLESS_EXP_FLAG_BINDLESS;

        ze_image_desc_t srcImgDesc = {ZE_STRUCTURE_TYPE_IMAGE_DESC,
                                      &bindlessExtDesc,
                                      ZE_IMAGE_FLAG_KERNEL_WRITE,
                                      ZE_IMAGE_TYPE_3D,
                                      {ZE_IMAGE_FORMAT_LAYOUT_32, ZE_IMAGE_FORMAT_TYPE_UINT,
                                       ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G,
                                       ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_A},
                                      width,
                                      height,
                                      depth,
                                      0,
                                      0};
        auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
        EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, imageHW->initialize(device, &srcImgDesc))
            << "slicePitch=" << slicePitch;
    }

    ret = context->freeMem(ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, ret);
}

HWTEST_F(ImageCreate, givenValidImageDescriptionWhenImageCreateWithUnsupportedImageThenNullPtrImageIsReturned) {
    ze_image_desc_t zeDesc = {};
    zeDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    zeDesc.arraylevels = 1u;
    zeDesc.depth = 1u;
    zeDesc.height = 1u;
    zeDesc.width = 1u;
    zeDesc.miplevels = 1u;
    zeDesc.type = ZE_IMAGE_TYPE_2DARRAY;
    zeDesc.flags = ZE_IMAGE_FLAG_BIAS_UNCACHED;

    zeDesc.format = {ZE_IMAGE_FORMAT_LAYOUT_P216};

    Image *imagePtr;
    auto result = Image::create(device, &zeDesc, &imagePtr);

    ASSERT_EQ(result, ZE_RESULT_ERROR_UNSUPPORTED_IMAGE_FORMAT);
    ASSERT_EQ(imagePtr, nullptr);
}

class TestImageFormats : public DeviceFixture, public testing::TestWithParam<std::pair<ze_image_format_layout_t, ze_image_format_type_t>> {
  public:
    void SetUp() override {
        DeviceFixture::setUp();
    }

    void TearDown() override {
        DeviceFixture::tearDown();
    }
};

HWTEST2_F(ImageCreate, givenDifferentSwizzleFormatWhenImageInitializeThenCorrectSwizzleInRSSIsSet, SupportsLegacyRenderSurfaceState) {
    using RENDER_SURFACE_STATE = typename FamilyType::RENDER_SURFACE_STATE;

    ze_image_desc_t desc = {};

    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.type = ZE_IMAGE_TYPE_3D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
    desc.width = 11;
    desc.height = 13;
    desc.depth = 17;

    desc.format.x = ZE_IMAGE_FORMAT_SWIZZLE_A;
    desc.format.y = ZE_IMAGE_FORMAT_SWIZZLE_0;
    desc.format.z = ZE_IMAGE_FORMAT_SWIZZLE_1;
    desc.format.w = ZE_IMAGE_FORMAT_SWIZZLE_X;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &desc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    auto surfaceState = &imageHW->getSurfaceState();

    ASSERT_EQ(surfaceState->getShaderChannelSelectRed(),
              RENDER_SURFACE_STATE::SHADER_CHANNEL_SELECT_ALPHA);
    ASSERT_EQ(surfaceState->getShaderChannelSelectGreen(),
              RENDER_SURFACE_STATE::SHADER_CHANNEL_SELECT_ZERO);
    ASSERT_EQ(surfaceState->getShaderChannelSelectBlue(),
              RENDER_SURFACE_STATE::SHADER_CHANNEL_SELECT_ONE);
    ASSERT_EQ(surfaceState->getShaderChannelSelectAlpha(),
              RENDER_SURFACE_STATE::SHADER_CHANNEL_SELECT_ZERO);
}

HWTEST2_F(ImageCreate, givenYuvFormatWhenImageInitializeThenChannelSelectIsFixedRegardlessOfSwizzles, SupportsLegacyRenderSurfaceState) {
    using RENDER_SURFACE_STATE = typename FamilyType::RENDER_SURFACE_STATE;

    // Zero initialised swizzles read as R in every channel, which would replicate the luma
    // component instead of mapping Y, U and V to red, green and blue.
    const ze_image_format_swizzle_t swizzles[] = {ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_A,
                                                  ZE_IMAGE_FORMAT_SWIZZLE_0, ZE_IMAGE_FORMAT_SWIZZLE_1};
    const ze_image_format_layout_t layouts[] = {ZE_IMAGE_FORMAT_LAYOUT_NV12, ZE_IMAGE_FORMAT_LAYOUT_YUYV,
                                                ZE_IMAGE_FORMAT_LAYOUT_VYUY, ZE_IMAGE_FORMAT_LAYOUT_YVYU,
                                                ZE_IMAGE_FORMAT_LAYOUT_UYVY};

    for (const auto layout : layouts) {
        for (const auto swizzle : swizzles) {
            ze_image_desc_t desc = {};
            desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
            desc.type = ZE_IMAGE_TYPE_2D;
            desc.format.layout = layout;
            desc.format.type = ZE_IMAGE_FORMAT_TYPE_UNORM;
            desc.width = 16;
            desc.height = 16;
            desc.depth = 1;
            desc.format.x = swizzle;
            desc.format.y = swizzle;
            desc.format.z = swizzle;
            desc.format.w = swizzle;

            auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
            ASSERT_EQ(ZE_RESULT_SUCCESS, imageHW->initialize(device, &desc));

            auto surfaceState = &imageHW->getSurfaceState();
            EXPECT_EQ(surfaceState->getShaderChannelSelectRed(), RENDER_SURFACE_STATE::SHADER_CHANNEL_SELECT_RED)
                << "layout " << static_cast<uint32_t>(layout) << ", swizzle " << static_cast<uint32_t>(swizzle);
            EXPECT_EQ(surfaceState->getShaderChannelSelectGreen(), RENDER_SURFACE_STATE::SHADER_CHANNEL_SELECT_GREEN)
                << "layout " << static_cast<uint32_t>(layout) << ", swizzle " << static_cast<uint32_t>(swizzle);
            EXPECT_EQ(surfaceState->getShaderChannelSelectBlue(), RENDER_SURFACE_STATE::SHADER_CHANNEL_SELECT_BLUE)
                << "layout " << static_cast<uint32_t>(layout) << ", swizzle " << static_cast<uint32_t>(swizzle);
            EXPECT_EQ(surfaceState->getShaderChannelSelectAlpha(), RENDER_SURFACE_STATE::SHADER_CHANNEL_SELECT_ONE)
                << "layout " << static_cast<uint32_t>(layout) << ", swizzle " << static_cast<uint32_t>(swizzle);
        }
    }
}

HWTEST_F(ImageCreate, givenOutOfRangeSwizzleWhenImageInitializeThenUnsupportedImageFormatReturned) {
    // Swizzles index shaderChannelSelect, so an out of range value must be rejected instead
    // of reading past the end of the table.
    const auto outOfRange = static_cast<ze_image_format_swizzle_t>(
        ::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>::zeImageFormatSwizzleMax);
    ze_image_format_swizzle_t ze_image_format_t::*channels[] = {&ze_image_format_t::x, &ze_image_format_t::y,
                                                                &ze_image_format_t::z, &ze_image_format_t::w};

    for (const auto channel : channels) {
        ze_image_desc_t desc = {};
        desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
        desc.type = ZE_IMAGE_TYPE_2D;
        desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8;
        desc.format.type = ZE_IMAGE_FORMAT_TYPE_UNORM;
        desc.width = 16;
        desc.height = 16;
        desc.depth = 1;
        desc.format.*channel = outOfRange;

        auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
        EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_IMAGE_FORMAT, imageHW->initialize(device, &desc));
    }
}

HWTEST_F(ImageCreate, givenMediaLayoutWithOutOfRangeFormatTypeWhenImageInitializeThenTypeIsIgnored) {
    // The format type is ignored for media layouts, so an out of range one must not be rejected.
    const ze_image_format_layout_t layouts[] = {ZE_IMAGE_FORMAT_LAYOUT_Y8, ZE_IMAGE_FORMAT_LAYOUT_NV12,
                                                ZE_IMAGE_FORMAT_LAYOUT_YUYV, ZE_IMAGE_FORMAT_LAYOUT_UYVY,
                                                ZE_IMAGE_FORMAT_LAYOUT_RGBP, ZE_IMAGE_FORMAT_LAYOUT_BRGP};

    for (const auto layout : layouts) {
        ze_image_desc_t desc = {};
        desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
        desc.type = ZE_IMAGE_TYPE_2D;
        desc.format.layout = layout;
        desc.format.type = ZE_IMAGE_FORMAT_TYPE_FORCE_UINT32;
        desc.width = 16;
        desc.height = 16;
        desc.depth = 1;

        auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
        ASSERT_EQ(ZE_RESULT_SUCCESS, imageHW->initialize(device, &desc)) << "layout " << static_cast<uint32_t>(layout);

        const auto &expected = ImageFormats::formats[layout][ZE_IMAGE_FORMAT_TYPE_UNORM];
        EXPECT_EQ(expected.gmmSurfaceFormat, imageHW->getImageInfo().surfaceFormat->gmmSurfaceFormat)
            << "layout " << static_cast<uint32_t>(layout);
    }
}

HWTEST_F(ImageCreate, givenOutOfRangeFormatLayoutOrTypeWhenImageInitializeThenUnsupportedImageFormatReturned) {
    // ImageFormats::formats is indexed by the raw enum values, so an out of range layout, or an out
    // of range type on a layout that uses it, must be rejected instead of reading past the table.
    const ze_image_format_t outOfRangeFormats[] = {
        {ZE_IMAGE_FORMAT_LAYOUT_FORCE_UINT32, ZE_IMAGE_FORMAT_TYPE_UNORM},
        {ZE_IMAGE_FORMAT_LAYOUT_8, ZE_IMAGE_FORMAT_TYPE_FORCE_UINT32},
        {static_cast<ze_image_format_layout_t>(ImageFormats::maxLayoutCount), ZE_IMAGE_FORMAT_TYPE_UNORM},
        {ZE_IMAGE_FORMAT_LAYOUT_8, static_cast<ze_image_format_type_t>(ImageFormats::maxTypeCount)}};

    for (const auto &format : outOfRangeFormats) {
        ze_image_desc_t desc = {};
        desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
        desc.type = ZE_IMAGE_TYPE_2D;
        desc.format = format;
        desc.width = 16;
        desc.height = 16;
        desc.depth = 1;

        auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
        EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_IMAGE_FORMAT, imageHW->initialize(device, &desc))
            << "layout " << static_cast<uint32_t>(format.layout) << ", type " << static_cast<uint32_t>(format.type);
    }
}

HWTEST2_F(ImageCreate, givenDepthSwizzleFormatWhenImageInitializeThenCorrectSwizzleInRSSIsSet, SupportsLegacyRenderSurfaceState) {
    using RENDER_SURFACE_STATE = typename FamilyType::RENDER_SURFACE_STATE;

    ze_image_desc_t desc = {};

    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.type = ZE_IMAGE_TYPE_3D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
    desc.width = 11;
    desc.height = 13;
    desc.depth = 17;

    desc.format.x = ZE_IMAGE_FORMAT_SWIZZLE_0;
    desc.format.y = ZE_IMAGE_FORMAT_SWIZZLE_D;
    desc.format.z = ZE_IMAGE_FORMAT_SWIZZLE_1;
    desc.format.w = ZE_IMAGE_FORMAT_SWIZZLE_D;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &desc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    auto surfaceState = &imageHW->getSurfaceState();

    ASSERT_EQ(surfaceState->getShaderChannelSelectRed(),
              RENDER_SURFACE_STATE::SHADER_CHANNEL_SELECT_ZERO);
    ASSERT_EQ(surfaceState->getShaderChannelSelectGreen(),
              RENDER_SURFACE_STATE::SHADER_CHANNEL_SELECT_RED);
    ASSERT_EQ(surfaceState->getShaderChannelSelectBlue(),
              RENDER_SURFACE_STATE::SHADER_CHANNEL_SELECT_ONE);
    ASSERT_EQ(surfaceState->getShaderChannelSelectAlpha(),
              RENDER_SURFACE_STATE::SHADER_CHANNEL_SELECT_RED);
}

HWTEST2_F(ImageCreate, givenBindlessImageWhenImageInitializeThenImageImplicitArgsAreCorrectlyStoredInNewSeparateAllocation, SupportsLegacyRenderSurfaceState) {

    auto bindlessHelper = new MockBindlesHeapsHelper(neoDevice,
                                                     neoDevice->getNumGenericSubDevices() > 1);
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->bindlessHeapsHelper.reset(bindlessHelper);

    using RENDER_SURFACE_STATE = typename FamilyType::RENDER_SURFACE_STATE;

    ze_image_bindless_exp_desc_t bindlessExtDesc = {};
    bindlessExtDesc.stype = ZE_STRUCTURE_TYPE_BINDLESS_IMAGE_EXP_DESC;
    bindlessExtDesc.pNext = nullptr;
    bindlessExtDesc.flags = ZE_IMAGE_BINDLESS_EXP_FLAG_BINDLESS;

    ze_image_desc_t desc = {};
    desc.pNext = &bindlessExtDesc;

    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.type = ZE_IMAGE_TYPE_3D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
    desc.width = 11;
    desc.height = 13;
    desc.depth = 17;

    desc.format.x = ZE_IMAGE_FORMAT_SWIZZLE_A;
    desc.format.y = ZE_IMAGE_FORMAT_SWIZZLE_0;
    desc.format.z = ZE_IMAGE_FORMAT_SWIZZLE_1;
    desc.format.w = ZE_IMAGE_FORMAT_SWIZZLE_X;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &desc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    auto imgImplicitArgsBuffer = imageHW->getImplicitArgsAllocation()->getUnderlyingBuffer();

    {
        auto imgInfo = imageHW->getImageInfo();

        auto clChannelType = getClChannelDataType(desc.format);
        auto clChannelOrder = getClChannelOrder(desc.format, false);

        ImageImplicitArgs imageImplicitArgs{};
        imageImplicitArgs.structVersion = 0;
        imageImplicitArgs.imageWidth = desc.width;
        imageImplicitArgs.imageHeight = desc.height;
        imageImplicitArgs.imageDepth = desc.depth;

        imageImplicitArgs.imageArraySize = imgInfo.imgDesc.imageArraySize;
        imageImplicitArgs.numSamples = imgInfo.imgDesc.numSamples;
        imageImplicitArgs.channelType = clChannelType;
        imageImplicitArgs.channelOrder = clChannelOrder;
        imageImplicitArgs.numMipLevels = imgInfo.imgDesc.numMipLevels;

        EXPECT_EQ(0, memcmp(ptrOffset(imgImplicitArgsBuffer, offsetof(ImageImplicitArgs, structSize)), &imageImplicitArgs.structSize, ImageImplicitArgs::getSize()));
        EXPECT_EQ(0, memcmp(ptrOffset(imgImplicitArgsBuffer, offsetof(ImageImplicitArgs, structVersion)), &imageImplicitArgs.structVersion, sizeof(imageImplicitArgs.structVersion)));
        EXPECT_EQ(0, memcmp(ptrOffset(imgImplicitArgsBuffer, offsetof(ImageImplicitArgs, imageWidth)), &imageImplicitArgs.imageWidth, sizeof(imageImplicitArgs.imageWidth)));
        EXPECT_EQ(0, memcmp(ptrOffset(imgImplicitArgsBuffer, offsetof(ImageImplicitArgs, imageHeight)), &imageImplicitArgs.imageHeight, sizeof(imageImplicitArgs.imageHeight)));
        EXPECT_EQ(0, memcmp(ptrOffset(imgImplicitArgsBuffer, offsetof(ImageImplicitArgs, imageDepth)), &imageImplicitArgs.imageDepth, sizeof(imageImplicitArgs.imageDepth)));
        EXPECT_EQ(0, memcmp(ptrOffset(imgImplicitArgsBuffer, offsetof(ImageImplicitArgs, imageArraySize)), &imageImplicitArgs.imageArraySize, sizeof(imageImplicitArgs.imageArraySize)));
        EXPECT_EQ(0, memcmp(ptrOffset(imgImplicitArgsBuffer, offsetof(ImageImplicitArgs, numSamples)), &imageImplicitArgs.numSamples, sizeof(imageImplicitArgs.numSamples)));
        EXPECT_EQ(0, memcmp(ptrOffset(imgImplicitArgsBuffer, offsetof(ImageImplicitArgs, channelType)), &imageImplicitArgs.channelType, sizeof(imageImplicitArgs.channelType)));
        EXPECT_EQ(0, memcmp(ptrOffset(imgImplicitArgsBuffer, offsetof(ImageImplicitArgs, channelOrder)), &imageImplicitArgs.channelOrder, sizeof(imageImplicitArgs.channelOrder)));
        EXPECT_EQ(0, memcmp(ptrOffset(imgImplicitArgsBuffer, offsetof(ImageImplicitArgs, numMipLevels)), &imageImplicitArgs.numMipLevels, sizeof(imageImplicitArgs.numMipLevels)));
    }
    {
        auto implicitArgsSurfaceState = &imageHW->getImplicitArgsSurfaceState();

        auto implicitArgsSurfaceStateBaseAddress = reinterpret_cast<void *>(implicitArgsSurfaceState->getSurfaceBaseAddress());
        EXPECT_EQ(imgImplicitArgsBuffer, implicitArgsSurfaceStateBaseAddress);

        auto implicitArgsSurfaceType = implicitArgsSurfaceState->getSurfaceType();
        EXPECT_EQ(RENDER_SURFACE_STATE::SURFACE_TYPE_SURFTYPE_BUFFER, implicitArgsSurfaceType);
    }
}

HWTEST_F(ImageCreate, givenBindlessModeDisabledAndNoBindlessHeapsHelperWhenImageInitializeThenImageImplicitArgsAllocationAndSurfaceStateAreNotCreated) {

    DebugManagerStateRestore restore;
    NEO::debugManager.flags.UseBindlessMode.set(0);

    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->bindlessHeapsHelper.reset();

    ze_image_desc_t desc = {};

    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.type = ZE_IMAGE_TYPE_3D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
    desc.width = 11;
    desc.height = 13;
    desc.depth = 17;

    desc.format.x = ZE_IMAGE_FORMAT_SWIZZLE_A;
    desc.format.y = ZE_IMAGE_FORMAT_SWIZZLE_0;
    desc.format.z = ZE_IMAGE_FORMAT_SWIZZLE_1;
    desc.format.w = ZE_IMAGE_FORMAT_SWIZZLE_X;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &desc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    auto imgImplicitArgsAllocation = imageHW->getImplicitArgsAllocation();
    EXPECT_EQ(nullptr, imgImplicitArgsAllocation);

    auto implicitArgsSurfaceState = &imageHW->getImplicitArgsSurfaceState();
    EXPECT_EQ(nullptr, reinterpret_cast<void *>(implicitArgsSurfaceState->getSurfaceBaseAddress()));
}

HWTEST2_F(ImageAllocationDeviceQuery, givenImagesCreatedOnRootDeviceAndSubDeviceWhenQueryingImageAllocationDeviceThenCreationDeviceIsReturned, ImageSupport) {
    const auto imageDesc = createUint32Image2dDesc();

    uint32_t subDeviceCount = 2;
    ze_device_handle_t subDeviceHandles[2] = {};
    ASSERT_EQ(ZE_RESULT_SUCCESS, device->getSubDevices(&subDeviceCount, subDeviceHandles));
    ASSERT_EQ(2u, subDeviceCount);

    for (auto creationDevice : {device, Device::fromHandle(subDeviceHandles[1])}) {
        L0::Image *image = nullptr;
        ASSERT_EQ(ZE_RESULT_SUCCESS, Image::create(creationDevice, &imageDesc, &image));

        ze_intel_image_allocation_device_exp_properties_t deviceProperties{ZE_INTEL_STRUCTURE_TYPE_IMAGE_ALLOCATION_DEVICE_EXP_PROPERTIES};
        ze_image_allocation_ext_properties_t allocProperties{ZE_STRUCTURE_TYPE_IMAGE_ALLOCATION_EXT_PROPERTIES, &deviceProperties};

        EXPECT_EQ(ZE_RESULT_SUCCESS, context->getImageAllocProperties(image, &allocProperties));
        EXPECT_EQ(creationDevice->toHandle(), deviceProperties.hDevice);

        image->destroy();
    }
}

HWTEST2_F(ImageCreate, givenImageAllocationDevicePropertiesChainedBeforeUnsupportedStructureWhenQueryingThenChainedStructureIsValidated, ImageSupport) {
    const auto imageDesc = createUint32Image2dDesc();

    L0::Image *image = nullptr;
    ASSERT_EQ(ZE_RESULT_SUCCESS, Image::create(device, &imageDesc, &image));

    ze_base_properties_t unsupportedProperties{ZE_STRUCTURE_TYPE_FLOAT_ATOMIC_EXT_PROPERTIES};
    ze_intel_image_allocation_device_exp_properties_t deviceProperties{ZE_INTEL_STRUCTURE_TYPE_IMAGE_ALLOCATION_DEVICE_EXP_PROPERTIES, &unsupportedProperties};
    ze_image_allocation_ext_properties_t allocProperties{ZE_STRUCTURE_TYPE_IMAGE_ALLOCATION_EXT_PROPERTIES, &deviceProperties};

    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ENUMERATION, context->getImageAllocProperties(image, &allocProperties));

    image->destroy();
}

HWTEST_F(ImageView, givenPlanarImageWhenCreateImageViewThenProperPlaneIsCreated) {
    const size_t width = 32;
    const size_t height = 32;
    const size_t depth = 1;

    ze_image_desc_t srcImgDesc = {ZE_STRUCTURE_TYPE_IMAGE_DESC,
                                  nullptr,
                                  (ZE_IMAGE_FLAG_KERNEL_WRITE | ZE_IMAGE_FLAG_BIAS_UNCACHED),
                                  ZE_IMAGE_TYPE_2D,
                                  {ZE_IMAGE_FORMAT_LAYOUT_NV12, ZE_IMAGE_FORMAT_TYPE_UINT,
                                   ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G,
                                   ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_A},
                                  width,
                                  height,
                                  depth,
                                  0,
                                  0};

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &srcImgDesc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    ze_image_view_planar_exp_desc_t planeYdesc = {};
    planeYdesc.stype = ZE_STRUCTURE_TYPE_IMAGE_VIEW_PLANAR_EXP_DESC;
    planeYdesc.planeIndex = 0u; // Y plane

    ze_image_desc_t imageViewDescPlaneY = {ZE_STRUCTURE_TYPE_IMAGE_DESC,
                                           &planeYdesc,
                                           (ZE_IMAGE_FLAG_KERNEL_WRITE | ZE_IMAGE_FLAG_BIAS_UNCACHED),
                                           ZE_IMAGE_TYPE_2D,
                                           {ZE_IMAGE_FORMAT_LAYOUT_8, ZE_IMAGE_FORMAT_TYPE_UINT,
                                            ZE_IMAGE_FORMAT_SWIZZLE_A, ZE_IMAGE_FORMAT_SWIZZLE_B,
                                            ZE_IMAGE_FORMAT_SWIZZLE_G, ZE_IMAGE_FORMAT_SWIZZLE_R},
                                           width,
                                           height,
                                           depth,
                                           0,
                                           0};
    ze_image_handle_t planeY;

    ret = imageHW->createView(device, &imageViewDescPlaneY, &planeY);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);
    auto yPlaneDesc = static_cast<L0::Image *>(planeY)->getImageInfo().imgDesc;
    EXPECT_EQ(width, yPlaneDesc.imageWidth);
    EXPECT_EQ(height, yPlaneDesc.imageHeight);

    ze_image_view_planar_exp_desc_t planeUVdesc = {};
    planeUVdesc.stype = ZE_STRUCTURE_TYPE_IMAGE_VIEW_PLANAR_EXP_DESC;
    planeUVdesc.planeIndex = 1u; // UV plane

    ze_image_desc_t imageViewDescPlaneUV = {ZE_STRUCTURE_TYPE_IMAGE_DESC,
                                            &planeUVdesc,
                                            (ZE_IMAGE_FLAG_KERNEL_WRITE | ZE_IMAGE_FLAG_BIAS_UNCACHED),
                                            ZE_IMAGE_TYPE_2D,
                                            {ZE_IMAGE_FORMAT_LAYOUT_8_8, ZE_IMAGE_FORMAT_TYPE_UINT,
                                             ZE_IMAGE_FORMAT_SWIZZLE_A, ZE_IMAGE_FORMAT_SWIZZLE_B,
                                             ZE_IMAGE_FORMAT_SWIZZLE_G, ZE_IMAGE_FORMAT_SWIZZLE_R},
                                            width / 2,
                                            height / 2,
                                            depth,
                                            0,
                                            0};
    ze_image_handle_t planeUV;
    ret = imageHW->createView(device, &imageViewDescPlaneUV, &planeUV);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);
    auto uvPlaneDesc = static_cast<L0::Image *>(planeUV)->getImageInfo().imgDesc;
    EXPECT_EQ(width / 2, uvPlaneDesc.imageWidth);
    EXPECT_EQ(height / 2, uvPlaneDesc.imageHeight);

    auto nv12Allocation = imageHW->getAllocation();

    auto planeYAllocation = Image::fromHandle(planeY)->getAllocation();
    auto planeUVAllocation = Image::fromHandle(planeUV)->getAllocation();

    EXPECT_EQ(nv12Allocation->getGpuBaseAddress(), planeYAllocation->getGpuBaseAddress());
    EXPECT_EQ(nv12Allocation->getGpuBaseAddress(), planeUVAllocation->getGpuBaseAddress());

    zeImageDestroy(planeY);
    zeImageDestroy(planeUV);
}

HWTEST_F(ImageView, givenTwoPlaneYuv420ImageWhenCreatingChromaViewThenDimensionsAreHalved) {
    const size_t width = 32;
    const size_t height = 32;
    const size_t depth = 1;

    struct PlanarCase {
        ze_image_format_layout_t baseLayout;
        ze_image_format_layout_t lumaViewLayout;
        ze_image_format_layout_t chromaViewLayout;
    };

    const PlanarCase cases[] = {
        {ZE_IMAGE_FORMAT_LAYOUT_NV12, ZE_IMAGE_FORMAT_LAYOUT_8, ZE_IMAGE_FORMAT_LAYOUT_8_8},
        {ZE_IMAGE_FORMAT_LAYOUT_P010, ZE_IMAGE_FORMAT_LAYOUT_16, ZE_IMAGE_FORMAT_LAYOUT_16_16},
        {ZE_IMAGE_FORMAT_LAYOUT_P012, ZE_IMAGE_FORMAT_LAYOUT_16, ZE_IMAGE_FORMAT_LAYOUT_16_16},
        {ZE_IMAGE_FORMAT_LAYOUT_P016, ZE_IMAGE_FORMAT_LAYOUT_16, ZE_IMAGE_FORMAT_LAYOUT_16_16}};

    // Result must not depend on whether the caller already halved the view descriptor.
    const bool chromaDescPreHalvedValues[] = {false, true};

    for (const auto &planarCase : cases) {
        for (const auto chromaDescPreHalved : chromaDescPreHalvedValues) {
            ze_image_desc_t srcImgDesc = {ZE_STRUCTURE_TYPE_IMAGE_DESC,
                                          nullptr,
                                          ZE_IMAGE_FLAG_KERNEL_WRITE,
                                          ZE_IMAGE_TYPE_2D,
                                          {planarCase.baseLayout, ZE_IMAGE_FORMAT_TYPE_UNORM,
                                           ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G,
                                           ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_A},
                                          width,
                                          height,
                                          depth,
                                          0,
                                          0};

            auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
            ASSERT_EQ(ZE_RESULT_SUCCESS, imageHW->initialize(device, &srcImgDesc)) << planarCase.baseLayout;

            ze_image_view_planar_exp_desc_t lumaPlaneDesc = {};
            lumaPlaneDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_VIEW_PLANAR_EXP_DESC;
            lumaPlaneDesc.planeIndex = 0u;

            ze_image_desc_t lumaViewDesc = srcImgDesc;
            lumaViewDesc.pNext = &lumaPlaneDesc;
            lumaViewDesc.format.layout = planarCase.lumaViewLayout;

            ze_image_handle_t lumaView = nullptr;
            ASSERT_EQ(ZE_RESULT_SUCCESS, imageHW->createView(device, &lumaViewDesc, &lumaView)) << planarCase.baseLayout;

            auto luma = L0::Image::fromHandle(lumaView);
            EXPECT_EQ(width, luma->getImageInfo().imgDesc.imageWidth) << planarCase.baseLayout;
            EXPECT_EQ(height, luma->getImageInfo().imgDesc.imageHeight) << planarCase.baseLayout;
            EXPECT_EQ(width, luma->getImageDesc().width) << planarCase.baseLayout;
            EXPECT_EQ(height, luma->getImageDesc().height) << planarCase.baseLayout;

            ze_image_view_planar_exp_desc_t chromaPlaneDesc = {};
            chromaPlaneDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_VIEW_PLANAR_EXP_DESC;
            chromaPlaneDesc.planeIndex = 1u;

            ze_image_desc_t chromaViewDesc = srcImgDesc;
            chromaViewDesc.pNext = &chromaPlaneDesc;
            chromaViewDesc.format.layout = planarCase.chromaViewLayout;
            if (chromaDescPreHalved) {
                chromaViewDesc.width = width / 2;
                chromaViewDesc.height = static_cast<uint32_t>(height / 2);
            }

            ze_image_handle_t chromaView = nullptr;
            ASSERT_EQ(ZE_RESULT_SUCCESS, imageHW->createView(device, &chromaViewDesc, &chromaView)) << planarCase.baseLayout;

            auto chroma = L0::Image::fromHandle(chromaView);
            EXPECT_EQ(width / 2, chroma->getImageInfo().imgDesc.imageWidth) << planarCase.baseLayout;
            EXPECT_EQ(height / 2, chroma->getImageInfo().imgDesc.imageHeight) << planarCase.baseLayout;
            EXPECT_EQ(width / 2, chroma->getImageDesc().width) << planarCase.baseLayout;
            EXPECT_EQ(height / 2, chroma->getImageDesc().height) << planarCase.baseLayout;

            zeImageDestroy(lumaView);
            zeImageDestroy(chromaView);
        }
    }
}

HWTEST_F(ImageView, givenTwoPlaneYuv420ImageWhenCreatingChromaViewThenRowPitchIsNotHalved) {
    const size_t width = 32;
    const size_t height = 32;

    ze_image_desc_t srcImgDesc = {ZE_STRUCTURE_TYPE_IMAGE_DESC,
                                  nullptr,
                                  ZE_IMAGE_FLAG_KERNEL_WRITE,
                                  ZE_IMAGE_TYPE_2D,
                                  {ZE_IMAGE_FORMAT_LAYOUT_P010, ZE_IMAGE_FORMAT_TYPE_UNORM,
                                   ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G,
                                   ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_A},
                                  width,
                                  height,
                                  1,
                                  0,
                                  0};

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    ASSERT_EQ(ZE_RESULT_SUCCESS, imageHW->initialize(device, &srcImgDesc));
    const auto basePitch = imageHW->getImageInfo().imgDesc.imageRowPitch;

    ze_image_view_planar_exp_desc_t chromaPlaneDesc = {};
    chromaPlaneDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_VIEW_PLANAR_EXP_DESC;
    chromaPlaneDesc.planeIndex = 1u;

    ze_image_desc_t chromaViewDesc = srcImgDesc;
    chromaViewDesc.pNext = &chromaPlaneDesc;
    chromaViewDesc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_16_16;

    ze_image_handle_t chromaView = nullptr;
    ASSERT_EQ(ZE_RESULT_SUCCESS, imageHW->createView(device, &chromaViewDesc, &chromaView));

    // Two 16 bit chroma samples over half the width span the same bytes as a luma row.
    EXPECT_EQ(basePitch, L0::Image::fromHandle(chromaView)->getImageInfo().imgDesc.imageRowPitch);

    zeImageDestroy(chromaView);
}

HWTEST_F(ImageView, givenRgbpImageWhenCreatingPlaneViewThenDimensionsAreNotHalved) {
    const size_t width = 32;
    const size_t height = 32;

    ze_image_desc_t srcImgDesc = {ZE_STRUCTURE_TYPE_IMAGE_DESC,
                                  nullptr,
                                  ZE_IMAGE_FLAG_KERNEL_WRITE,
                                  ZE_IMAGE_TYPE_2D,
                                  {ZE_IMAGE_FORMAT_LAYOUT_RGBP, ZE_IMAGE_FORMAT_TYPE_UNORM,
                                   ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G,
                                   ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_A},
                                  width,
                                  height,
                                  1,
                                  0,
                                  0};

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    ASSERT_EQ(ZE_RESULT_SUCCESS, imageHW->initialize(device, &srcImgDesc));

    ze_image_view_planar_exp_desc_t planeDesc = {};
    planeDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_VIEW_PLANAR_EXP_DESC;
    planeDesc.planeIndex = 1u;

    ze_image_desc_t viewDesc = srcImgDesc;
    viewDesc.pNext = &planeDesc;
    viewDesc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8;

    ze_image_handle_t view = nullptr;
    ASSERT_EQ(ZE_RESULT_SUCCESS, imageHW->createView(device, &viewDesc, &view));

    // RGBP is planar but not subsampled.
    auto plane = L0::Image::fromHandle(view);
    EXPECT_EQ(width, plane->getImageInfo().imgDesc.imageWidth);
    EXPECT_EQ(height, plane->getImageInfo().imgDesc.imageHeight);
    EXPECT_EQ(width, plane->getImageDesc().width);
    EXPECT_EQ(height, plane->getImageDesc().height);

    zeImageDestroy(view);
}

HWTEST_F(ImageView, given3ChannelImageWhenCreateImageViewIsCalledThenProperViewIsCreated) {
    const size_t width = 32;
    const size_t height = 32;
    const size_t depth = 1;

    ze_image_desc_t srcImgDesc = {ZE_STRUCTURE_TYPE_IMAGE_DESC,
                                  nullptr,
                                  (ZE_IMAGE_FLAG_KERNEL_WRITE | ZE_IMAGE_FLAG_BIAS_UNCACHED),
                                  ZE_IMAGE_TYPE_2D,
                                  {ZE_IMAGE_FORMAT_LAYOUT_8_8_8, ZE_IMAGE_FORMAT_TYPE_UNORM,
                                   ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G,
                                   ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_1},
                                  width,
                                  height,
                                  depth,
                                  0,
                                  0};

    Image *imagePtr;
    auto result = Image::create(device, &srcImgDesc, &imagePtr);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
    ze_image_handle_t imgHandle = imagePtr->toHandle();

    ze_image_handle_t viewHandle;
    auto ret = L0::Image::fromHandle(imgHandle)->createView(device, &srcImgDesc, &viewHandle);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    auto viewDesc = static_cast<L0::Image *>(viewHandle)->getImageInfo().imgDesc;
    EXPECT_EQ(width, viewDesc.imageWidth);
    EXPECT_EQ(height, viewDesc.imageHeight);

    zeImageDestroy(viewHandle);
    zeImageDestroy(imgHandle);
}

HWTEST_F(ImageView, given3Channel16BitImageWhenCreateImageViewIsCalledThenProperViewIsCreated) {
    const size_t width = 32;
    const size_t height = 32;
    const size_t depth = 1;

    ze_image_desc_t srcImgDesc = {ZE_STRUCTURE_TYPE_IMAGE_DESC,
                                  nullptr,
                                  (ZE_IMAGE_FLAG_KERNEL_WRITE | ZE_IMAGE_FLAG_BIAS_UNCACHED),
                                  ZE_IMAGE_TYPE_2D,
                                  {ZE_IMAGE_FORMAT_LAYOUT_16_16_16, ZE_IMAGE_FORMAT_TYPE_FLOAT,
                                   ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G,
                                   ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_1},
                                  width,
                                  height,
                                  depth,
                                  0,
                                  0};

    Image *imagePtr;
    auto result = Image::create(device, &srcImgDesc, &imagePtr);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
    ze_image_handle_t imgHandle = imagePtr->toHandle();

    ze_image_handle_t viewHandle;
    auto ret = L0::Image::fromHandle(imgHandle)->createView(device, &srcImgDesc, &viewHandle);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    auto viewDesc = static_cast<L0::Image *>(viewHandle)->getImageInfo().imgDesc;
    EXPECT_EQ(width, viewDesc.imageWidth);
    EXPECT_EQ(height, viewDesc.imageHeight);

    zeImageDestroy(viewHandle);
    zeImageDestroy(imgHandle);
}

HWTEST_F(ImageView, given3ChannelMickedImageWhenCreateImageViewIsCalledThenProperViewIsCreated) {
    const size_t width = 32;
    const size_t height = 32;
    const size_t depth = 1;

    ze_image_desc_t srcImgDesc = {ZE_STRUCTURE_TYPE_IMAGE_DESC,
                                  nullptr,
                                  (ZE_IMAGE_FLAG_KERNEL_WRITE | ZE_IMAGE_FLAG_BIAS_UNCACHED),
                                  ZE_IMAGE_TYPE_2D,
                                  {ZE_IMAGE_FORMAT_LAYOUT_8_8_8, ZE_IMAGE_FORMAT_TYPE_UNORM,
                                   ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G,
                                   ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_1},
                                  width,
                                  height,
                                  depth,
                                  0,
                                  0};

    Image *imagePtr;
    auto result = Image::create(device, &srcImgDesc, &imagePtr);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
    ze_image_handle_t imgHandle = imagePtr->toHandle();

    ze_image_desc_t viewImgDesc = {ZE_STRUCTURE_TYPE_IMAGE_DESC,
                                   nullptr,
                                   (ZE_IMAGE_FLAG_KERNEL_WRITE | ZE_IMAGE_FLAG_BIAS_UNCACHED),
                                   ZE_IMAGE_TYPE_2D,
                                   {ZE_IMAGE_FORMAT_LAYOUT_8, ZE_IMAGE_FORMAT_TYPE_UNORM,
                                    ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_X,
                                    ZE_IMAGE_FORMAT_SWIZZLE_X, ZE_IMAGE_FORMAT_SWIZZLE_X},
                                   width * 3,
                                   height,
                                   depth,
                                   0,
                                   0};

    ze_image_handle_t viewHandle;
    auto ret = L0::Image::fromHandle(imgHandle)->createView(device, &viewImgDesc, &viewHandle);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    zeImageDestroy(viewHandle);
    zeImageDestroy(imgHandle);
}

HWTEST_F(ImageView, given32bitImageWhenCreateImageViewIsCalledWith3ChannelThenNotSuppotedIsReturned) {
    const size_t width = 32;
    const size_t height = 32;
    const size_t depth = 1;

    ze_image_desc_t srcImgDesc = {ZE_STRUCTURE_TYPE_IMAGE_DESC,
                                  nullptr,
                                  (ZE_IMAGE_FLAG_KERNEL_WRITE | ZE_IMAGE_FLAG_BIAS_UNCACHED),
                                  ZE_IMAGE_TYPE_2D,
                                  {ZE_IMAGE_FORMAT_LAYOUT_32_32_32_32, ZE_IMAGE_FORMAT_TYPE_UINT,
                                   ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G,
                                   ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_A},
                                  width,
                                  height,
                                  depth,
                                  0,
                                  0};

    Image *imagePtr;
    auto result = Image::create(device, &srcImgDesc, &imagePtr);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
    ze_image_handle_t imgHandle = imagePtr->toHandle();

    ze_image_desc_t viewImgDesc = {ZE_STRUCTURE_TYPE_IMAGE_DESC,
                                   nullptr,
                                   (ZE_IMAGE_FLAG_KERNEL_WRITE | ZE_IMAGE_FLAG_BIAS_UNCACHED),
                                   ZE_IMAGE_TYPE_2D,
                                   {ZE_IMAGE_FORMAT_LAYOUT_32_32_32, ZE_IMAGE_FORMAT_TYPE_UINT,
                                    ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G,
                                    ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_1},
                                   width,
                                   height,
                                   depth,
                                   0,
                                   0};

    ze_image_handle_t viewHandle;
    auto ret = L0::Image::fromHandle(imgHandle)->createView(device, &viewImgDesc, &viewHandle);
    ASSERT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, ret);

    zeImageDestroy(imgHandle);
}

HWTEST_F(ImageView, givenPlanarImageWhenCreateImageWithInvalidStructViewThenProperErrorIsReturned) {
    const size_t width = 32;
    const size_t height = 32;
    const size_t depth = 1;

    ze_image_desc_t srcImgDesc = {ZE_STRUCTURE_TYPE_IMAGE_DESC,
                                  nullptr,
                                  (ZE_IMAGE_FLAG_KERNEL_WRITE | ZE_IMAGE_FLAG_BIAS_UNCACHED),
                                  ZE_IMAGE_TYPE_2D,
                                  {ZE_IMAGE_FORMAT_LAYOUT_NV12, ZE_IMAGE_FORMAT_TYPE_UINT,
                                   ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G,
                                   ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_A},
                                  width,
                                  height,
                                  depth,
                                  0,
                                  0};

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &srcImgDesc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    ze_image_view_planar_exp_desc_t planeYdesc = {};
    planeYdesc.stype = ZE_STRUCTURE_TYPE_DEVICE_CACHE_PROPERTIES;
    planeYdesc.planeIndex = 0u; // Y plane

    ze_image_desc_t imageViewDescPlaneY = {ZE_STRUCTURE_TYPE_IMAGE_DESC,
                                           &planeYdesc,
                                           (ZE_IMAGE_FLAG_KERNEL_WRITE | ZE_IMAGE_FLAG_BIAS_UNCACHED),
                                           ZE_IMAGE_TYPE_2D,
                                           {ZE_IMAGE_FORMAT_LAYOUT_8, ZE_IMAGE_FORMAT_TYPE_UINT,
                                            ZE_IMAGE_FORMAT_SWIZZLE_A, ZE_IMAGE_FORMAT_SWIZZLE_B,
                                            ZE_IMAGE_FORMAT_SWIZZLE_G, ZE_IMAGE_FORMAT_SWIZZLE_R},
                                           width,
                                           height,
                                           depth,
                                           0,
                                           0};
    ze_image_handle_t planeY;

    ret = imageHW->createView(device, &imageViewDescPlaneY, &planeY);
    ASSERT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_ENUMERATION, ret);
}

HWTEST_F(ImageCreate, givenFDWhenCreatingImageThenSuccessIsReturned) {
    ze_image_desc_t desc = {};

    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.type = ZE_IMAGE_TYPE_3D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
    desc.width = 11;
    desc.height = 13;
    desc.depth = 17;

    desc.format.x = ZE_IMAGE_FORMAT_SWIZZLE_A;
    desc.format.y = ZE_IMAGE_FORMAT_SWIZZLE_0;
    desc.format.z = ZE_IMAGE_FORMAT_SWIZZLE_1;
    desc.format.w = ZE_IMAGE_FORMAT_SWIZZLE_X;

    ze_external_memory_import_fd_t importFd = {};
    importFd.fd = 1;
    importFd.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_DMA_BUF;
    importFd.stype = ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMPORT_FD;
    desc.pNext = &importFd;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &desc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);
    ASSERT_EQ(static_cast<int>(imageHW->getAllocation()->peekSharedHandle()), importFd.fd);
    EXPECT_EQ(1u, static_cast<MockMemoryManager *>(neoDevice->getMemoryManager())->closeSharedHandleCalled);
}

HWTEST_F(ImageCreate, givenOpaqueFdWhenCreatingImageThenSuccessIsReturned) {
    ze_image_desc_t desc = {};

    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.type = ZE_IMAGE_TYPE_3D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
    desc.width = 11;
    desc.height = 13;
    desc.depth = 17;

    desc.format.x = ZE_IMAGE_FORMAT_SWIZZLE_A;
    desc.format.y = ZE_IMAGE_FORMAT_SWIZZLE_0;
    desc.format.z = ZE_IMAGE_FORMAT_SWIZZLE_1;
    desc.format.w = ZE_IMAGE_FORMAT_SWIZZLE_X;

    ze_external_memory_import_fd_t importFd = {};
    importFd.fd = 1;
    importFd.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_OPAQUE_FD;
    importFd.stype = ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMPORT_FD;
    desc.pNext = &importFd;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &desc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);
}

HWTEST_F(ImageCreate, givenFdImportFailsWhenCreatingImageThenOutOfDeviceMemoryIsReturnedAndSharedHandleIsNotClosed) {
    auto desc = createUint32Image2dDesc();
    ze_external_memory_import_fd_t importFd = {ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMPORT_FD};
    importFd.fd = static_cast<int>(MockMemoryManager::invalidSharedHandle);
    importFd.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_DMA_BUF;
    desc.pNext = &importFd;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY, imageHW->initialize(device, &desc));
    EXPECT_EQ(nullptr, imageHW->getAllocation());
    EXPECT_EQ(0u, static_cast<MockMemoryManager *>(neoDevice->getMemoryManager())->closeSharedHandleCalled);
}

HWTEST2_F(ImageCreate, givenFdImportWhenImageInitializationFailsAfterImportThenSharedHandleIsNotClosedAndIsDetachedFromAllocation, ImageSupport) {
    auto bindlessHelper = new MockBindlesHeapsHelper(neoDevice, neoDevice->getNumGenericSubDevices() > 1);
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->bindlessHeapsHelper.reset(bindlessHelper);
    bindlessHelper->failAllocateSS = true;
    auto globalSsh = bindlessHelper->getHeap(NEO::BindlessHeapsHelper::globalSsh);
    globalSsh->getSpace(globalSsh->getAvailableSpace());

    ze_external_memory_import_fd_t importFd = {ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMPORT_FD};
    importFd.fd = 1;
    importFd.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_DMA_BUF;
    ze_image_bindless_exp_desc_t bindlessExtDesc = {ZE_STRUCTURE_TYPE_BINDLESS_IMAGE_EXP_DESC, &importFd, ZE_IMAGE_BINDLESS_EXP_FLAG_BINDLESS};
    auto desc = createUint32Image2dDesc();
    desc.pNext = &bindlessExtDesc;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_HOST_MEMORY, imageHW->initialize(device, &desc));
    ASSERT_NE(nullptr, imageHW->getAllocation());
    EXPECT_EQ(NEO::Sharing::nonSharedResource, imageHW->getAllocation()->peekSharedHandle());
    EXPECT_EQ(0u, static_cast<MockMemoryManager *>(neoDevice->getMemoryManager())->closeSharedHandleCalled);
}

HWTEST_F(ImageCreate, givenExportStructWhenCreatingImageThenUnsupportedErrorIsReturned) {
    ze_image_desc_t desc = {};

    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.type = ZE_IMAGE_TYPE_3D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
    desc.width = 11;
    desc.height = 13;
    desc.depth = 17;

    desc.format.x = ZE_IMAGE_FORMAT_SWIZZLE_A;
    desc.format.y = ZE_IMAGE_FORMAT_SWIZZLE_0;
    desc.format.z = ZE_IMAGE_FORMAT_SWIZZLE_1;
    desc.format.w = ZE_IMAGE_FORMAT_SWIZZLE_X;

    ze_external_memory_export_fd_t exportFd = {};
    exportFd.fd = 1;
    exportFd.stype = ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_EXPORT_DESC;
    exportFd.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_OPAQUE_WIN32;
    desc.pNext = &exportFd;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &desc);
    ASSERT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_ENUMERATION, ret);
}

namespace {
class MemoryManagerNTHandleMock : public NEO::OsAgnosticMemoryManager {
  public:
    MemoryManagerNTHandleMock(NEO::ExecutionEnvironment &executionEnvironment) : NEO::OsAgnosticMemoryManager(executionEnvironment) {}

    NEO::GraphicsAllocation *createGraphicsAllocationFromSharedHandle(const OsHandleData &osHandleData, const AllocationProperties &properties, bool requireSpecificBitness, bool isHostIpcAllocation, bool reuseSharedAllocation, void *mapPointer) override {
        ++importCalled;
        lastImportedHandle = osHandleData.handle;
        if (failImport) {
            return nullptr;
        }
        auto graphicsAllocation = createMemoryAllocation(AllocationType::internalHostMemory, nullptr, reinterpret_cast<void *>(1), 1,
                                                         4096u, osHandleData.handle, MemoryPool::systemCpuInaccessible,
                                                         properties.rootDeviceIndex, false);
        graphicsAllocation->setSharedHandle(osHandleData.handle);
        graphicsAllocation->set32BitAllocation(false);
        GmmRequirements gmmRequirements{};
        gmmRequirements.allowLargePages = true;
        gmmRequirements.preferCompressed = false;
        graphicsAllocation->setDefaultGmm(std::make_unique<Gmm>(executionEnvironment.rootDeviceEnvironments[0]->getGmmHelper(), nullptr, 1, 0, GmmResourceUsageType::oclBuffer, StorageInfo{}, gmmRequirements));
        if (compressedResource) {
            static_cast<MockGmmResourceInfo *>(graphicsAllocation->getDefaultGmm()->gmmResourceInfo.get())->setUnifiedAuxTranslationCapable();
        }
        lastImportedAllocation = graphicsAllocation;
        return graphicsAllocation;
    }

    NEO::GraphicsAllocation *createGraphicsAllocationFromSharedName(const void *name, ExternalMemoryType type, const OsHandleData &osHandleData, const AllocationProperties &properties, bool reuseSharedAllocation, AllocationStatus &status) override {
        ++sharedNameCalled;
        lastSharedName = name;
        lastExternalMemoryType = type;
        if (failSharedName) {
            status = AllocationStatus::InvalidName;
            return nullptr;
        }
        auto allocation = createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, reuseSharedAllocation, nullptr);
        status = allocation != nullptr ? AllocationStatus::Success : AllocationStatus::Error;
        return allocation;
    }

    bool mapAuxGpuVA(NEO::GraphicsAllocation *graphicsAllocation) override {
        mapAuxGpuVACalled++;
        return mapAuxGpuVaRetValue;
    }

    void freeGraphicsMemoryImpl(NEO::GraphicsAllocation *graphicsAllocation) override {
        if (graphicsAllocation == lastImportedAllocation) {
            importedAllocationFreed = true;
            importedAllocationCompressedOnFree = graphicsAllocation->isCompressionEnabled();
            lastImportedAllocation = nullptr;
        }
        OsAgnosticMemoryManager::freeGraphicsMemoryImpl(graphicsAllocation);
    }

    uint32_t importCalled = 0u;
    NEO::osHandle lastImportedHandle = 0u;
    uint32_t sharedNameCalled = 0u;
    const void *lastSharedName = nullptr;
    NEO::ExternalMemoryType lastExternalMemoryType = NEO::ExternalMemoryType::opaqueFd;
    bool failSharedName = false;
    bool failImport = false;
    bool compressedResource = false;
    uint32_t mapAuxGpuVACalled = 0u;
    bool mapAuxGpuVaRetValue = true;
    NEO::GraphicsAllocation *lastImportedAllocation = nullptr;
    bool importedAllocationFreed = false;
    bool importedAllocationCompressedOnFree = false;
};
} // namespace

class ImageCreateExternalMemory : public DeviceFixtureWithCustomMemoryManager<MemoryManagerNTHandleMock> {
  public:
    void setUp() {
        DeviceFixtureWithCustomMemoryManager<MemoryManagerNTHandleMock>::setUp();

        desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
        desc.type = ZE_IMAGE_TYPE_3D;
        desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8;
        desc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
        desc.width = 11;
        desc.height = 13;
        desc.depth = 17;

        desc.format.x = ZE_IMAGE_FORMAT_SWIZZLE_A;
        desc.format.y = ZE_IMAGE_FORMAT_SWIZZLE_0;
        desc.format.z = ZE_IMAGE_FORMAT_SWIZZLE_1;
        desc.format.w = ZE_IMAGE_FORMAT_SWIZZLE_X;
    }

    void tearDown() {
        DeviceFixtureWithCustomMemoryManager<MemoryManagerNTHandleMock>::tearDown();
    }

    ze_image_desc_t desc = {};
    uint64_t imageHandle = 0x1;
};

using ImageCreateExternalMemoryTest = Test<ImageCreateExternalMemory>;

HWTEST_F(ImageCreateExternalMemoryTest, givenNTHandleWhenCreatingImageThenSuccessIsReturned) {
    ze_external_memory_import_win32_handle_t importNTHandle = {};
    importNTHandle.handle = &imageHandle;
    importNTHandle.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_OPAQUE_WIN32;
    importNTHandle.stype = ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMPORT_WIN32;
    desc.pNext = &importNTHandle;

    delete driverHandle->svmAllocsManager;
    driverHandle->setMemoryManager(execEnv->memoryManager.get());
    driverHandle->svmAllocsManager = new NEO::SVMAllocsManager(execEnv->memoryManager.get());

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &desc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);
    ASSERT_EQ(imageHW->getAllocation()->peekSharedHandle(), NEO::toOsHandle(importNTHandle.handle));

    imageHW.reset(nullptr);
}

HWTEST_F(ImageCreateExternalMemoryTest, givenNTHandleOfCompressedResourceWhenCreatingImageThenCompressionIsEnabled) {
    ze_external_memory_import_win32_handle_t importNTHandle = {};
    importNTHandle.handle = &imageHandle;
    importNTHandle.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_D3D12_RESOURCE;
    importNTHandle.stype = ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMPORT_WIN32;
    desc.pNext = &importNTHandle;

    delete driverHandle->svmAllocsManager;
    driverHandle->setMemoryManager(execEnv->memoryManager.get());
    driverHandle->svmAllocsManager = new NEO::SVMAllocsManager(execEnv->memoryManager.get());
    memoryManager->compressedResource = true;
    device->getNEODevice()->getRootDeviceEnvironment().getMutableHardwareInfo()->capabilityTable.ftrRenderCompressedImages = true;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &desc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);
    const bool pageTableManagerSupported = device->getProductHelper().isPageTableManagerSupported(device->getHwInfo());
    EXPECT_EQ(pageTableManagerSupported ? 1u : 0u, memoryManager->mapAuxGpuVACalled);
    EXPECT_TRUE(imageHW->getAllocation()->isCompressionEnabled());
}

HWTEST_F(ImageCreateExternalMemoryTest, givenNTHandleOfCompressedResourceWhenAuxMappingFailsThenImportIsRejectedAndAllocationIsFreed) {
    ze_external_memory_import_win32_handle_t importNTHandle = {};
    importNTHandle.handle = &imageHandle;
    importNTHandle.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_D3D12_RESOURCE;
    importNTHandle.stype = ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMPORT_WIN32;
    desc.pNext = &importNTHandle;

    delete driverHandle->svmAllocsManager;
    driverHandle->setMemoryManager(execEnv->memoryManager.get());
    driverHandle->svmAllocsManager = new NEO::SVMAllocsManager(execEnv->memoryManager.get());
    memoryManager->compressedResource = true;
    memoryManager->mapAuxGpuVaRetValue = false;
    device->getNEODevice()->getRootDeviceEnvironment().getMutableHardwareInfo()->capabilityTable.ftrRenderCompressedImages = true;

    L0::Image *image = nullptr;
    auto ret = L0::Image::create(device, &desc, &image);
    std::unique_ptr<L0::Image> imageOwner(image);
    const bool pageTableManagerSupported = device->getProductHelper().isPageTableManagerSupported(device->getHwInfo());
    EXPECT_EQ(pageTableManagerSupported ? ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY : ZE_RESULT_SUCCESS, ret);
    EXPECT_EQ(pageTableManagerSupported ? 1u : 0u, memoryManager->mapAuxGpuVACalled);
    EXPECT_EQ(pageTableManagerSupported, image == nullptr);
    EXPECT_EQ(pageTableManagerSupported, memoryManager->importedAllocationFreed);

    imageOwner.reset();
    EXPECT_TRUE(memoryManager->importedAllocationFreed);
    EXPECT_TRUE(memoryManager->importedAllocationCompressedOnFree);
}

HWTEST_F(ImageCreateExternalMemoryTest, givenNTHandleOfUncompressedResourceWhenCreatingImageThenCompressionIsDisabled) {
    ze_external_memory_import_win32_handle_t importNTHandle = {};
    importNTHandle.handle = &imageHandle;
    importNTHandle.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_D3D12_RESOURCE;
    importNTHandle.stype = ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMPORT_WIN32;
    desc.pNext = &importNTHandle;

    delete driverHandle->svmAllocsManager;
    driverHandle->setMemoryManager(execEnv->memoryManager.get());
    driverHandle->svmAllocsManager = new NEO::SVMAllocsManager(execEnv->memoryManager.get());

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &desc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);
    EXPECT_EQ(0u, memoryManager->mapAuxGpuVACalled);
    EXPECT_FALSE(imageHW->getAllocation()->isCompressionEnabled());
}

HWTEST_F(ImageCreateExternalMemoryTest, givenD3D12HeapHandleWhenCreatingImageThenSuccessIsReturned) {
    ze_external_memory_import_win32_handle_t importNTHandle = {};
    importNTHandle.handle = &imageHandle;
    importNTHandle.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_D3D12_HEAP;
    importNTHandle.stype = ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMPORT_WIN32;
    desc.pNext = &importNTHandle;

    delete driverHandle->svmAllocsManager;
    driverHandle->setMemoryManager(execEnv->memoryManager.get());
    driverHandle->svmAllocsManager = new NEO::SVMAllocsManager(execEnv->memoryManager.get());

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &desc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);
    ASSERT_EQ(imageHW->getAllocation()->peekSharedHandle(), NEO::toOsHandle(importNTHandle.handle));

    imageHW.reset(nullptr);
}

HWTEST_F(ImageCreateExternalMemoryTest, givenD3D12ResourceHandleWhenCreatingImageThenSuccessIsReturned) {
    ze_external_memory_import_win32_handle_t importNTHandle = {};
    importNTHandle.handle = &imageHandle;
    importNTHandle.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_D3D12_RESOURCE;
    importNTHandle.stype = ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMPORT_WIN32;
    desc.pNext = &importNTHandle;

    delete driverHandle->svmAllocsManager;
    driverHandle->setMemoryManager(execEnv->memoryManager.get());
    driverHandle->svmAllocsManager = new NEO::SVMAllocsManager(execEnv->memoryManager.get());

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &desc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);
    ASSERT_EQ(imageHW->getAllocation()->peekSharedHandle(), NEO::toOsHandle(importNTHandle.handle));

    imageHW.reset(nullptr);
}

HWTEST_F(ImageCreateExternalMemoryTest, givenD3D11TextureHandleWhenCreatingImageThenSuccessIsReturned) {
    ze_external_memory_import_win32_handle_t importNTHandle = {};
    importNTHandle.handle = &imageHandle;
    importNTHandle.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_D3D11_TEXTURE;
    importNTHandle.stype = ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMPORT_WIN32;
    desc.pNext = &importNTHandle;

    delete driverHandle->svmAllocsManager;
    driverHandle->setMemoryManager(execEnv->memoryManager.get());
    driverHandle->svmAllocsManager = new NEO::SVMAllocsManager(execEnv->memoryManager.get());

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &desc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);
    ASSERT_EQ(imageHW->getAllocation()->peekSharedHandle(), NEO::toOsHandle(importNTHandle.handle));

    imageHW.reset(nullptr);
}

HWTEST_F(ImageCreateExternalMemoryTest, givenNamedNTHandleWhenCreatingImageThenAllocationIsCreatedFromSharedNameAndSuccessIsReturned) {
    const char16_t name[] = u"myTexture";
    ze_external_memory_import_win32_handle_t importNTHandle = {};
    importNTHandle.name = name;
    importNTHandle.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_D3D11_TEXTURE;
    importNTHandle.stype = ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMPORT_WIN32;
    desc.pNext = &importNTHandle;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &desc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);
    EXPECT_NE(nullptr, imageHW->getAllocation());
    EXPECT_EQ(1u, memoryManager->sharedNameCalled);
    EXPECT_EQ(static_cast<const void *>(name), memoryManager->lastSharedName);
    EXPECT_EQ(NEO::ExternalMemoryType::d3d11Texture, memoryManager->lastExternalMemoryType);
    EXPECT_EQ(1u, memoryManager->importCalled);

    imageHW.reset(nullptr);
}

HWTEST_F(ImageCreateExternalMemoryTest, givenNamedOpaqueWin32HandleWhenCreatingImageThenOpaqueWin32TypeIsPassed) {
    const char16_t name[] = u"myTexture";
    ze_external_memory_import_win32_handle_t importNTHandle = {};
    importNTHandle.name = name;
    importNTHandle.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_OPAQUE_WIN32;
    importNTHandle.stype = ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMPORT_WIN32;
    desc.pNext = &importNTHandle;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &desc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);
    EXPECT_EQ(1u, memoryManager->sharedNameCalled);
    EXPECT_EQ(NEO::ExternalMemoryType::opaqueWin32, memoryManager->lastExternalMemoryType);

    imageHW.reset(nullptr);
}

HWTEST_F(ImageCreateExternalMemoryTest, givenBothNTHandleAndNameWhenCreatingImageThenInvalidArgumentIsReturned) {
    const char16_t name[] = u"myTexture";
    ze_external_memory_import_win32_handle_t importNTHandle = {};
    importNTHandle.handle = &imageHandle;
    importNTHandle.name = name;
    importNTHandle.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_D3D11_TEXTURE;
    importNTHandle.stype = ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMPORT_WIN32;
    desc.pNext = &importNTHandle;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &desc);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, ret);
    EXPECT_EQ(0u, memoryManager->sharedNameCalled);
    EXPECT_EQ(0u, memoryManager->importCalled);
}

HWTEST_F(ImageCreateExternalMemoryTest, givenNameThatCannotBeOpenedWhenCreatingImageThenInvalidArgumentIsReturned) {
    memoryManager->failSharedName = true;
    const char16_t name[] = u"myTexture";
    ze_external_memory_import_win32_handle_t importNTHandle = {};
    importNTHandle.name = name;
    importNTHandle.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_D3D11_TEXTURE;
    importNTHandle.stype = ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMPORT_WIN32;
    desc.pNext = &importNTHandle;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, imageHW->initialize(device, &desc));
    EXPECT_EQ(1u, memoryManager->sharedNameCalled);
    EXPECT_EQ(0u, memoryManager->importCalled);
}

HWTEST_F(ImageCreateExternalMemoryTest, givenNameAndImportFailsWhenCreatingImageThenOutOfDeviceMemoryIsReturned) {
    memoryManager->failImport = true;
    const char16_t name[] = u"myTexture";
    ze_external_memory_import_win32_handle_t importNTHandle = {};
    importNTHandle.name = name;
    importNTHandle.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_D3D11_TEXTURE;
    importNTHandle.stype = ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMPORT_WIN32;
    desc.pNext = &importNTHandle;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY, imageHW->initialize(device, &desc));
    EXPECT_EQ(1u, memoryManager->sharedNameCalled);
    EXPECT_EQ(1u, memoryManager->importCalled);
}

HWTEST_F(ImageCreateExternalMemoryTest, givenNTHandleWithoutNameAndImportFailsWhenCreatingImageThenOutOfDeviceMemoryIsReturned) {
    memoryManager->failImport = true;
    ze_external_memory_import_win32_handle_t importNTHandle = {};
    importNTHandle.handle = &imageHandle;
    importNTHandle.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_D3D11_TEXTURE;
    importNTHandle.stype = ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMPORT_WIN32;
    desc.pNext = &importNTHandle;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY, imageHW->initialize(device, &desc));
    EXPECT_EQ(1u, memoryManager->importCalled);
    EXPECT_EQ(0u, memoryManager->sharedNameCalled);
}

using ImageCreateWithMemoryManagerNTHandleMock = Test<DeviceFixtureWithCustomMemoryManager<MemoryManagerNTHandleMock>>;

HWTEST2_F(ImageCreateWithMemoryManagerNTHandleMock, givenNTHandleWhenCreatingNV12ImageThenSuccessIsReturnedAndUVOffsetIsSet, SupportsLegacyRenderSurfaceState) {
    constexpr uint32_t yOffsetForUVPlane = 8u; // mock sets reqOffsetInfo.Lock.Offset to 16 and reqOffsetInfo.Lock.Pitch to 2

    ze_image_desc_t desc = {};

    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.type = ZE_IMAGE_TYPE_2D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_NV12;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
    desc.width = 11;
    desc.height = 13;
    desc.depth = 17;

    desc.format.x = ZE_IMAGE_FORMAT_SWIZZLE_A;
    desc.format.y = ZE_IMAGE_FORMAT_SWIZZLE_R;
    desc.format.z = ZE_IMAGE_FORMAT_SWIZZLE_G;
    desc.format.w = ZE_IMAGE_FORMAT_SWIZZLE_B;

    uint64_t imageHandle = 0x1;
    ze_external_memory_import_win32_handle_t importNTHandle = {};
    importNTHandle.handle = &imageHandle;
    importNTHandle.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_OPAQUE_WIN32;
    importNTHandle.stype = ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMPORT_WIN32;
    desc.pNext = &importNTHandle;

    delete driverHandle->svmAllocsManager;
    driverHandle->setMemoryManager(execEnv->memoryManager.get());
    driverHandle->svmAllocsManager = new NEO::SVMAllocsManager(execEnv->memoryManager.get());

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &desc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);
    ASSERT_EQ(imageHW->getAllocation()->peekSharedHandle(), NEO::toOsHandle(importNTHandle.handle));
    EXPECT_EQ(yOffsetForUVPlane, imageHW->getSurfaceState().getYOffsetForUOrUvPlane());
}

class FailMemoryManagerMock : public NEO::OsAgnosticMemoryManager {
  public:
    FailMemoryManagerMock(NEO::ExecutionEnvironment &executionEnvironment) : NEO::OsAgnosticMemoryManager(executionEnvironment) {}

    NEO::GraphicsAllocation *allocateGraphicsMemoryWithProperties(const AllocationProperties &properties) override {
        if (fail) {
            return nullptr;
        }
        return OsAgnosticMemoryManager::allocateGraphicsMemoryWithProperties(properties);
    }
    bool fail = false;
};

using ImageCreateWithFailMemoryManagerMock = Test<DeviceFixtureWithCustomMemoryManager<FailMemoryManagerMock>>;

HWTEST_F(ImageCreateWithFailMemoryManagerMock, givenImageDescWhenFailImageAllocationThenProperErrorIsReturned) {
    ze_image_desc_t desc = {};

    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.type = ZE_IMAGE_TYPE_3D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
    desc.width = 11;
    desc.height = 13;
    desc.depth = 17;

    desc.format.x = ZE_IMAGE_FORMAT_SWIZZLE_A;
    desc.format.y = ZE_IMAGE_FORMAT_SWIZZLE_0;
    desc.format.z = ZE_IMAGE_FORMAT_SWIZZLE_1;
    desc.format.w = ZE_IMAGE_FORMAT_SWIZZLE_X;

    delete driverHandle->svmAllocsManager;
    driverHandle->setMemoryManager(execEnv->memoryManager.get());
    driverHandle->svmAllocsManager = new NEO::SVMAllocsManager(execEnv->memoryManager.get());

    L0::Image *imageHandle = nullptr;
    static_cast<FailMemoryManagerMock *>(execEnv->memoryManager.get())->fail = true;
    auto ret = L0::Image::create(device, &desc, &imageHandle);

    ASSERT_EQ(ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY, ret);
    EXPECT_EQ(imageHandle, nullptr);
}

HWTEST2_F(ImageCreate, givenMediaBlockOptionWhenCopySurfaceStateThenSurfaceStateIsSet, SupportsLegacyRenderSurfaceState) {
    using RENDER_SURFACE_STATE = typename FamilyType::RENDER_SURFACE_STATE;

    ze_image_desc_t desc = {};

    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.type = ZE_IMAGE_TYPE_3D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
    desc.width = 11;
    desc.height = 13;
    desc.depth = 17;

    desc.format.x = ZE_IMAGE_FORMAT_SWIZZLE_A;
    desc.format.y = ZE_IMAGE_FORMAT_SWIZZLE_0;
    desc.format.z = ZE_IMAGE_FORMAT_SWIZZLE_1;
    desc.format.w = ZE_IMAGE_FORMAT_SWIZZLE_X;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &desc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    auto surfaceState = &imageHW->getSurfaceState();

    RENDER_SURFACE_STATE rss = {};

    imageHW->copySurfaceStateToSSH(&rss, 0u, NEO::BindlessImageSlot::image, true, 0u);

    EXPECT_EQ(surfaceState->getWidth(), (static_cast<uint32_t>(imageHW->getImageInfo().surfaceFormat->imageElementSizeInBytes) * static_cast<uint32_t>(imageHW->getImageInfo().imgDesc.imageWidth)) / sizeof(uint32_t));
}

HWTEST_F(ImageCreate, givenImageAllocationTypeExtensionWhenCreateImageThenUseProperAllocationType) {
    ze_image_desc_t desc = {};
    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.arraylevels = 1u;
    desc.depth = 1u;
    desc.height = 10u;
    desc.width = 10u;
    desc.miplevels = 1u;
    desc.type = ZE_IMAGE_TYPE_2D;
    desc.flags = ZE_IMAGE_FLAG_KERNEL_WRITE;

    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
    desc.format.x = ZE_IMAGE_FORMAT_SWIZZLE_R;
    desc.format.y = ZE_IMAGE_FORMAT_SWIZZLE_G;
    desc.format.z = ZE_IMAGE_FORMAT_SWIZZLE_B;
    desc.format.w = ZE_IMAGE_FORMAT_SWIZZLE_A;

    ze_image_allocation_type_ext_desc_t allocationTypeDesc = {};
    allocationTypeDesc.allocationType = NEO::AllocationType::sharedResourceCopy;
    desc.pNext = &allocationTypeDesc;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &desc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    EXPECT_EQ(imageHW->getAllocation()->getAllocationType(), NEO::AllocationType::sharedResourceCopy);
}

HWTEST2_P(TestImageFormats, givenValidLayoutAndTypeWhenCreateImageCoreFamilyThenValidImageIsCreated, SupportsLegacyRenderSurfaceState) {
    auto params = GetParam();

    ze_image_desc_t zeDesc = {};
    zeDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    zeDesc.arraylevels = 1u;
    zeDesc.depth = 10u;
    zeDesc.height = 10u;
    zeDesc.width = 10u;
    zeDesc.miplevels = 1u;
    zeDesc.type = ZE_IMAGE_TYPE_2D;
    zeDesc.flags = ZE_IMAGE_FLAG_KERNEL_WRITE;

    zeDesc.format = {};
    zeDesc.format.layout = params.first;
    zeDesc.format.type = params.second;
    zeDesc.format.x = ZE_IMAGE_FORMAT_SWIZZLE_R;
    zeDesc.format.y = ZE_IMAGE_FORMAT_SWIZZLE_G;
    zeDesc.format.z = ZE_IMAGE_FORMAT_SWIZZLE_B;
    zeDesc.format.w = ZE_IMAGE_FORMAT_SWIZZLE_A;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();

    imageHW->initialize(device, &zeDesc);

    EXPECT_EQ(imageHW->getAllocation()->getAllocationType(), NEO::AllocationType::image);
    auto rss = imageHW->getSurfaceState();
    EXPECT_EQ(rss.getSurfaceType(), FamilyType::RENDER_SURFACE_STATE::SURFACE_TYPE_SURFTYPE_2D);
    EXPECT_EQ(rss.getAuxiliarySurfaceMode(), FamilyType::RENDER_SURFACE_STATE::AUXILIARY_SURFACE_MODE::AUXILIARY_SURFACE_MODE_AUX_NONE);
    EXPECT_EQ(rss.getRenderTargetViewExtent(), 1u);

    auto hAlign = static_cast<typename FamilyType::RENDER_SURFACE_STATE::SURFACE_HORIZONTAL_ALIGNMENT>(imageHW->getAllocation()->getDefaultGmm()->gmmResourceInfo->getHAlignSurfaceState());
    auto vAlign = static_cast<typename FamilyType::RENDER_SURFACE_STATE::SURFACE_VERTICAL_ALIGNMENT>(imageHW->getAllocation()->getDefaultGmm()->gmmResourceInfo->getVAlignSurfaceState());

    EXPECT_EQ(rss.getSurfaceHorizontalAlignment(), hAlign);
    EXPECT_EQ(rss.getSurfaceVerticalAlignment(), vAlign);

    auto isMediaFormatLayout = imageHW->isMediaFormat(params.first);
    if (isMediaFormatLayout) {
        auto imgInfo = imageHW->getImageInfo();
        EXPECT_EQ(rss.getYOffsetForUOrUvPlane(), imgInfo.yOffsetForUVPlane);
        EXPECT_EQ(rss.getXOffsetForUOrUvPlane(), imgInfo.xOffset);
    } else {
        EXPECT_EQ(rss.getYOffsetForUOrUvPlane(), 0u);
        EXPECT_EQ(rss.getXOffsetForUOrUvPlane(), 0u);
    }

    EXPECT_EQ(rss.getSurfaceMinLOD(), 0u);
    EXPECT_EQ(rss.getMIPCountLOD(), 0u);

    auto hasFixedChannelSelect = isMediaFormatLayout || imageHW->isPackedYuvFormat(params.first);
    EXPECT_EQ(rss.getShaderChannelSelectRed(), FamilyType::RENDER_SURFACE_STATE::SHADER_CHANNEL_SELECT::SHADER_CHANNEL_SELECT_RED);
    EXPECT_EQ(rss.getShaderChannelSelectGreen(), FamilyType::RENDER_SURFACE_STATE::SHADER_CHANNEL_SELECT::SHADER_CHANNEL_SELECT_GREEN);
    EXPECT_EQ(rss.getShaderChannelSelectBlue(), FamilyType::RENDER_SURFACE_STATE::SHADER_CHANNEL_SELECT::SHADER_CHANNEL_SELECT_BLUE);
    if (hasFixedChannelSelect) {
        EXPECT_EQ(rss.getShaderChannelSelectAlpha(), FamilyType::RENDER_SURFACE_STATE::SHADER_CHANNEL_SELECT::SHADER_CHANNEL_SELECT_ONE);
    } else {
        EXPECT_EQ(rss.getShaderChannelSelectAlpha(), FamilyType::RENDER_SURFACE_STATE::SHADER_CHANNEL_SELECT::SHADER_CHANNEL_SELECT_ALPHA);
    }

    EXPECT_EQ(rss.getNumberOfMultisamples(), FamilyType::RENDER_SURFACE_STATE::NUMBER_OF_MULTISAMPLES::NUMBER_OF_MULTISAMPLES_MULTISAMPLECOUNT_1);
}

std::pair<ze_image_format_layout_t, ze_image_format_type_t> validFormats[] = {
    {ZE_IMAGE_FORMAT_LAYOUT_8, ZE_IMAGE_FORMAT_TYPE_UINT},
    {ZE_IMAGE_FORMAT_LAYOUT_8, ZE_IMAGE_FORMAT_TYPE_SINT},
    {ZE_IMAGE_FORMAT_LAYOUT_8, ZE_IMAGE_FORMAT_TYPE_UNORM},
    {ZE_IMAGE_FORMAT_LAYOUT_8, ZE_IMAGE_FORMAT_TYPE_SNORM},
    {ZE_IMAGE_FORMAT_LAYOUT_16, ZE_IMAGE_FORMAT_TYPE_UINT},
    {ZE_IMAGE_FORMAT_LAYOUT_16, ZE_IMAGE_FORMAT_TYPE_SINT},
    {ZE_IMAGE_FORMAT_LAYOUT_16, ZE_IMAGE_FORMAT_TYPE_UNORM},
    {ZE_IMAGE_FORMAT_LAYOUT_16, ZE_IMAGE_FORMAT_TYPE_SNORM},
    {ZE_IMAGE_FORMAT_LAYOUT_16, ZE_IMAGE_FORMAT_TYPE_FLOAT},
    {ZE_IMAGE_FORMAT_LAYOUT_32, ZE_IMAGE_FORMAT_TYPE_UINT},
    {ZE_IMAGE_FORMAT_LAYOUT_32, ZE_IMAGE_FORMAT_TYPE_SINT},
    {ZE_IMAGE_FORMAT_LAYOUT_32, ZE_IMAGE_FORMAT_TYPE_UNORM},
    {ZE_IMAGE_FORMAT_LAYOUT_32, ZE_IMAGE_FORMAT_TYPE_SNORM},
    {ZE_IMAGE_FORMAT_LAYOUT_32, ZE_IMAGE_FORMAT_TYPE_FLOAT},
    {ZE_IMAGE_FORMAT_LAYOUT_8_8, ZE_IMAGE_FORMAT_TYPE_UINT},
    {ZE_IMAGE_FORMAT_LAYOUT_8_8, ZE_IMAGE_FORMAT_TYPE_SINT},
    {ZE_IMAGE_FORMAT_LAYOUT_8_8, ZE_IMAGE_FORMAT_TYPE_UNORM},
    {ZE_IMAGE_FORMAT_LAYOUT_8_8, ZE_IMAGE_FORMAT_TYPE_SNORM},
    {ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8, ZE_IMAGE_FORMAT_TYPE_UINT},
    {ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8, ZE_IMAGE_FORMAT_TYPE_SINT},
    {ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8, ZE_IMAGE_FORMAT_TYPE_UNORM},
    {ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8, ZE_IMAGE_FORMAT_TYPE_SNORM},
    {ZE_IMAGE_FORMAT_LAYOUT_16_16, ZE_IMAGE_FORMAT_TYPE_UINT},
    {ZE_IMAGE_FORMAT_LAYOUT_16_16, ZE_IMAGE_FORMAT_TYPE_SINT},
    {ZE_IMAGE_FORMAT_LAYOUT_16_16, ZE_IMAGE_FORMAT_TYPE_UNORM},
    {ZE_IMAGE_FORMAT_LAYOUT_16_16, ZE_IMAGE_FORMAT_TYPE_SNORM},
    {ZE_IMAGE_FORMAT_LAYOUT_16_16, ZE_IMAGE_FORMAT_TYPE_FLOAT},
    {ZE_IMAGE_FORMAT_LAYOUT_16_16_16_16, ZE_IMAGE_FORMAT_TYPE_UINT},
    {ZE_IMAGE_FORMAT_LAYOUT_16_16_16_16, ZE_IMAGE_FORMAT_TYPE_SINT},
    {ZE_IMAGE_FORMAT_LAYOUT_16_16_16_16, ZE_IMAGE_FORMAT_TYPE_UNORM},
    {ZE_IMAGE_FORMAT_LAYOUT_16_16_16_16, ZE_IMAGE_FORMAT_TYPE_SNORM},
    {ZE_IMAGE_FORMAT_LAYOUT_16_16_16_16, ZE_IMAGE_FORMAT_TYPE_FLOAT},
    {ZE_IMAGE_FORMAT_LAYOUT_32_32, ZE_IMAGE_FORMAT_TYPE_UINT},
    {ZE_IMAGE_FORMAT_LAYOUT_32_32, ZE_IMAGE_FORMAT_TYPE_SINT},
    {ZE_IMAGE_FORMAT_LAYOUT_32_32, ZE_IMAGE_FORMAT_TYPE_UNORM},
    {ZE_IMAGE_FORMAT_LAYOUT_32_32, ZE_IMAGE_FORMAT_TYPE_SNORM},
    {ZE_IMAGE_FORMAT_LAYOUT_32_32, ZE_IMAGE_FORMAT_TYPE_FLOAT},
    {ZE_IMAGE_FORMAT_LAYOUT_32_32_32_32, ZE_IMAGE_FORMAT_TYPE_UINT},
    {ZE_IMAGE_FORMAT_LAYOUT_32_32_32_32, ZE_IMAGE_FORMAT_TYPE_SINT},
    {ZE_IMAGE_FORMAT_LAYOUT_32_32_32_32, ZE_IMAGE_FORMAT_TYPE_UNORM},
    {ZE_IMAGE_FORMAT_LAYOUT_32_32_32_32, ZE_IMAGE_FORMAT_TYPE_SNORM},
    {ZE_IMAGE_FORMAT_LAYOUT_32_32_32_32, ZE_IMAGE_FORMAT_TYPE_FLOAT},
    {ZE_IMAGE_FORMAT_LAYOUT_10_10_10_2, ZE_IMAGE_FORMAT_TYPE_UINT},
    {ZE_IMAGE_FORMAT_LAYOUT_10_10_10_2, ZE_IMAGE_FORMAT_TYPE_SINT},
    {ZE_IMAGE_FORMAT_LAYOUT_10_10_10_2, ZE_IMAGE_FORMAT_TYPE_UNORM},
    {ZE_IMAGE_FORMAT_LAYOUT_10_10_10_2, ZE_IMAGE_FORMAT_TYPE_SNORM},
    {ZE_IMAGE_FORMAT_LAYOUT_11_11_10, ZE_IMAGE_FORMAT_TYPE_FLOAT},
    {ZE_IMAGE_FORMAT_LAYOUT_5_6_5, ZE_IMAGE_FORMAT_TYPE_UNORM},
    {ZE_IMAGE_FORMAT_LAYOUT_5_5_5_1, ZE_IMAGE_FORMAT_TYPE_UNORM},
    {ZE_IMAGE_FORMAT_LAYOUT_4_4_4_4, ZE_IMAGE_FORMAT_TYPE_UNORM},
    {ZE_IMAGE_FORMAT_LAYOUT_Y8, ZE_IMAGE_FORMAT_TYPE_UNORM},
    {ZE_IMAGE_FORMAT_LAYOUT_NV12, ZE_IMAGE_FORMAT_TYPE_UNORM},
    {ZE_IMAGE_FORMAT_LAYOUT_YUYV, ZE_IMAGE_FORMAT_TYPE_UNORM},
    {ZE_IMAGE_FORMAT_LAYOUT_VYUY, ZE_IMAGE_FORMAT_TYPE_UNORM},
    {ZE_IMAGE_FORMAT_LAYOUT_YVYU, ZE_IMAGE_FORMAT_TYPE_UNORM},
    {ZE_IMAGE_FORMAT_LAYOUT_UYVY, ZE_IMAGE_FORMAT_TYPE_UNORM},
    {ZE_IMAGE_FORMAT_LAYOUT_AYUV, ZE_IMAGE_FORMAT_TYPE_UNORM},
    {ZE_IMAGE_FORMAT_LAYOUT_P010, ZE_IMAGE_FORMAT_TYPE_UNORM},
    {ZE_IMAGE_FORMAT_LAYOUT_Y410, ZE_IMAGE_FORMAT_TYPE_UNORM},
    {ZE_IMAGE_FORMAT_LAYOUT_P012, ZE_IMAGE_FORMAT_TYPE_UNORM},
    {ZE_IMAGE_FORMAT_LAYOUT_Y216, ZE_IMAGE_FORMAT_TYPE_UNORM},
    {ZE_IMAGE_FORMAT_LAYOUT_P016, ZE_IMAGE_FORMAT_TYPE_UNORM},
    {ZE_IMAGE_FORMAT_LAYOUT_RGBP, ZE_IMAGE_FORMAT_TYPE_UNORM},
    {ZE_IMAGE_FORMAT_LAYOUT_BRGP, ZE_IMAGE_FORMAT_TYPE_UNORM}};

INSTANTIATE_TEST_SUITE_P(
    validImageFormats,
    TestImageFormats,
    testing::ValuesIn(validFormats));

TEST(ImageFormatDescHelperTest, givenUnsupportedImageFormatLayoutAndTypeThenProperClEnumIsReturned) {
    auto invalid = static_cast<cl_channel_type>(CL_INVALID_VALUE);
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_8, ZE_IMAGE_FORMAT_TYPE_FLOAT}), invalid);
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_8_8, ZE_IMAGE_FORMAT_TYPE_FLOAT}), invalid);
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8, ZE_IMAGE_FORMAT_TYPE_FLOAT}), invalid);
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_32, ZE_IMAGE_FORMAT_TYPE_UNORM}), invalid);
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_10_10_10_2, ZE_IMAGE_FORMAT_TYPE_FLOAT}), invalid);
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_11_11_10, ZE_IMAGE_FORMAT_TYPE_UINT}), invalid);
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_11_11_10, ZE_IMAGE_FORMAT_TYPE_SINT}), invalid);
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_11_11_10, ZE_IMAGE_FORMAT_TYPE_UNORM}), invalid);
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_11_11_10, ZE_IMAGE_FORMAT_TYPE_SNORM}), invalid);
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_5_6_5, ZE_IMAGE_FORMAT_TYPE_UINT}), invalid);
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_5_6_5, ZE_IMAGE_FORMAT_TYPE_SINT}), invalid);
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_5_6_5, ZE_IMAGE_FORMAT_TYPE_SNORM}), invalid);
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_5_6_5, ZE_IMAGE_FORMAT_TYPE_FLOAT}), invalid);
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_5_5_5_1, ZE_IMAGE_FORMAT_TYPE_UINT}), invalid);
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_5_5_5_1, ZE_IMAGE_FORMAT_TYPE_SINT}), invalid);
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_5_5_5_1, ZE_IMAGE_FORMAT_TYPE_SNORM}), invalid);
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_5_5_5_1, ZE_IMAGE_FORMAT_TYPE_FLOAT}), invalid);
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_4_4_4_4, ZE_IMAGE_FORMAT_TYPE_UINT}), invalid);
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_4_4_4_4, ZE_IMAGE_FORMAT_TYPE_SINT}), invalid);
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_4_4_4_4, ZE_IMAGE_FORMAT_TYPE_SNORM}), invalid);
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_4_4_4_4, ZE_IMAGE_FORMAT_TYPE_FLOAT}), invalid);
}

TEST(ImageFormatDescHelperTest, givenYuvLayoutThenChannelDataTypeIsTakenFromLayoutInsteadOfFormatType) {
    // The format type is ignored for media layouts, so every type reports the same data type.
    const ze_image_format_layout_t layouts[] = {ZE_IMAGE_FORMAT_LAYOUT_NV12, ZE_IMAGE_FORMAT_LAYOUT_YUYV,
                                                ZE_IMAGE_FORMAT_LAYOUT_VYUY, ZE_IMAGE_FORMAT_LAYOUT_YVYU,
                                                ZE_IMAGE_FORMAT_LAYOUT_UYVY};
    const ze_image_format_type_t types[] = {ZE_IMAGE_FORMAT_TYPE_UINT, ZE_IMAGE_FORMAT_TYPE_SINT,
                                            ZE_IMAGE_FORMAT_TYPE_UNORM, ZE_IMAGE_FORMAT_TYPE_SNORM,
                                            ZE_IMAGE_FORMAT_TYPE_FLOAT};

    for (const auto layout : layouts) {
        for (const auto type : types) {
            EXPECT_EQ(getClChannelDataType({layout, type}), static_cast<cl_channel_type>(CL_UNORM_INT8))
                << "layout " << static_cast<uint32_t>(layout) << ", type " << static_cast<uint32_t>(type);
        }
    }
}

TEST(ImageFormatDescHelperTest, givenSupportedImageFormatLayoutAndTypeThenProperClEnumIsReturned) {
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_8, ZE_IMAGE_FORMAT_TYPE_UINT}), static_cast<cl_channel_type>(CL_UNSIGNED_INT8));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_8, ZE_IMAGE_FORMAT_TYPE_SINT}), static_cast<cl_channel_type>(CL_SIGNED_INT8));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_8, ZE_IMAGE_FORMAT_TYPE_UNORM}), static_cast<cl_channel_type>(CL_UNORM_INT8));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_8, ZE_IMAGE_FORMAT_TYPE_SNORM}), static_cast<cl_channel_type>(CL_SNORM_INT8));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_16, ZE_IMAGE_FORMAT_TYPE_UINT}), static_cast<cl_channel_type>(CL_UNSIGNED_INT16));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_16, ZE_IMAGE_FORMAT_TYPE_SINT}), static_cast<cl_channel_type>(CL_SIGNED_INT16));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_16, ZE_IMAGE_FORMAT_TYPE_UNORM}), static_cast<cl_channel_type>(CL_UNORM_INT16));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_16, ZE_IMAGE_FORMAT_TYPE_SNORM}), static_cast<cl_channel_type>(CL_SNORM_INT16));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_16, ZE_IMAGE_FORMAT_TYPE_FLOAT}), static_cast<cl_channel_type>(CL_HALF_FLOAT));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_32, ZE_IMAGE_FORMAT_TYPE_UINT}), static_cast<cl_channel_type>(CL_UNSIGNED_INT32));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_32, ZE_IMAGE_FORMAT_TYPE_SINT}), static_cast<cl_channel_type>(CL_SIGNED_INT32));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_32, ZE_IMAGE_FORMAT_TYPE_FLOAT}), static_cast<cl_channel_type>(CL_FLOAT));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_8_8, ZE_IMAGE_FORMAT_TYPE_UINT}), static_cast<cl_channel_type>(CL_UNSIGNED_INT8));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_8_8, ZE_IMAGE_FORMAT_TYPE_SINT}), static_cast<cl_channel_type>(CL_SIGNED_INT8));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_8_8, ZE_IMAGE_FORMAT_TYPE_UNORM}), static_cast<cl_channel_type>(CL_UNORM_INT8));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_8_8, ZE_IMAGE_FORMAT_TYPE_SNORM}), static_cast<cl_channel_type>(CL_SNORM_INT8));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_8_8_8, ZE_IMAGE_FORMAT_TYPE_UINT}), static_cast<cl_channel_type>(CL_UNSIGNED_INT8));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_8_8_8, ZE_IMAGE_FORMAT_TYPE_SINT}), static_cast<cl_channel_type>(CL_SIGNED_INT8));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_8_8_8, ZE_IMAGE_FORMAT_TYPE_UNORM}), static_cast<cl_channel_type>(CL_UNORM_INT8));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_8_8_8, ZE_IMAGE_FORMAT_TYPE_SNORM}), static_cast<cl_channel_type>(CL_SNORM_INT8));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8, ZE_IMAGE_FORMAT_TYPE_UINT}), static_cast<cl_channel_type>(CL_UNSIGNED_INT8));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8, ZE_IMAGE_FORMAT_TYPE_SINT}), static_cast<cl_channel_type>(CL_SIGNED_INT8));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8, ZE_IMAGE_FORMAT_TYPE_UNORM}), static_cast<cl_channel_type>(CL_UNORM_INT8));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8, ZE_IMAGE_FORMAT_TYPE_SNORM}), static_cast<cl_channel_type>(CL_SNORM_INT8));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_16_16, ZE_IMAGE_FORMAT_TYPE_UINT}), static_cast<cl_channel_type>(CL_UNSIGNED_INT16));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_16_16, ZE_IMAGE_FORMAT_TYPE_SINT}), static_cast<cl_channel_type>(CL_SIGNED_INT16));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_16_16, ZE_IMAGE_FORMAT_TYPE_UNORM}), static_cast<cl_channel_type>(CL_UNORM_INT16));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_16_16, ZE_IMAGE_FORMAT_TYPE_SNORM}), static_cast<cl_channel_type>(CL_SNORM_INT16));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_16_16, ZE_IMAGE_FORMAT_TYPE_FLOAT}), static_cast<cl_channel_type>(CL_HALF_FLOAT));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_16_16_16, ZE_IMAGE_FORMAT_TYPE_UINT}), static_cast<cl_channel_type>(CL_UNSIGNED_INT16));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_16_16_16, ZE_IMAGE_FORMAT_TYPE_SINT}), static_cast<cl_channel_type>(CL_SIGNED_INT16));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_16_16_16, ZE_IMAGE_FORMAT_TYPE_UNORM}), static_cast<cl_channel_type>(CL_UNORM_INT16));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_16_16_16, ZE_IMAGE_FORMAT_TYPE_SNORM}), static_cast<cl_channel_type>(CL_SNORM_INT16));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_16_16_16, ZE_IMAGE_FORMAT_TYPE_FLOAT}), static_cast<cl_channel_type>(CL_HALF_FLOAT));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_16_16_16_16, ZE_IMAGE_FORMAT_TYPE_UINT}), static_cast<cl_channel_type>(CL_UNSIGNED_INT16));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_16_16_16_16, ZE_IMAGE_FORMAT_TYPE_SINT}), static_cast<cl_channel_type>(CL_SIGNED_INT16));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_16_16_16_16, ZE_IMAGE_FORMAT_TYPE_UNORM}), static_cast<cl_channel_type>(CL_UNORM_INT16));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_16_16_16_16, ZE_IMAGE_FORMAT_TYPE_SNORM}), static_cast<cl_channel_type>(CL_SNORM_INT16));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_16_16_16_16, ZE_IMAGE_FORMAT_TYPE_FLOAT}), static_cast<cl_channel_type>(CL_HALF_FLOAT));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_32_32, ZE_IMAGE_FORMAT_TYPE_UINT}), static_cast<cl_channel_type>(CL_UNSIGNED_INT32));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_32_32, ZE_IMAGE_FORMAT_TYPE_SINT}), static_cast<cl_channel_type>(CL_SIGNED_INT32));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_32_32, ZE_IMAGE_FORMAT_TYPE_FLOAT}), static_cast<cl_channel_type>(CL_FLOAT));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_32_32_32, ZE_IMAGE_FORMAT_TYPE_UINT}), static_cast<cl_channel_type>(CL_UNSIGNED_INT32));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_32_32_32, ZE_IMAGE_FORMAT_TYPE_SINT}), static_cast<cl_channel_type>(CL_SIGNED_INT32));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_32_32_32, ZE_IMAGE_FORMAT_TYPE_FLOAT}), static_cast<cl_channel_type>(CL_FLOAT));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_32_32_32_32, ZE_IMAGE_FORMAT_TYPE_UINT}), static_cast<cl_channel_type>(CL_UNSIGNED_INT32));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_32_32_32_32, ZE_IMAGE_FORMAT_TYPE_SINT}), static_cast<cl_channel_type>(CL_SIGNED_INT32));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_32_32_32_32, ZE_IMAGE_FORMAT_TYPE_FLOAT}), static_cast<cl_channel_type>(CL_FLOAT));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_10_10_10_2, ZE_IMAGE_FORMAT_TYPE_UNORM}), static_cast<cl_channel_type>(CL_UNORM_INT_101010_2));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_5_6_5, ZE_IMAGE_FORMAT_TYPE_UNORM}), static_cast<cl_channel_type>(CL_UNORM_SHORT_565));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_5_5_5_1, ZE_IMAGE_FORMAT_TYPE_UNORM}), static_cast<cl_channel_type>(CL_UNORM_SHORT_555));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_NV12, ZE_IMAGE_FORMAT_TYPE_UNORM}), static_cast<cl_channel_type>(CL_UNORM_INT8));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_YUYV, ZE_IMAGE_FORMAT_TYPE_UNORM}), static_cast<cl_channel_type>(CL_UNORM_INT8));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_VYUY, ZE_IMAGE_FORMAT_TYPE_UNORM}), static_cast<cl_channel_type>(CL_UNORM_INT8));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_YVYU, ZE_IMAGE_FORMAT_TYPE_UNORM}), static_cast<cl_channel_type>(CL_UNORM_INT8));
    EXPECT_EQ(getClChannelDataType({ZE_IMAGE_FORMAT_LAYOUT_UYVY, ZE_IMAGE_FORMAT_TYPE_UNORM}), static_cast<cl_channel_type>(CL_UNORM_INT8));
}

TEST(ImageFormatDescHelperTest, givenYuvLayoutThenChannelOrderIsTakenFromLayoutInsteadOfSwizzles) {
    // Swizzles are irrelevant for YUV layouts, the layout alone determines the channel order.
    ze_image_format_t format{};
    format.type = ZE_IMAGE_FORMAT_TYPE_UNORM;
    format.x = ZE_IMAGE_FORMAT_SWIZZLE_R;
    format.y = ZE_IMAGE_FORMAT_SWIZZLE_R;
    format.z = ZE_IMAGE_FORMAT_SWIZZLE_R;
    format.w = ZE_IMAGE_FORMAT_SWIZZLE_R;

    format.layout = ZE_IMAGE_FORMAT_LAYOUT_NV12;
    EXPECT_EQ(getClChannelOrder(format, false), static_cast<cl_channel_order>(CL_NV12_INTEL));

    format.layout = ZE_IMAGE_FORMAT_LAYOUT_YUYV;
    EXPECT_EQ(getClChannelOrder(format, false), static_cast<cl_channel_order>(CL_YUYV_INTEL));

    format.layout = ZE_IMAGE_FORMAT_LAYOUT_VYUY;
    EXPECT_EQ(getClChannelOrder(format, false), static_cast<cl_channel_order>(CL_VYUY_INTEL));

    format.layout = ZE_IMAGE_FORMAT_LAYOUT_YVYU;
    EXPECT_EQ(getClChannelOrder(format, false), static_cast<cl_channel_order>(CL_YVYU_INTEL));

    format.layout = ZE_IMAGE_FORMAT_LAYOUT_UYVY;
    EXPECT_EQ(getClChannelOrder(format, false), static_cast<cl_channel_order>(CL_UYVY_INTEL));
}

TEST(ImageFormatDescHelperTest, givenSwizzlesThenEqualityIsProperlyDetermined) {
    Swizzles ref{ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G, ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_A};
    EXPECT_FALSE((ref == Swizzles{ZE_IMAGE_FORMAT_SWIZZLE_0, ZE_IMAGE_FORMAT_SWIZZLE_0, ZE_IMAGE_FORMAT_SWIZZLE_0, ZE_IMAGE_FORMAT_SWIZZLE_0}));
    EXPECT_FALSE((ref == Swizzles{ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_0, ZE_IMAGE_FORMAT_SWIZZLE_0, ZE_IMAGE_FORMAT_SWIZZLE_0}));
    EXPECT_FALSE((ref == Swizzles{ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G, ZE_IMAGE_FORMAT_SWIZZLE_0, ZE_IMAGE_FORMAT_SWIZZLE_0}));
    EXPECT_FALSE((ref == Swizzles{ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G, ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_0}));
    EXPECT_TRUE((ref == Swizzles{ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G, ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_A}));
}

TEST(ImageFormatDescHelperTest, givenSupportedSwizzlesThenProperClEnumIsReturned) {
    ze_image_format_t format{};

    format.x = ZE_IMAGE_FORMAT_SWIZZLE_R;
    format.y = ZE_IMAGE_FORMAT_SWIZZLE_0;
    format.z = ZE_IMAGE_FORMAT_SWIZZLE_0;
    format.w = ZE_IMAGE_FORMAT_SWIZZLE_1;
    EXPECT_EQ(getClChannelOrder(format, false), static_cast<cl_channel_order>(CL_R));

    format.x = ZE_IMAGE_FORMAT_SWIZZLE_0;
    format.y = ZE_IMAGE_FORMAT_SWIZZLE_0;
    format.z = ZE_IMAGE_FORMAT_SWIZZLE_0;
    format.w = ZE_IMAGE_FORMAT_SWIZZLE_R;
    EXPECT_EQ(getClChannelOrder(format, false), static_cast<cl_channel_order>(CL_A));

    format.x = ZE_IMAGE_FORMAT_SWIZZLE_R;
    format.y = ZE_IMAGE_FORMAT_SWIZZLE_G;
    format.z = ZE_IMAGE_FORMAT_SWIZZLE_0;
    format.w = ZE_IMAGE_FORMAT_SWIZZLE_1;
    EXPECT_EQ(getClChannelOrder(format, false), static_cast<cl_channel_order>(CL_RG));

    format.x = ZE_IMAGE_FORMAT_SWIZZLE_R;
    format.y = ZE_IMAGE_FORMAT_SWIZZLE_0;
    format.z = ZE_IMAGE_FORMAT_SWIZZLE_0;
    format.w = ZE_IMAGE_FORMAT_SWIZZLE_G;
    EXPECT_EQ(getClChannelOrder(format, false), static_cast<cl_channel_order>(CL_RA));

    format.x = ZE_IMAGE_FORMAT_SWIZZLE_R;
    format.y = ZE_IMAGE_FORMAT_SWIZZLE_G;
    format.z = ZE_IMAGE_FORMAT_SWIZZLE_B;
    format.w = ZE_IMAGE_FORMAT_SWIZZLE_1;
    EXPECT_EQ(getClChannelOrder(format, false), static_cast<cl_channel_order>(CL_RGB));

    format.x = ZE_IMAGE_FORMAT_SWIZZLE_R;
    format.y = ZE_IMAGE_FORMAT_SWIZZLE_G;
    format.z = ZE_IMAGE_FORMAT_SWIZZLE_B;
    format.w = ZE_IMAGE_FORMAT_SWIZZLE_A;
    EXPECT_EQ(getClChannelOrder(format, false), static_cast<cl_channel_order>(CL_RGBA));

    format.x = ZE_IMAGE_FORMAT_SWIZZLE_A;
    format.y = ZE_IMAGE_FORMAT_SWIZZLE_R;
    format.z = ZE_IMAGE_FORMAT_SWIZZLE_G;
    format.w = ZE_IMAGE_FORMAT_SWIZZLE_B;
    EXPECT_EQ(getClChannelOrder(format, false), static_cast<cl_channel_order>(CL_ARGB));

    format.x = ZE_IMAGE_FORMAT_SWIZZLE_A;
    format.y = ZE_IMAGE_FORMAT_SWIZZLE_B;
    format.z = ZE_IMAGE_FORMAT_SWIZZLE_G;
    format.w = ZE_IMAGE_FORMAT_SWIZZLE_R;
    EXPECT_EQ(getClChannelOrder(format, false), static_cast<cl_channel_order>(CL_ABGR));

    format.x = ZE_IMAGE_FORMAT_SWIZZLE_B;
    format.y = ZE_IMAGE_FORMAT_SWIZZLE_G;
    format.z = ZE_IMAGE_FORMAT_SWIZZLE_R;
    format.w = ZE_IMAGE_FORMAT_SWIZZLE_A;
    EXPECT_EQ(getClChannelOrder(format, false), static_cast<cl_channel_order>(CL_BGRA));

    format.x = ZE_IMAGE_FORMAT_SWIZZLE_D;
    format.y = ZE_IMAGE_FORMAT_SWIZZLE_0;
    format.z = ZE_IMAGE_FORMAT_SWIZZLE_0;
    format.w = ZE_IMAGE_FORMAT_SWIZZLE_1;
    EXPECT_EQ(getClChannelOrder(format, false), static_cast<cl_channel_order>(CL_DEPTH));

    format.x = ZE_IMAGE_FORMAT_SWIZZLE_R;
    format.y = ZE_IMAGE_FORMAT_SWIZZLE_R;
    format.z = ZE_IMAGE_FORMAT_SWIZZLE_R;
    format.w = ZE_IMAGE_FORMAT_SWIZZLE_1;
    EXPECT_EQ(getClChannelOrder(format, false), static_cast<cl_channel_order>(CL_LUMINANCE));

    format.x = ZE_IMAGE_FORMAT_SWIZZLE_R;
    format.y = ZE_IMAGE_FORMAT_SWIZZLE_R;
    format.z = ZE_IMAGE_FORMAT_SWIZZLE_R;
    format.w = ZE_IMAGE_FORMAT_SWIZZLE_R;
    EXPECT_EQ(getClChannelOrder(format, false), static_cast<cl_channel_order>(CL_INTENSITY));

    format.x = ZE_IMAGE_FORMAT_SWIZZLE_R;
    format.y = ZE_IMAGE_FORMAT_SWIZZLE_G;
    format.z = ZE_IMAGE_FORMAT_SWIZZLE_B;
    format.w = ZE_IMAGE_FORMAT_SWIZZLE_A;
    EXPECT_EQ(getClChannelOrder(format, true), static_cast<cl_channel_order>(CL_sRGBA));

    format.x = ZE_IMAGE_FORMAT_SWIZZLE_B;
    format.y = ZE_IMAGE_FORMAT_SWIZZLE_G;
    format.z = ZE_IMAGE_FORMAT_SWIZZLE_R;
    format.w = ZE_IMAGE_FORMAT_SWIZZLE_A;
    EXPECT_EQ(getClChannelOrder(format, true), static_cast<cl_channel_order>(CL_sBGRA));
}

HWTEST2_F(ImageCreate, givenSrgbExtDescWhenInitializingImageThenSrgbFormatIsUsed, ImageSupport) {
    ze_srgb_ext_desc_t srgbExtDesc = {};
    srgbExtDesc.stype = ZE_STRUCTURE_TYPE_SRGB_EXT_DESC;
    srgbExtDesc.pNext = nullptr;
    srgbExtDesc.sRGB = true;

    ze_image_desc_t desc = {};
    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.pNext = &srgbExtDesc;
    desc.type = ZE_IMAGE_TYPE_2D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_UNORM;
    desc.format.x = ZE_IMAGE_FORMAT_SWIZZLE_R;
    desc.format.y = ZE_IMAGE_FORMAT_SWIZZLE_G;
    desc.format.z = ZE_IMAGE_FORMAT_SWIZZLE_B;
    desc.format.w = ZE_IMAGE_FORMAT_SWIZZLE_A;
    desc.width = 11;
    desc.height = 13;
    desc.depth = 1;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &desc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    EXPECT_TRUE(imageHW->srgbImage);
    EXPECT_EQ(imageHW->imgInfo.surfaceFormat->genxSurfaceFormat, NEO::GFX3DSTATE_SURFACEFORMAT_R8G8B8A8_UNORM_SRGB);
}

HWTEST2_F(ImageCreate, givenSrgbExtDescWithUnsupportedLayoutWhenInitializingThenErrorReturned, ImageSupport) {
    ze_srgb_ext_desc_t srgbExtDesc = {};
    srgbExtDesc.stype = ZE_STRUCTURE_TYPE_SRGB_EXT_DESC;
    srgbExtDesc.pNext = nullptr;
    srgbExtDesc.sRGB = true;

    ze_image_desc_t desc = {};
    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.pNext = &srgbExtDesc;
    desc.type = ZE_IMAGE_TYPE_2D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_16_16_16_16;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_UNORM;
    desc.format.x = ZE_IMAGE_FORMAT_SWIZZLE_R;
    desc.format.y = ZE_IMAGE_FORMAT_SWIZZLE_G;
    desc.format.z = ZE_IMAGE_FORMAT_SWIZZLE_B;
    desc.format.w = ZE_IMAGE_FORMAT_SWIZZLE_A;
    desc.width = 11;
    desc.height = 13;
    desc.depth = 1;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &desc);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_IMAGE_FORMAT, ret);
}

HWTEST2_F(ImageCreate, givenSrgbExtDescWithUnsupportedTypeWhenInitializingThenErrorReturned, ImageSupport) {
    ze_srgb_ext_desc_t srgbExtDesc = {};
    srgbExtDesc.stype = ZE_STRUCTURE_TYPE_SRGB_EXT_DESC;
    srgbExtDesc.pNext = nullptr;
    srgbExtDesc.sRGB = true;

    ze_image_desc_t desc = {};
    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.pNext = &srgbExtDesc;
    desc.type = ZE_IMAGE_TYPE_2D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_SINT;
    desc.format.x = ZE_IMAGE_FORMAT_SWIZZLE_R;
    desc.format.y = ZE_IMAGE_FORMAT_SWIZZLE_G;
    desc.format.z = ZE_IMAGE_FORMAT_SWIZZLE_B;
    desc.format.w = ZE_IMAGE_FORMAT_SWIZZLE_A;
    desc.width = 11;
    desc.height = 13;
    desc.depth = 1;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &desc);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_IMAGE_FORMAT, ret);
}

HWTEST2_F(ImageCreate, givenSrgbExtDescWithFalseWhenInitializingThenSrgbNotSet, ImageSupport) {
    ze_srgb_ext_desc_t srgbExtDesc = {};
    srgbExtDesc.stype = ZE_STRUCTURE_TYPE_SRGB_EXT_DESC;
    srgbExtDesc.pNext = nullptr;
    srgbExtDesc.sRGB = false;

    ze_image_desc_t desc = {};
    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.pNext = &srgbExtDesc;
    desc.type = ZE_IMAGE_TYPE_2D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_UNORM;
    desc.format.x = ZE_IMAGE_FORMAT_SWIZZLE_R;
    desc.format.y = ZE_IMAGE_FORMAT_SWIZZLE_G;
    desc.format.z = ZE_IMAGE_FORMAT_SWIZZLE_B;
    desc.format.w = ZE_IMAGE_FORMAT_SWIZZLE_A;
    desc.width = 11;
    desc.height = 13;
    desc.depth = 1;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &desc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    EXPECT_FALSE(imageHW->srgbImage);
    EXPECT_NE(imageHW->imgInfo.surfaceFormat->genxSurfaceFormat, NEO::GFX3DSTATE_SURFACEFORMAT_R8G8B8A8_UNORM_SRGB);
}

using ImageGetMemoryProperties = Test<DeviceFixture>;

HWTEST_F(ImageGetMemoryProperties, givenImageMemoryPropertiesExpStructureWhenGetMemroyPropertiesThenProperDataAreSet) {
    ze_image_desc_t zeDesc = {};
    zeDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    zeDesc.arraylevels = 1u;
    zeDesc.depth = 1u;
    zeDesc.height = 1u;
    zeDesc.width = 1u;
    zeDesc.miplevels = 1u;
    zeDesc.type = ZE_IMAGE_TYPE_2DARRAY;
    zeDesc.flags = ZE_IMAGE_FLAG_BIAS_UNCACHED;

    zeDesc.format = {ZE_IMAGE_FORMAT_LAYOUT_32,
                     ZE_IMAGE_FORMAT_TYPE_UINT,
                     ZE_IMAGE_FORMAT_SWIZZLE_R,
                     ZE_IMAGE_FORMAT_SWIZZLE_G,
                     ZE_IMAGE_FORMAT_SWIZZLE_B,
                     ZE_IMAGE_FORMAT_SWIZZLE_A};

    Image *imagePtr;
    auto result = Image::create(device, &zeDesc, &imagePtr);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
    std::unique_ptr<L0::Image> image(imagePtr);

    ASSERT_NE(image, nullptr);

    ze_image_memory_properties_exp_t imageMemoryPropertiesExp = {};

    image->getMemoryProperties(&imageMemoryPropertiesExp);

    auto imageInfo = image->getImageInfo();

    EXPECT_EQ(imageInfo.size, imageMemoryPropertiesExp.size);
    EXPECT_EQ(imageInfo.slicePitch, imageMemoryPropertiesExp.slicePitch);
    EXPECT_EQ(imageInfo.rowPitch, imageMemoryPropertiesExp.rowPitch);
}

HWTEST_F(ImageGetMemoryProperties, givenDebugFlagSetWhenCreatingImageThenEnableCompression) {
    DebugManagerStateRestore restore;

    device->getNEODevice()->getRootDeviceEnvironment().getMutableHardwareInfo()->capabilityTable.ftrRenderCompressedImages = true;

    ze_image_desc_t zeDesc = {};
    zeDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    zeDesc.arraylevels = 1u;
    zeDesc.depth = 1u;
    zeDesc.height = 1u;
    zeDesc.width = 1u;
    zeDesc.miplevels = 1u;
    zeDesc.type = ZE_IMAGE_TYPE_2DARRAY;
    zeDesc.flags = ZE_IMAGE_FLAG_BIAS_UNCACHED;

    zeDesc.format = {ZE_IMAGE_FORMAT_LAYOUT_32,
                     ZE_IMAGE_FORMAT_TYPE_UINT,
                     ZE_IMAGE_FORMAT_SWIZZLE_R,
                     ZE_IMAGE_FORMAT_SWIZZLE_G,
                     ZE_IMAGE_FORMAT_SWIZZLE_B,
                     ZE_IMAGE_FORMAT_SWIZZLE_A};

    {
        Image *imagePtr = nullptr;
        auto result = Image::create(device, &zeDesc, &imagePtr);
        EXPECT_EQ(result, ZE_RESULT_SUCCESS);
        EXPECT_NE(nullptr, imagePtr);
        std::unique_ptr<L0::Image> image(imagePtr);

        auto &l0GfxCoreHelper = device->getNEODevice()->getRootDeviceEnvironment().getHelper<L0GfxCoreHelper>();
        EXPECT_EQ(l0GfxCoreHelper.imageCompressionSupported(device->getHwInfo()), image->getAllocation()->isCompressionEnabled());
    }

    {
        NEO::debugManager.flags.RenderCompressedImagesEnabled.set(1);

        ze_external_memory_import_win32_handle_t compressionHint = {};
        compressionHint.stype = ZE_STRUCTURE_TYPE_MEMORY_COMPRESSION_HINTS_EXT_DESC;
        compressionHint.flags = ZE_MEMORY_COMPRESSION_HINTS_EXT_FLAG_UNCOMPRESSED;

        zeDesc.pNext = &compressionHint;

        Image *imagePtr = nullptr;
        auto result = Image::create(device, &zeDesc, &imagePtr);
        EXPECT_EQ(result, ZE_RESULT_SUCCESS);
        EXPECT_NE(nullptr, imagePtr);
        std::unique_ptr<L0::Image> image(imagePtr);

        EXPECT_FALSE(image->getAllocation()->isCompressionEnabled());

        zeDesc.pNext = nullptr;
    }

    {
        NEO::debugManager.flags.RenderCompressedImagesEnabled.set(1);

        Image *imagePtr = nullptr;
        auto result = Image::create(device, &zeDesc, &imagePtr);
        EXPECT_EQ(result, ZE_RESULT_SUCCESS);
        EXPECT_NE(nullptr, imagePtr);
        std::unique_ptr<L0::Image> image(imagePtr);

        EXPECT_TRUE(image->getAllocation()->isCompressionEnabled());
    }

    {
        NEO::debugManager.flags.RenderCompressedImagesEnabled.set(0);

        Image *imagePtr = nullptr;
        auto result = Image::create(device, &zeDesc, &imagePtr);
        EXPECT_EQ(result, ZE_RESULT_SUCCESS);
        EXPECT_NE(nullptr, imagePtr);
        std::unique_ptr<L0::Image> image(imagePtr);

        EXPECT_FALSE(image->getAllocation()->isCompressionEnabled());
    }
}

HWTEST_F(ImageGetMemoryProperties, givenDebugFlagSetWhenCreatingLinearImageThenDontEnableCompression) {
    DebugManagerStateRestore restore;

    device->getNEODevice()->getRootDeviceEnvironment().getMutableHardwareInfo()->capabilityTable.ftrRenderCompressedImages = true;

    ze_image_desc_t zeDesc = {};
    zeDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    zeDesc.arraylevels = 1u;
    zeDesc.depth = 1u;
    zeDesc.height = 1u;
    zeDesc.width = 1u;
    zeDesc.miplevels = 1u;
    zeDesc.type = ZE_IMAGE_TYPE_1D;
    zeDesc.flags = ZE_IMAGE_FLAG_BIAS_UNCACHED;

    zeDesc.format = {ZE_IMAGE_FORMAT_LAYOUT_32,
                     ZE_IMAGE_FORMAT_TYPE_UINT,
                     ZE_IMAGE_FORMAT_SWIZZLE_R,
                     ZE_IMAGE_FORMAT_SWIZZLE_G,
                     ZE_IMAGE_FORMAT_SWIZZLE_B,
                     ZE_IMAGE_FORMAT_SWIZZLE_A};

    Image *imagePtr = nullptr;
    auto result = Image::create(device, &zeDesc, &imagePtr);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
    EXPECT_NE(nullptr, imagePtr);
    std::unique_ptr<L0::Image> image(imagePtr);

    EXPECT_FALSE(image->getAllocation()->isCompressionEnabled());
}

template <typename FamilyType>
uint32_t getCompressionFormatInSlot(L0::Image *image, uint32_t bindlessSlot) {
    auto surfaceState = FamilyType::cmdInitRenderSurfaceState;
    image->copySurfaceStateToSSH(&surfaceState, 0u, bindlessSlot, false, 0u);
    return static_cast<uint32_t>(surfaceState.getCompressionFormat());
}

HWTEST2_F(ImageCreate, givenCompressedImageWhenCreatingImageThenCompressionFormatIsProgrammedInAllSurfaceStates, SupportsLegacyRenderSurfaceStateAndAtLeastXeCore) {
    DebugManagerStateRestore restore;
    NEO::debugManager.flags.RenderCompressedImagesEnabled.set(1);
    device->getNEODevice()->getRootDeviceEnvironment().getMutableHardwareInfo()->capabilityTable.ftrRenderCompressedImages = true;

    constexpr uint32_t compressionFormat = 0xA;
    auto gmmClientContext = static_cast<NEO::MockGmmClientContext *>(device->getNEODevice()->getGmmHelper()->getClientContext());
    gmmClientContext->compressionFormatToReturn = static_cast<uint8_t>(compressionFormat);
    ASSERT_NE(compressionFormat, static_cast<uint32_t>(FamilyType::cmdInitRenderSurfaceState.getCompressionFormat()));

    ze_image_desc_t desc = {ZE_STRUCTURE_TYPE_IMAGE_DESC,
                            nullptr,
                            ZE_IMAGE_FLAG_KERNEL_WRITE,
                            ZE_IMAGE_TYPE_2D,
                            {ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8, ZE_IMAGE_FORMAT_TYPE_UNORM,
                             ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G,
                             ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_A},
                            64,
                            64,
                            1,
                            0,
                            0};

    Image *imagePtr = nullptr;
    ASSERT_EQ(ZE_RESULT_SUCCESS, Image::create(device, &desc, &imagePtr));
    std::unique_ptr<L0::Image> image(imagePtr);
    ASSERT_TRUE(image->getAllocation()->isCompressionEnabled());

    EXPECT_EQ(compressionFormat, getCompressionFormatInSlot<FamilyType>(image.get(), NEO::BindlessImageSlot::image));
    EXPECT_EQ(compressionFormat, getCompressionFormatInSlot<FamilyType>(image.get(), NEO::BindlessImageSlot::redescribedImage));
    if (device->getProductHelper().isPackedCopyFormatSupported()) {
        EXPECT_EQ(compressionFormat, getCompressionFormatInSlot<FamilyType>(image.get(), NEO::BindlessImageSlot::packedImage));
    }
}

HWTEST2_F(ImageCreate, givenUncompressedImageWhenCreatingImageThenCompressionFormatIsNotProgrammed, SupportsLegacyRenderSurfaceStateAndAtLeastXeCore) {
    DebugManagerStateRestore restore;
    NEO::debugManager.flags.RenderCompressedImagesEnabled.set(0);

    const auto defaultCompressionFormat = static_cast<uint32_t>(FamilyType::cmdInitRenderSurfaceState.getCompressionFormat());
    auto gmmClientContext = static_cast<NEO::MockGmmClientContext *>(device->getNEODevice()->getGmmHelper()->getClientContext());
    gmmClientContext->compressionFormatToReturn = static_cast<uint8_t>(defaultCompressionFormat + 1);

    ze_image_desc_t desc = {ZE_STRUCTURE_TYPE_IMAGE_DESC,
                            nullptr,
                            ZE_IMAGE_FLAG_KERNEL_WRITE,
                            ZE_IMAGE_TYPE_2D,
                            {ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8, ZE_IMAGE_FORMAT_TYPE_UNORM,
                             ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G,
                             ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_A},
                            64,
                            64,
                            1,
                            0,
                            0};

    Image *imagePtr = nullptr;
    ASSERT_EQ(ZE_RESULT_SUCCESS, Image::create(device, &desc, &imagePtr));
    std::unique_ptr<L0::Image> image(imagePtr);
    ASSERT_FALSE(image->getAllocation()->isCompressionEnabled());

    EXPECT_EQ(defaultCompressionFormat, getCompressionFormatInSlot<FamilyType>(image.get(), NEO::BindlessImageSlot::image));
    EXPECT_EQ(defaultCompressionFormat, getCompressionFormatInSlot<FamilyType>(image.get(), NEO::BindlessImageSlot::redescribedImage));
    if (device->getProductHelper().isPackedCopyFormatSupported()) {
        EXPECT_EQ(defaultCompressionFormat, getCompressionFormatInSlot<FamilyType>(image.get(), NEO::BindlessImageSlot::packedImage));
    }
}

HWTEST2_F(ImageView, givenMediaCompressedPlanarImageWhenCreatingPlaneViewsThenCompressionFormatIsAdjustedForEachPlane, IsXeHpgCore) {
    ze_image_desc_t srcImgDesc = {ZE_STRUCTURE_TYPE_IMAGE_DESC,
                                  nullptr,
                                  ZE_IMAGE_FLAG_KERNEL_WRITE,
                                  ZE_IMAGE_TYPE_2D,
                                  {ZE_IMAGE_FORMAT_LAYOUT_NV12, ZE_IMAGE_FORMAT_TYPE_UINT,
                                   ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G,
                                   ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_A},
                                  32,
                                  32,
                                  1,
                                  0,
                                  0};

    Image *imagePtr = nullptr;
    ASSERT_EQ(ZE_RESULT_SUCCESS, Image::create(device, &srcImgDesc, &imagePtr));
    std::unique_ptr<L0::Image> image(imagePtr);

    auto gmm = image->getAllocation()->getDefaultGmm();
    ASSERT_NE(nullptr, gmm);
    gmm->setCompressionEnabled(true);
    static_cast<NEO::MockGmmResourceInfo *>(gmm->gmmResourceInfo.get())->mockResourceCreateParams.Flags.Info.MediaCompressed = true;
    auto gmmClientContext = static_cast<NEO::MockGmmClientContext *>(device->getNEODevice()->getGmmHelper()->getClientContext());

    struct {
        uint32_t planeIndex;
        ze_image_format_layout_t layout;
        uint8_t mediaCompressionFormat;
        uint32_t expectedCompressionFormat;
    } planeCases[] = {
        {0u, ZE_IMAGE_FORMAT_LAYOUT_8, 0x17, 0x07},   // luma keeps the low 4 bits
        {1u, ZE_IMAGE_FORMAT_LAYOUT_8_8, 0x07, 0x17}, // chroma sets bit 4
    };

    for (const auto &planeCase : planeCases) {
        gmmClientContext->compressionFormatToReturn = planeCase.mediaCompressionFormat;
        const auto mediaCompressionFormatCalls = gmmClientContext->getMediaSurfaceStateCompressionFormatCalled;

        ze_image_view_planar_exp_desc_t planeDesc = {};
        planeDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_VIEW_PLANAR_EXP_DESC;
        planeDesc.planeIndex = planeCase.planeIndex;

        ze_image_desc_t viewDesc = srcImgDesc;
        viewDesc.pNext = &planeDesc;
        viewDesc.format.layout = planeCase.layout;

        ze_image_handle_t planeView = nullptr;
        ASSERT_EQ(ZE_RESULT_SUCCESS, image->createView(device, &viewDesc, &planeView));
        auto planeImage = Image::fromHandle(planeView);

        EXPECT_LT(mediaCompressionFormatCalls, gmmClientContext->getMediaSurfaceStateCompressionFormatCalled) << planeCase.planeIndex;
        EXPECT_EQ(planeCase.expectedCompressionFormat, getCompressionFormatInSlot<FamilyType>(planeImage, NEO::BindlessImageSlot::image)) << planeCase.planeIndex;
        EXPECT_EQ(planeCase.expectedCompressionFormat, getCompressionFormatInSlot<FamilyType>(planeImage, NEO::BindlessImageSlot::redescribedImage)) << planeCase.planeIndex;

        zeImageDestroy(planeView);
    }
}

HWTEST2_F(ImageCreate, givenImageFromCompressedBufferWhenCreatingImageThenBufferCompressionFormatIsProgrammed, IsXeHpgCore) {
    DebugManagerStateRestore restore;

    constexpr uint32_t width = 64;
    constexpr uint32_t height = 64;
    void *ptr = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocDeviceMem(device, &deviceDesc, width * height * sizeof(uint32_t), 0, &ptr));

    auto allocData = device->getDriverHandle()->getSvmAllocsManager()->getSVMAlloc(ptr);
    ASSERT_NE(nullptr, allocData);
    auto bufferGmm = allocData->gpuAllocations.getGraphicsAllocation(device->getRootDeviceIndex())->getDefaultGmm();
    ASSERT_NE(nullptr, bufferGmm);
    bufferGmm->setCompressionEnabled(true);

    constexpr uint32_t imageCompressionFormat = 0xA;
    auto gmmClientContext = static_cast<NEO::MockGmmClientContext *>(device->getNEODevice()->getGmmHelper()->getClientContext());
    gmmClientContext->compressionFormatToReturn = static_cast<uint8_t>(imageCompressionFormat);

    ze_image_pitched_exp_desc_t pitchedDesc = {};
    pitchedDesc.stype = ZE_STRUCTURE_TYPE_PITCHED_IMAGE_EXP_DESC;
    pitchedDesc.ptr = ptr;

    ze_image_desc_t desc = {ZE_STRUCTURE_TYPE_IMAGE_DESC,
                            &pitchedDesc,
                            ZE_IMAGE_FLAG_KERNEL_WRITE,
                            ZE_IMAGE_TYPE_2D,
                            {ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8, ZE_IMAGE_FORMAT_TYPE_UINT,
                             ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G,
                             ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_A},
                            width,
                            height,
                            1,
                            0,
                            0};

    struct {
        int32_t forcedBufferCompressionFormat;
        uint32_t expectedCompressionFormat;
    } overrideCases[] = {
        {-1, imageCompressionFormat},
        {0xC, 0xC},
    };

    for (const auto &overrideCase : overrideCases) {
        NEO::debugManager.flags.ForceBufferCompressionFormat.set(overrideCase.forcedBufferCompressionFormat);

        auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
        ASSERT_EQ(ZE_RESULT_SUCCESS, imageHW->initialize(device, &desc));
        ASSERT_TRUE(imageHW->imageFromBuffer);

        EXPECT_EQ(overrideCase.expectedCompressionFormat, getCompressionFormatInSlot<FamilyType>(imageHW.get(), NEO::BindlessImageSlot::image)) << overrideCase.forcedBufferCompressionFormat;
        EXPECT_EQ(overrideCase.expectedCompressionFormat, getCompressionFormatInSlot<FamilyType>(imageHW.get(), NEO::BindlessImageSlot::redescribedImage)) << overrideCase.forcedBufferCompressionFormat;
    }

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(ptr));
}

HWTEST2_F(ImageCreate, givenImageSizeZeroThenDummyImageIsCreated, IsAtMostXeHpgCore) {
    ze_image_desc_t desc = {};

    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.type = ZE_IMAGE_TYPE_3D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
    desc.format.x = desc.format.y = desc.format.z = desc.format.w = ZE_IMAGE_FORMAT_SWIZZLE_R;
    desc.width = 0;
    desc.height = 0;
    desc.depth = 0;

    L0::Image *imagePtr;

    auto result = Image::create(device, &desc, &imagePtr);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);
    auto image = whiteboxCast(imagePtr);
    ASSERT_NE(nullptr, image);

    auto alloc = image->getAllocation();
    ASSERT_NE(nullptr, alloc);

    auto renderSurfaceState = FamilyType::cmdInitRenderSurfaceState;
    image->copySurfaceStateToSSH(&renderSurfaceState, 0u, NEO::BindlessImageSlot::image, false, 0u);

    EXPECT_EQ(1u, renderSurfaceState.getWidth());
    EXPECT_EQ(1u, renderSurfaceState.getHeight());
    EXPECT_EQ(1u, renderSurfaceState.getDepth());

    image->destroy();
}

HWTEST2_F(ImageCreate, WhenGettingImagePropertiesThenFilterFlagsAreValid, IsAtMostXeHpgCore) {
    ze_image_properties_t properties;

    ze_image_desc_t desc = {};

    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.type = ZE_IMAGE_TYPE_3D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
    desc.format.x = desc.format.y = desc.format.z = desc.format.w = ZE_IMAGE_FORMAT_SWIZZLE_R;
    desc.width = 10;
    desc.height = 10;
    desc.depth = 10;

    auto result = device->imageGetProperties(&desc, &properties);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    auto samplerFilterFlagsValid = (properties.samplerFilterFlags ==
                                    ZE_IMAGE_SAMPLER_FILTER_FLAG_POINT) ||
                                   (properties.samplerFilterFlags ==
                                    ZE_IMAGE_SAMPLER_FILTER_FLAG_LINEAR);
    EXPECT_TRUE(samplerFilterFlagsValid);
}

HWTEST2_F(ImageCreate, WhenDestroyingImageThenSuccessIsReturned, IsAtMostXeHpgCore) {
    ze_image_desc_t desc = {};
    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    L0::Image *imagePtr;

    auto result = Image::create(device, &desc, &imagePtr);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);

    auto image = whiteboxCast(imagePtr);
    ASSERT_NE(nullptr, image);

    result = zeImageDestroy(image->toHandle());
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
}

HWTEST2_F(ImageCreate, WhenCreatingImageThenNonNullPointerIsReturned, IsAtMostXeHpgCore) {
    ze_image_desc_t desc = {};
    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    L0::Image *imagePtr;

    auto result = Image::create(device, &desc, &imagePtr);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);

    auto image = whiteboxCast(imagePtr);
    ASSERT_NE(nullptr, image);

    image->destroy();
}

HWTEST2_F(ImageCreate, givenInvalidGfxCoreFamilyThenNullIsReturned, IsAtMostXeHpgCore) {
    ze_image_desc_t desc = {};
    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    L0::Image *imagePtr;

    VariableBackup<GFXCORE_FAMILY> coreFamilyBackup(&device->getNEODevice()->getRootDeviceEnvironmentRef().getMutableHardwareInfo()->platform.eRenderCoreFamily, IGFX_UNKNOWN_CORE);
    auto result = Image::create(device, &desc, &imagePtr);
    ASSERT_NE(ZE_RESULT_SUCCESS, result);

    auto image = whiteboxCast(imagePtr);
    ASSERT_EQ(nullptr, image);
}

HWTEST2_F(ImageCreate, WhenImageIsCreatedThenDescMatchesAllocation, IsAtMostXeHpgCore) {
    ze_image_desc_t desc = {};

    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.type = ZE_IMAGE_TYPE_3D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
    desc.format.x = desc.format.y = desc.format.z = desc.format.w = ZE_IMAGE_FORMAT_SWIZZLE_R;
    desc.width = 10;
    desc.height = 10;
    desc.depth = 10;

    L0::Image *imagePtr;

    auto result = Image::create(device, &desc, &imagePtr);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);
    auto image = whiteboxCast(imagePtr);
    ASSERT_NE(nullptr, image);

    auto alloc = image->getAllocation();
    ASSERT_NE(nullptr, alloc);

    image->destroy();
}

HWTEST2_F(ImageCreate, WhenImageIsCreatedThenDescMatchesSurface, IsAtMostDg2) {
    using RENDER_SURFACE_STATE = typename FamilyType::RENDER_SURFACE_STATE;

    ze_image_desc_t desc = {};

    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.type = ZE_IMAGE_TYPE_3D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
    desc.format.x = ZE_IMAGE_FORMAT_SWIZZLE_R;
    desc.format.y = ZE_IMAGE_FORMAT_SWIZZLE_G;
    desc.format.z = ZE_IMAGE_FORMAT_SWIZZLE_B;
    desc.format.w = ZE_IMAGE_FORMAT_SWIZZLE_A;
    desc.width = 11;
    desc.height = 13;
    desc.depth = 17;

    WhiteBox<ImageCoreFamily<FamilyType::gfxCoreFamily>> imageCore;
    ze_result_t ret = imageCore.initialize(device, &desc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    auto surfaceState = &imageCore.getSurfaceState();

    ASSERT_EQ(surfaceState->getSurfaceType(), RENDER_SURFACE_STATE::SURFACE_TYPE_SURFTYPE_3D);
    ASSERT_EQ(surfaceState->getSurfaceFormat(), RENDER_SURFACE_STATE::SURFACE_FORMAT_R8G8B8A8_UINT);
    ASSERT_EQ(surfaceState->getWidth(), 11u);
    ASSERT_EQ(surfaceState->getHeight(), 13u);
    ASSERT_EQ(surfaceState->getDepth(), 17u);
    ASSERT_EQ(surfaceState->getShaderChannelSelectRed(),
              RENDER_SURFACE_STATE::SHADER_CHANNEL_SELECT_RED);
    ASSERT_EQ(surfaceState->getShaderChannelSelectGreen(),
              RENDER_SURFACE_STATE::SHADER_CHANNEL_SELECT_GREEN);
    ASSERT_EQ(surfaceState->getShaderChannelSelectBlue(),
              RENDER_SURFACE_STATE::SHADER_CHANNEL_SELECT_BLUE);
    ASSERT_EQ(surfaceState->getShaderChannelSelectAlpha(),
              RENDER_SURFACE_STATE::SHADER_CHANNEL_SELECT_ALPHA);
}

HWTEST2_F(ImageCreate, WhenImageIsCreatedThenDescSwizzlesMatchSurface, IsAtMostDg2) {
    using RENDER_SURFACE_STATE = typename FamilyType::RENDER_SURFACE_STATE;

    ze_image_desc_t desc = {};

    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.type = ZE_IMAGE_TYPE_3D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
    desc.width = 11;
    desc.height = 13;
    desc.depth = 17;

    desc.format.x = ZE_IMAGE_FORMAT_SWIZZLE_A;
    desc.format.y = ZE_IMAGE_FORMAT_SWIZZLE_0;
    desc.format.z = ZE_IMAGE_FORMAT_SWIZZLE_1;
    desc.format.w = ZE_IMAGE_FORMAT_SWIZZLE_X;

    WhiteBox<ImageCoreFamily<FamilyType::gfxCoreFamily>> imageCore;
    ze_result_t ret = imageCore.initialize(device, &desc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    auto surfaceState = &imageCore.getSurfaceState();

    ASSERT_EQ(surfaceState->getShaderChannelSelectRed(),
              RENDER_SURFACE_STATE::SHADER_CHANNEL_SELECT_ALPHA);
    ASSERT_EQ(surfaceState->getShaderChannelSelectGreen(),
              RENDER_SURFACE_STATE::SHADER_CHANNEL_SELECT_ZERO);
    ASSERT_EQ(surfaceState->getShaderChannelSelectBlue(),
              RENDER_SURFACE_STATE::SHADER_CHANNEL_SELECT_ONE);
    ASSERT_EQ(surfaceState->getShaderChannelSelectAlpha(),
              RENDER_SURFACE_STATE::SHADER_CHANNEL_SELECT_ZERO);
}

HWTEST2_F(ImageCreate, WhenImageIsCreatedThenDescMatchesSurfaceFormats, IsAtMostDg2) {
    using RENDER_SURFACE_STATE = typename FamilyType::RENDER_SURFACE_STATE;
    using SURFACE_FORMAT = typename RENDER_SURFACE_STATE::SURFACE_FORMAT;

    ze_image_desc_t descOdd = {};
    descOdd.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    descOdd.type = ZE_IMAGE_TYPE_3D;
    descOdd.width = 11;
    descOdd.height = 13;
    descOdd.depth = 17;

    // Some media formats require even dimensions due to subsampling.
    ze_image_desc_t descEven = {};
    descEven.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    descEven.type = ZE_IMAGE_TYPE_2D;
    descEven.width = 12;
    descEven.height = 16;
    descEven.depth = 1;

    struct FormatInfo {
        size_t elemBitSize;
        ze_image_format_layout_t formatLayout;
        ze_image_format_type_t formatType;
        SURFACE_FORMAT ssFormat;
        bool requireEven;
    };
    struct FormatInfo testFormats[] = {
        {sizeof(uint8_t) * 8, ZE_IMAGE_FORMAT_LAYOUT_8, ZE_IMAGE_FORMAT_TYPE_UINT,
         RENDER_SURFACE_STATE::SURFACE_FORMAT_R8_UINT, false},
        {sizeof(uint32_t) * 4 * 8, ZE_IMAGE_FORMAT_LAYOUT_32_32_32_32, ZE_IMAGE_FORMAT_TYPE_UINT,
         RENDER_SURFACE_STATE::SURFACE_FORMAT_R32G32B32A32_UINT, false},
        {sizeof(uint8_t) * 4 * 8, ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8, ZE_IMAGE_FORMAT_TYPE_UNORM,
         RENDER_SURFACE_STATE::SURFACE_FORMAT_R8G8B8A8_UNORM, false},
        {sizeof(int16_t) * 8, ZE_IMAGE_FORMAT_LAYOUT_16, ZE_IMAGE_FORMAT_TYPE_SNORM,
         RENDER_SURFACE_STATE::SURFACE_FORMAT_R16_SNORM, false},
        {sizeof(float) * 4 * 8, ZE_IMAGE_FORMAT_LAYOUT_32_32_32_32, ZE_IMAGE_FORMAT_TYPE_FLOAT,
         RENDER_SURFACE_STATE::SURFACE_FORMAT_R32G32B32A32_FLOAT, false},
        {sizeof(uint32_t) * 8, ZE_IMAGE_FORMAT_LAYOUT_10_10_10_2, ZE_IMAGE_FORMAT_TYPE_UINT,
         RENDER_SURFACE_STATE::SURFACE_FORMAT_R10G10B10A2_UINT, false}};
    size_t numFormats = sizeof(testFormats) / sizeof(struct FormatInfo);

    for (size_t i = 0; i < numFormats; i++) {
        for (int j = 0; j < 2; j++) {
            bool odd = (j == 0);

            if (odd && testFormats[i].requireEven) {
                continue;
            }

            ze_image_desc_t *desc = odd ? &descOdd : &descEven;

            desc->format.layout = testFormats[i].formatLayout;
            desc->format.type = testFormats[i].formatType;

            WhiteBox<ImageCoreFamily<FamilyType::gfxCoreFamily>> imageCore;
            ze_result_t ret = imageCore.initialize(device, desc);
            ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

            auto surfaceState = &imageCore.getSurfaceState();

            ASSERT_EQ(surfaceState->getSurfaceFormat(), testFormats[i].ssFormat);
        }
    }
}

HWTEST2_F(ImageCreate, WhenCopyingToSshThenSurfacePropertiesAreRetained, IsAtMostDg2) {
    using RENDER_SURFACE_STATE = typename FamilyType::RENDER_SURFACE_STATE;
    uint8_t mockSSH[sizeof(RENDER_SURFACE_STATE) * 4] = {0};

    ze_image_desc_t desc = {};

    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.type = ZE_IMAGE_TYPE_2D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
    desc.format.x = desc.format.y = desc.format.z = desc.format.w = ZE_IMAGE_FORMAT_SWIZZLE_R;
    desc.width = 11;
    desc.height = 13;
    desc.depth = 1;

    ImageCoreFamily<FamilyType::gfxCoreFamily> imageA;
    ze_result_t ret = imageA.initialize(device, &desc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_32_32;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
    desc.format.x = desc.format.y = desc.format.z = desc.format.w = ZE_IMAGE_FORMAT_SWIZZLE_R;
    desc.width = 10;
    desc.height = 10;

    ImageCoreFamily<FamilyType::gfxCoreFamily> imageB;
    ret = imageB.initialize(device, &desc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    imageA.copySurfaceStateToSSH(mockSSH, 0, NEO::BindlessImageSlot::image, false, 0u);
    imageB.copySurfaceStateToSSH(mockSSH, sizeof(RENDER_SURFACE_STATE), NEO::BindlessImageSlot::image, false, 0u);

    auto surfaceStateA = reinterpret_cast<RENDER_SURFACE_STATE *>(mockSSH);
    ASSERT_EQ(surfaceStateA->getSurfaceType(), RENDER_SURFACE_STATE::SURFACE_TYPE_SURFTYPE_2D);
    ASSERT_EQ(surfaceStateA->getSurfaceFormat(),
              RENDER_SURFACE_STATE::SURFACE_FORMAT_R8G8B8A8_UINT);
    ASSERT_EQ(surfaceStateA->getWidth(), 11u);
    ASSERT_EQ(surfaceStateA->getHeight(), 13u);

    auto surfaceStateB =
        reinterpret_cast<RENDER_SURFACE_STATE *>(ptrOffset(mockSSH, sizeof(RENDER_SURFACE_STATE)));
    ASSERT_EQ(surfaceStateB->getSurfaceType(), RENDER_SURFACE_STATE::SURFACE_TYPE_SURFTYPE_2D);
    ASSERT_EQ(surfaceStateB->getSurfaceFormat(), RENDER_SURFACE_STATE::SURFACE_FORMAT_R32G32_UINT);
    ASSERT_EQ(surfaceStateB->getWidth(), 10u);
    ASSERT_EQ(surfaceStateB->getHeight(), 10u);
}

HWTEST_F(ImageCreate, WhenImageViewCreateExpThenSuccessIsReturned) {
    const size_t width = 32;
    const size_t height = 32;
    const size_t depth = 1;

    ze_image_desc_t srcImgDesc = {ZE_STRUCTURE_TYPE_IMAGE_DESC,
                                  nullptr,
                                  (ZE_IMAGE_FLAG_KERNEL_WRITE | ZE_IMAGE_FLAG_BIAS_UNCACHED),
                                  ZE_IMAGE_TYPE_2D,
                                  {ZE_IMAGE_FORMAT_LAYOUT_NV12, ZE_IMAGE_FORMAT_TYPE_UINT,
                                   ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G,
                                   ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_A},
                                  width,
                                  height,
                                  depth,
                                  0,
                                  0};

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &srcImgDesc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    ze_image_view_planar_exp_desc_t planeYdesc = {};
    planeYdesc.stype = ZE_STRUCTURE_TYPE_IMAGE_VIEW_PLANAR_EXP_DESC;
    planeYdesc.planeIndex = 0u; // Y plane

    ze_image_desc_t imageViewDescPlaneY = {ZE_STRUCTURE_TYPE_IMAGE_DESC,
                                           &planeYdesc,
                                           (ZE_IMAGE_FLAG_KERNEL_WRITE | ZE_IMAGE_FLAG_BIAS_UNCACHED),
                                           ZE_IMAGE_TYPE_2D,
                                           {ZE_IMAGE_FORMAT_LAYOUT_8, ZE_IMAGE_FORMAT_TYPE_UINT,
                                            ZE_IMAGE_FORMAT_SWIZZLE_A, ZE_IMAGE_FORMAT_SWIZZLE_B,
                                            ZE_IMAGE_FORMAT_SWIZZLE_G, ZE_IMAGE_FORMAT_SWIZZLE_R},
                                           width,
                                           height,
                                           depth,
                                           0,
                                           0};
    ze_image_handle_t planeY;

    ret = imageHW->createView(device, &imageViewDescPlaneY, &planeY);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    auto nv12Allocation = imageHW->getAllocation();

    auto planeYAllocation = Image::fromHandle(planeY)->getAllocation();

    EXPECT_EQ(nv12Allocation->getGpuBaseAddress(), planeYAllocation->getGpuBaseAddress());

    zeImageDestroy(planeY);
}

HWTEST_F(ImageCreate, WhenImageViewCreateExtThenSuccessIsReturned) {
    const size_t width = 32;
    const size_t height = 32;
    const size_t depth = 1;

    ze_image_desc_t srcImgDesc = {ZE_STRUCTURE_TYPE_IMAGE_DESC,
                                  nullptr,
                                  (ZE_IMAGE_FLAG_KERNEL_WRITE | ZE_IMAGE_FLAG_BIAS_UNCACHED),
                                  ZE_IMAGE_TYPE_2D,
                                  {ZE_IMAGE_FORMAT_LAYOUT_NV12, ZE_IMAGE_FORMAT_TYPE_UINT,
                                   ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G,
                                   ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_A},
                                  width,
                                  height,
                                  depth,
                                  0,
                                  0};

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &srcImgDesc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    ze_image_view_planar_ext_desc_t planeYdesc = {};
    planeYdesc.stype = ZE_STRUCTURE_TYPE_IMAGE_VIEW_PLANAR_EXT_DESC;
    planeYdesc.planeIndex = 0u; // Y plane

    ze_image_desc_t imageViewDescPlaneY = {ZE_STRUCTURE_TYPE_IMAGE_DESC,
                                           &planeYdesc,
                                           (ZE_IMAGE_FLAG_KERNEL_WRITE | ZE_IMAGE_FLAG_BIAS_UNCACHED),
                                           ZE_IMAGE_TYPE_2D,
                                           {ZE_IMAGE_FORMAT_LAYOUT_8, ZE_IMAGE_FORMAT_TYPE_UINT,
                                            ZE_IMAGE_FORMAT_SWIZZLE_A, ZE_IMAGE_FORMAT_SWIZZLE_B,
                                            ZE_IMAGE_FORMAT_SWIZZLE_G, ZE_IMAGE_FORMAT_SWIZZLE_R},
                                           width,
                                           height,
                                           depth,
                                           0,
                                           0};
    ze_image_handle_t planeY;

    ret = imageHW->createView(device, &imageViewDescPlaneY, &planeY);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    auto nv12Allocation = imageHW->getAllocation();

    auto planeYAllocation = Image::fromHandle(planeY)->getAllocation();

    EXPECT_EQ(nv12Allocation->getGpuBaseAddress(), planeYAllocation->getGpuBaseAddress());

    zeImageDestroy(planeY);
}

HWTEST2_F(ImageCreate, GivenNonBindlessImageWhenGettingDeviceOffsetThenErrorIsReturned, ImageSupport) {
    const size_t width = 32;
    const size_t height = 32;
    const size_t depth = 1;

    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->bindlessHeapsHelper.reset(nullptr);

    ze_image_desc_t srcImgDesc = {ZE_STRUCTURE_TYPE_IMAGE_DESC,
                                  nullptr,
                                  ZE_IMAGE_FLAG_KERNEL_WRITE,
                                  ZE_IMAGE_TYPE_2D,
                                  {ZE_IMAGE_FORMAT_LAYOUT_NV12, ZE_IMAGE_FORMAT_TYPE_UINT,
                                   ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G,
                                   ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_A},
                                  width,
                                  height,
                                  depth,
                                  0,
                                  0};

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &srcImgDesc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);
    EXPECT_EQ(nullptr, imageHW->getBindlessSlot());

    uint64_t deviceOffset = 0;
    ret = imageHW->getDeviceOffset(&deviceOffset);
    ASSERT_EQ(ZE_RESULT_ERROR_NOT_AVAILABLE, ret);
}

HWTEST2_F(ImageCreate, GivenNoBindlessHelperAndBindlessImageFlagWhenCreatingImageThenErrorIsReturned, ImageSupport) {
    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[device->getNEODevice()->getRootDeviceIndex()]->bindlessHeapsHelper.reset();

    const size_t width = 32;
    const size_t height = 32;
    const size_t depth = 1;

    ze_image_bindless_exp_desc_t bindlessExtDesc = {};
    bindlessExtDesc.stype = ZE_STRUCTURE_TYPE_BINDLESS_IMAGE_EXP_DESC;
    bindlessExtDesc.pNext = nullptr;
    bindlessExtDesc.flags = ZE_IMAGE_BINDLESS_EXP_FLAG_BINDLESS;

    ze_image_desc_t srcImgDesc = {ZE_STRUCTURE_TYPE_IMAGE_DESC,
                                  &bindlessExtDesc,
                                  ZE_IMAGE_FLAG_KERNEL_WRITE,
                                  ZE_IMAGE_TYPE_2D,
                                  {ZE_IMAGE_FORMAT_LAYOUT_NV12, ZE_IMAGE_FORMAT_TYPE_UINT,
                                   ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G,
                                   ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_A},
                                  width,
                                  height,
                                  depth,
                                  0,
                                  0};

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &srcImgDesc);
    ASSERT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, ret);
}

HWTEST2_F(ImageCreate, GivenBindlessImageWhenGettingDeviceOffsetThenBindlessSlotIsReturned, ImageSupport) {
    const size_t width = 32;
    const size_t height = 32;
    const size_t depth = 1;

    auto bindlessHelper = new MockBindlesHeapsHelper(neoDevice,
                                                     neoDevice->getNumGenericSubDevices() > 1);
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->bindlessHeapsHelper.reset(bindlessHelper);

    ze_image_bindless_exp_desc_t bindlessExtDesc = {};
    bindlessExtDesc.stype = ZE_STRUCTURE_TYPE_BINDLESS_IMAGE_EXP_DESC;
    bindlessExtDesc.pNext = nullptr;
    bindlessExtDesc.flags = ZE_IMAGE_BINDLESS_EXP_FLAG_BINDLESS;

    ze_image_desc_t srcImgDesc = {ZE_STRUCTURE_TYPE_IMAGE_DESC,
                                  &bindlessExtDesc,
                                  ZE_IMAGE_FLAG_KERNEL_WRITE,
                                  ZE_IMAGE_TYPE_2D,
                                  {ZE_IMAGE_FORMAT_LAYOUT_NV12, ZE_IMAGE_FORMAT_TYPE_UINT,
                                   ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G,
                                   ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_A},
                                  width,
                                  height,
                                  depth,
                                  0,
                                  0};

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &srcImgDesc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    EXPECT_NE(nullptr, imageHW->getBindlessSlot());

    uint64_t deviceOffset = 0;

    ret = imageHW->getDeviceOffset(&deviceOffset);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    auto ssHeapInfo = imageHW->getBindlessSlot();
    ASSERT_NE(nullptr, ssHeapInfo);

    EXPECT_EQ(ssHeapInfo->surfaceStateOffset, deviceOffset);
}

HWTEST2_F(ImageCreate, GivenBindlessImageWhenBindlessSlotAllocationFailsThenImageInitializationFails, ImageSupport) {
    const size_t width = 32;
    const size_t height = 32;
    const size_t depth = 1;

    auto bindlessHelper = new MockBindlesHeapsHelper(neoDevice,
                                                     neoDevice->getNumGenericSubDevices() > 1);
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->bindlessHeapsHelper.reset(bindlessHelper);

    ze_image_bindless_exp_desc_t bindlessExtDesc = {};
    bindlessExtDesc.stype = ZE_STRUCTURE_TYPE_BINDLESS_IMAGE_EXP_DESC;
    bindlessExtDesc.pNext = nullptr;
    bindlessExtDesc.flags = ZE_IMAGE_BINDLESS_EXP_FLAG_BINDLESS;

    ze_image_desc_t srcImgDesc = {ZE_STRUCTURE_TYPE_IMAGE_DESC,
                                  &bindlessExtDesc,
                                  ZE_IMAGE_FLAG_KERNEL_WRITE,
                                  ZE_IMAGE_TYPE_2D,
                                  {ZE_IMAGE_FORMAT_LAYOUT_NV12, ZE_IMAGE_FORMAT_TYPE_UINT,
                                   ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G,
                                   ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_A},
                                  width,
                                  height,
                                  depth,
                                  0,
                                  0};

    bindlessHelper->failAllocateSS = true;
    auto globalSsh = bindlessHelper->getHeap(NEO::BindlessHeapsHelper::globalSsh);
    globalSsh->getSpace(globalSsh->getAvailableSpace());

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &srcImgDesc);
    ASSERT_EQ(ZE_RESULT_ERROR_OUT_OF_HOST_MEMORY, ret);
}

HWTEST2_P(ImageCreateUsmPool, GivenBindlessImageWhenImageCreatedWithInvalidPitchedPtrThenErrorIsReturned, ImageSupport) {
    const size_t width = 32;
    const size_t height = 32;
    const size_t depth = 1;

    auto bindlessHelper = new MockBindlesHeapsHelper(neoDevice,
                                                     neoDevice->getNumGenericSubDevices() > 1);
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->bindlessHeapsHelper.reset(bindlessHelper);

    ze_image_pitched_exp_desc_t pitchedDesc = {};
    pitchedDesc.stype = ZE_STRUCTURE_TYPE_PITCHED_IMAGE_EXP_DESC;
    pitchedDesc.ptr = reinterpret_cast<void *>(0x1234000); // invalid USM device pointer

    ze_image_bindless_exp_desc_t bindlessExtDesc = {};
    bindlessExtDesc.stype = ZE_STRUCTURE_TYPE_BINDLESS_IMAGE_EXP_DESC;
    bindlessExtDesc.pNext = &pitchedDesc;
    bindlessExtDesc.flags = ZE_IMAGE_BINDLESS_EXP_FLAG_BINDLESS;

    ze_image_desc_t srcImgDesc = {ZE_STRUCTURE_TYPE_IMAGE_DESC,
                                  &bindlessExtDesc,
                                  ZE_IMAGE_FLAG_KERNEL_WRITE,
                                  ZE_IMAGE_TYPE_2D,
                                  {ZE_IMAGE_FORMAT_LAYOUT_NV12, ZE_IMAGE_FORMAT_TYPE_UINT,
                                   ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G,
                                   ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_A},
                                  width,
                                  height,
                                  depth,
                                  0,
                                  0};
    {
        auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
        auto ret = imageHW->initialize(device, &srcImgDesc);
        EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, ret);
    }
    if (auto usmPool = neoDevice->getDeviceUsmMemAllocPoolFacade().getPool()) {
        pitchedDesc.ptr = reinterpret_cast<MockUsmMemAllocPool *>(usmPool)->pool; // not allocated ptr within USM pool
        auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
        auto ret = imageHW->initialize(device, &srcImgDesc);
        EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, ret);
    }
    if (auto usmPoolManager = neoDevice->getDeviceUsmMemAllocPoolFacade().getPoolManager()) {
        auto mockPoolManager = reinterpret_cast<MockUsmMemAllocPoolsManager *>(usmPoolManager);
        auto poolInfo = PoolInfo::getPoolInfos(device->getGfxCoreHelper())[0];
        auto mockUsmAllocPool = reinterpret_cast<MockUsmMemAllocPool *>(mockPoolManager->pools[poolInfo][0].get());
        pitchedDesc.ptr = mockUsmAllocPool->pool; // not allocated ptr within USM pool
        auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
        auto ret = imageHW->initialize(device, &srcImgDesc);
        EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, ret);
    }
}

HWTEST2_P(ImageCreateUsmPool, GivenBindlessImageWhenImageCreatedWithDeviceUSMPitchedPtrThenImageIsCreated, ImageSupport) {
    std::array<size_t, 2> pitchedPtrOffsets = {0u,
                                               sizeof(uint32_t)};
    for (const size_t pitchedPtrOffset : pitchedPtrOffsets) {
        const size_t width = 32;
        const size_t height = 32;
        const size_t depth = 1;

        auto bindlessHelper = new MockBindlesHeapsHelper(neoDevice,
                                                         neoDevice->getNumGenericSubDevices() > 1);
        neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->bindlessHeapsHelper.reset(bindlessHelper);

        const size_t size = 4096 + pitchedPtrOffset;
        void *ptr = nullptr;
        ze_device_mem_alloc_desc_t deviceDesc = {};
        auto ret = context->allocDeviceMem(device,
                                           &deviceDesc,
                                           size,
                                           0,
                                           &ptr);
        EXPECT_EQ(ZE_RESULT_SUCCESS, ret);
        ptr = ptrOffset(ptr, pitchedPtrOffset);

        auto allocData = device->getDriverHandle()->getSvmAllocsManager()->getSVMAlloc(ptr);
        const auto gpuAddress = allocData->gpuAllocations.getDefaultGraphicsAllocation()->getGpuAddress();
        const auto offset = ptrDiff(castToUint64(ptr), gpuAddress);

        ze_image_pitched_exp_desc_t pitchedDesc = {};
        pitchedDesc.stype = ZE_STRUCTURE_TYPE_PITCHED_IMAGE_EXP_DESC;
        pitchedDesc.ptr = ptr; // USM device pointer

        ze_image_bindless_exp_desc_t bindlessExtDesc = {};
        bindlessExtDesc.stype = ZE_STRUCTURE_TYPE_BINDLESS_IMAGE_EXP_DESC;
        bindlessExtDesc.pNext = &pitchedDesc;
        bindlessExtDesc.flags = ZE_IMAGE_BINDLESS_EXP_FLAG_BINDLESS;

        ze_image_desc_t srcImgDesc = {ZE_STRUCTURE_TYPE_IMAGE_DESC,
                                      &bindlessExtDesc,
                                      ZE_IMAGE_FLAG_KERNEL_WRITE,
                                      ZE_IMAGE_TYPE_2D,
                                      {ZE_IMAGE_FORMAT_LAYOUT_8, ZE_IMAGE_FORMAT_TYPE_UINT,
                                       ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G,
                                       ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_A},
                                      width,
                                      height,
                                      depth,
                                      0,
                                      0};
        auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
        ret = imageHW->initialize(device, &srcImgDesc);
        ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

        EXPECT_TRUE(imageHW->bindlessImage);
        EXPECT_TRUE(imageHW->imageFromBuffer);
        EXPECT_EQ(offset, imageHW->imgInfo.offset);

        size_t rowPitch = 0;
        imageHW->getPitchFor2dImage(device->toHandle(), width, height, 1, &rowPitch);
        EXPECT_EQ(rowPitch, imageHW->imgInfo.rowPitch);
        EXPECT_EQ(imageHW->imgInfo.slicePitch, imageHW->imgInfo.size);

        uint64_t deviceOffset = 0;
        ret = imageHW->getDeviceOffset(&deviceOffset);
        ASSERT_EQ(ZE_RESULT_SUCCESS, ret);
        auto ssHeapInfo = imageHW->getBindlessSlot();
        ASSERT_NE(nullptr, ssHeapInfo);
        EXPECT_EQ(ssHeapInfo->surfaceStateOffset, deviceOffset);

        // Allocation in image is equal to allocation from USM memory
        EXPECT_EQ(allocData->gpuAllocations.getGraphicsAllocation(device->getNEODevice()->getRootDeviceIndex()), imageHW->getAllocation());
        // Allocation should not have bindless offset allocated
        EXPECT_EQ(std::numeric_limits<uint64_t>::max(), imageHW->getAllocation()->getBindlessOffset());

        imageHW.reset(nullptr);

        ret = context->freeMem(ptr);
        EXPECT_EQ(ZE_RESULT_SUCCESS, ret);
    }
}

HWTEST2_F(ImageCreate, GivenBindlessImageWhenImageViewCreatedWithDeviceUMSPitchedPtrThenErrorIsReturned, ImageSupport) {
    const size_t width = 32;
    const size_t height = 32;
    const size_t depth = 1;

    auto bindlessHelper = new MockBindlesHeapsHelper(neoDevice,
                                                     neoDevice->getNumGenericSubDevices() > 1);
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->bindlessHeapsHelper.reset(bindlessHelper);

    const size_t size = 4096;
    void *ptr = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    auto ret = context->allocDeviceMem(device,
                                       &deviceDesc,
                                       size,
                                       0,
                                       &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, ret);

    ze_image_bindless_exp_desc_t bindlessExtDesc = {};
    bindlessExtDesc.stype = ZE_STRUCTURE_TYPE_BINDLESS_IMAGE_EXP_DESC;
    bindlessExtDesc.pNext = nullptr;
    bindlessExtDesc.flags = ZE_IMAGE_BINDLESS_EXP_FLAG_BINDLESS;

    ze_image_desc_t srcImgDesc = {ZE_STRUCTURE_TYPE_IMAGE_DESC, &bindlessExtDesc, ZE_IMAGE_FLAG_KERNEL_WRITE, ZE_IMAGE_TYPE_2D, {ZE_IMAGE_FORMAT_LAYOUT_8, ZE_IMAGE_FORMAT_TYPE_UINT, ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G, ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_A}, width, height, depth, 0, 0};

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    ret = imageHW->initialize(device, &srcImgDesc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    EXPECT_TRUE(imageHW->bindlessImage);

    ze_image_pitched_exp_desc_t pitchedDesc = {};
    pitchedDesc.stype = ZE_STRUCTURE_TYPE_PITCHED_IMAGE_EXP_DESC;
    pitchedDesc.ptr = ptr; // USM device pointer

    ze_image_desc_t imgViewDesc = {ZE_STRUCTURE_TYPE_IMAGE_DESC, &pitchedDesc, ZE_IMAGE_FLAG_KERNEL_WRITE, ZE_IMAGE_TYPE_2D, {ZE_IMAGE_FORMAT_LAYOUT_8, ZE_IMAGE_FORMAT_TYPE_UINT, ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G, ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_A}, width, height, depth, 0, 0};

    ze_image_handle_t imageView = {};
    ret = imageHW->createView(device, &imgViewDesc, &imageView);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, ret);

    ret = context->freeMem(ptr);
}

HWTEST2_P(ImageCreateUsmPool, GivenBindlessImageWhenImageViewCreatedWithTheSameFormatThenImageViewHasCorrectImgInfo, ImageSupport) {
    const size_t width = 32;
    const size_t height = 32;
    const size_t depth = 1;

    auto bindlessHelper = new MockBindlesHeapsHelper(neoDevice,
                                                     neoDevice->getNumGenericSubDevices() > 1);
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->bindlessHeapsHelper.reset(bindlessHelper);

    const size_t size = 4096;
    void *ptr = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    auto ret = context->allocDeviceMem(device,
                                       &deviceDesc,
                                       size,
                                       0,
                                       &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, ret);

    auto allocData = device->getDriverHandle()->getSvmAllocsManager()->getSVMAlloc(ptr);
    const auto gpuAddress = allocData->gpuAllocations.getDefaultGraphicsAllocation()->getGpuAddress();
    const auto offset = ptrDiff(castToUint64(ptr), gpuAddress);

    ze_image_pitched_exp_desc_t pitchedDesc = {};
    pitchedDesc.stype = ZE_STRUCTURE_TYPE_PITCHED_IMAGE_EXP_DESC;
    pitchedDesc.ptr = ptr; // USM device pointer

    ze_image_bindless_exp_desc_t bindlessExtDesc = {};
    bindlessExtDesc.stype = ZE_STRUCTURE_TYPE_BINDLESS_IMAGE_EXP_DESC;
    bindlessExtDesc.pNext = &pitchedDesc;
    bindlessExtDesc.flags = ZE_IMAGE_BINDLESS_EXP_FLAG_BINDLESS;

    ze_image_desc_t srcImgDesc = {ZE_STRUCTURE_TYPE_IMAGE_DESC, &bindlessExtDesc, ZE_IMAGE_FLAG_KERNEL_WRITE, ZE_IMAGE_TYPE_2D, {ZE_IMAGE_FORMAT_LAYOUT_8, ZE_IMAGE_FORMAT_TYPE_UINT, ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G, ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_A}, width, height, depth, 0, 0};

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    ret = imageHW->initialize(device, &srcImgDesc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    EXPECT_TRUE(imageHW->bindlessImage);

    ze_image_handle_t imageView = {};
    bindlessExtDesc.pNext = nullptr;
    ret = imageHW->createView(device, &srcImgDesc, &imageView);
    EXPECT_EQ(ZE_RESULT_SUCCESS, ret);

    auto imageViewObject = static_cast<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>> *>(Image::fromHandle(imageView));

    EXPECT_TRUE(imageViewObject->bindlessImage);
    EXPECT_TRUE(imageViewObject->imageFromBuffer);

    EXPECT_EQ(imageHW->imgInfo.slicePitch, imageViewObject->getImageInfo().slicePitch);
    EXPECT_NE(0u, imageViewObject->getImageInfo().slicePitch);
    EXPECT_EQ(imageHW->imgInfo.rowPitch, imageViewObject->getImageInfo().rowPitch);
    EXPECT_NE(0u, imageViewObject->getImageInfo().rowPitch);
    EXPECT_EQ(imageHW->imgInfo.offset, imageViewObject->getImageInfo().offset);
    EXPECT_EQ(offset, imageViewObject->getImageInfo().offset);
    EXPECT_EQ(imageHW->imgInfo.size, imageViewObject->getImageInfo().size);
    EXPECT_NE(0u, imageViewObject->getImageInfo().size);
    EXPECT_EQ(imageHW->imgInfo.linearStorage, imageViewObject->getImageInfo().linearStorage);
    EXPECT_TRUE(imageViewObject->getImageInfo().linearStorage);

    Image::fromHandle(imageView)->destroy();
    ret = context->freeMem(ptr);
}

HWTEST2_P(ImageCreateUsmPool, givenImageWithPitchedPtrWhenMakingItResidentAndEvictingThenPooledImageResidencyGoesThroughPool, ImageSupport) {
    const size_t width = 256;
    void *ptr = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocDeviceMem(device, &deviceDesc, width * sizeof(uint32_t), 0, &ptr));
    auto pool = reinterpret_cast<MockUsmMemAllocPool *>(neoDevice->getDeviceUsmMemAllocPoolFacade().getPoolContainingAlloc(ptr).pool);
    const bool isPooled = nullptr != pool;
    EXPECT_EQ(GetParam() > 0, isPooled);

    ze_image_pitched_exp_desc_t pitchedDesc = {};
    pitchedDesc.stype = ZE_STRUCTURE_TYPE_PITCHED_IMAGE_EXP_DESC;
    pitchedDesc.ptr = ptr;
    ze_image_desc_t srcImgDesc = {ZE_STRUCTURE_TYPE_IMAGE_DESC,
                                  &pitchedDesc,
                                  ZE_IMAGE_FLAG_KERNEL_WRITE,
                                  ZE_IMAGE_TYPE_BUFFER,
                                  {ZE_IMAGE_FORMAT_LAYOUT_32, ZE_IMAGE_FORMAT_TYPE_UINT,
                                   ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G,
                                   ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_A},
                                  width,
                                  1,
                                  1,
                                  0,
                                  0};
    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    ASSERT_EQ(ZE_RESULT_SUCCESS, imageHW->initialize(device, &srcImgDesc));

    auto mockMemoryOperations = new NEO::MockMemoryOperations();
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->memoryOperationsInterface.reset(mockMemoryOperations);

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->makeImageResident(device->toHandle(), imageHW->toHandle()));
    if (isPooled) {
        ASSERT_TRUE(pool->trackResidency);
        EXPECT_EQ(1u, pool->residencyCounts[neoDevice]);
    }

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->evictImage(device->toHandle(), imageHW->toHandle()));
    EXPECT_EQ(1, mockMemoryOperations->evictCalledCount);
    EXPECT_EQ(isPooled ? 1 : 0, mockMemoryOperations->releaseExplicitResidencyCalledCount);
    if (isPooled) {
        EXPECT_EQ(0u, pool->residencyCounts[neoDevice]);
    }

    imageHW.reset(nullptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(ptr));
}

INSTANTIATE_TEST_SUITE_P(UsmPoolDisabledEnabled, ImageCreateUsmPool, ::testing::Values(0, 2));

HWTEST2_F(ImageCreate, GivenBindlessImageWhenInitializedThenSurfaceStateCopiedToSSH, SupportsLegacyRenderSurfaceStateAndImageSupport) {
    const size_t width = 32;
    const size_t height = 32;
    const size_t depth = 1;

    auto bindlessHelper = new MockBindlesHeapsHelper(neoDevice,
                                                     neoDevice->getNumGenericSubDevices() > 1);
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->bindlessHeapsHelper.reset(bindlessHelper);

    ze_image_bindless_exp_desc_t bindlessExtDesc = {};
    bindlessExtDesc.stype = ZE_STRUCTURE_TYPE_BINDLESS_IMAGE_EXP_DESC;
    bindlessExtDesc.pNext = nullptr;
    bindlessExtDesc.flags = ZE_IMAGE_BINDLESS_EXP_FLAG_BINDLESS;

    ze_image_desc_t srcImgDesc = {ZE_STRUCTURE_TYPE_IMAGE_DESC,
                                  &bindlessExtDesc,
                                  ZE_IMAGE_FLAG_KERNEL_WRITE,
                                  ZE_IMAGE_TYPE_2D,
                                  {ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8, ZE_IMAGE_FORMAT_TYPE_UINT,
                                   ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G,
                                   ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_A},
                                  width,
                                  height,
                                  depth,
                                  0,
                                  0};

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &srcImgDesc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    auto ssHeapInfo = imageHW->getBindlessSlot();
    ASSERT_NE(nullptr, ssHeapInfo);

    using RENDER_SURFACE_STATE = typename FamilyType::RENDER_SURFACE_STATE;
    auto *surfaceState = static_cast<RENDER_SURFACE_STATE *>(ssHeapInfo->ssPtr);
    ASSERT_EQ(surfaceState->getSurfaceType(), RENDER_SURFACE_STATE::SURFACE_TYPE_SURFTYPE_2D);
    ASSERT_EQ(surfaceState->getSurfaceFormat(),
              RENDER_SURFACE_STATE::SURFACE_FORMAT_R8G8B8A8_UINT);
    ASSERT_EQ(surfaceState->getWidth(), width);
    ASSERT_EQ(surfaceState->getHeight(), height);
    ASSERT_EQ(surfaceState->getDepth(), depth);

    surfaceState = static_cast<RENDER_SURFACE_STATE *>(ptrOffset(ssHeapInfo->ssPtr, sizeof(RENDER_SURFACE_STATE) * NEO::BindlessImageSlot::implicitArgs));
    ASSERT_EQ(surfaceState->getSurfaceType(), RENDER_SURFACE_STATE::SURFACE_TYPE_SURFTYPE_BUFFER);

    ASSERT_EQ(imageHW->getImplicitArgsAllocation()->getGpuAddress(), surfaceState->getSurfaceBaseAddress());
}

HWTEST2_F(ImageCreate, GivenBindlessSampledImageWhenCreatedThenSampledImageFlagAndSamplerDescIsSet, ImageSupport) {
    const size_t width = 32;
    const size_t height = 32;
    const size_t depth = 1;

    auto bindlessHelper = new MockBindlesHeapsHelper(neoDevice,
                                                     neoDevice->getNumGenericSubDevices() > 1);
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->bindlessHeapsHelper.reset(bindlessHelper);

    ze_sampler_desc_t samplerDesc = {
        ZE_STRUCTURE_TYPE_SAMPLER_DESC,
        nullptr,
        ZE_SAMPLER_ADDRESS_MODE_CLAMP,
        ZE_SAMPLER_FILTER_MODE_LINEAR,
        false};

    ze_image_bindless_exp_desc_t bindlessExtDesc = {};
    bindlessExtDesc.stype = ZE_STRUCTURE_TYPE_BINDLESS_IMAGE_EXP_DESC;
    bindlessExtDesc.pNext = &samplerDesc;
    bindlessExtDesc.flags = ZE_IMAGE_BINDLESS_EXP_FLAG_BINDLESS | ZE_IMAGE_BINDLESS_EXP_FLAG_SAMPLED_IMAGE;

    ze_image_desc_t srcImgDesc = {ZE_STRUCTURE_TYPE_IMAGE_DESC,
                                  &bindlessExtDesc,
                                  ZE_IMAGE_FLAG_KERNEL_WRITE,
                                  ZE_IMAGE_TYPE_2D,
                                  {ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8, ZE_IMAGE_FORMAT_TYPE_UINT,
                                   ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G,
                                   ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_A},
                                  width,
                                  height,
                                  depth,
                                  0,
                                  0};

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &srcImgDesc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    EXPECT_TRUE(imageHW->bindlessImage);

    EXPECT_TRUE(imageHW->sampledImage);
    EXPECT_EQ(imageHW->samplerDesc.addressMode, samplerDesc.addressMode);
    EXPECT_EQ(imageHW->samplerDesc.filterMode, samplerDesc.filterMode);
    EXPECT_EQ(imageHW->samplerDesc.isNormalized, samplerDesc.isNormalized);
    EXPECT_EQ(nullptr, imageHW->samplerDesc.pNext);
}

HWTEST2_F(ImageCreate, GivenBindlessSampledImageWhenImageViewCreatedWithCorrectFlagsThenImageCreationIsSuccessful, ImageSupport) {
    const size_t width = 32;
    const size_t height = 32;
    const size_t depth = 1;

    auto bindlessHelper = new MockBindlesHeapsHelper(neoDevice,
                                                     neoDevice->getNumGenericSubDevices() > 1);
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->bindlessHeapsHelper.reset(bindlessHelper);

    ze_sampler_desc_t samplerDesc = {
        ZE_STRUCTURE_TYPE_SAMPLER_DESC,
        nullptr,
        ZE_SAMPLER_ADDRESS_MODE_CLAMP,
        ZE_SAMPLER_FILTER_MODE_LINEAR,
        false};

    ze_image_bindless_exp_desc_t bindlessExtDesc = {};
    bindlessExtDesc.stype = ZE_STRUCTURE_TYPE_BINDLESS_IMAGE_EXP_DESC;
    bindlessExtDesc.pNext = &samplerDesc;
    bindlessExtDesc.flags = ZE_IMAGE_BINDLESS_EXP_FLAG_BINDLESS | ZE_IMAGE_BINDLESS_EXP_FLAG_SAMPLED_IMAGE;

    ze_image_desc_t srcImgDesc = {ZE_STRUCTURE_TYPE_IMAGE_DESC,
                                  &bindlessExtDesc,
                                  ZE_IMAGE_FLAG_KERNEL_WRITE,
                                  ZE_IMAGE_TYPE_2D,
                                  {ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8, ZE_IMAGE_FORMAT_TYPE_UINT,
                                   ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G,
                                   ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_A},
                                  width,
                                  height,
                                  depth,
                                  0,
                                  0};

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &srcImgDesc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    EXPECT_TRUE(imageHW->bindlessImage);

    ze_image_handle_t imageView = {};
    bindlessExtDesc.flags = ZE_IMAGE_BINDLESS_EXP_FLAG_SAMPLED_IMAGE;
    bindlessExtDesc.pNext = nullptr;
    ret = imageHW->createView(device, &srcImgDesc, &imageView);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, ret);

    bindlessExtDesc.flags = ZE_IMAGE_BINDLESS_EXP_FLAG_BINDLESS | ZE_IMAGE_BINDLESS_EXP_FLAG_SAMPLED_IMAGE;
    bindlessExtDesc.pNext = nullptr;
    ret = imageHW->createView(device, &srcImgDesc, &imageView);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, ret);

    bindlessExtDesc.flags = ZE_IMAGE_BINDLESS_EXP_FLAG_BINDLESS | ZE_IMAGE_BINDLESS_EXP_FLAG_SAMPLED_IMAGE;
    bindlessExtDesc.pNext = &samplerDesc;
    ret = imageHW->createView(device, &srcImgDesc, &imageView);
    EXPECT_EQ(ZE_RESULT_SUCCESS, ret);

    auto imageViewObject = static_cast<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>> *>(Image::fromHandle(imageView));

    EXPECT_TRUE(imageViewObject->bindlessImage);
    EXPECT_TRUE(imageViewObject->sampledImage);

    EXPECT_EQ(ZE_SAMPLER_ADDRESS_MODE_CLAMP, imageViewObject->samplerDesc.addressMode);
    EXPECT_EQ(ZE_SAMPLER_FILTER_MODE_LINEAR, imageViewObject->samplerDesc.filterMode);

    EXPECT_EQ(imageHW->imgInfo.slicePitch, imageViewObject->getImageInfo().slicePitch);
    EXPECT_NE(0u, imageViewObject->getImageInfo().slicePitch);
    EXPECT_EQ(imageHW->imgInfo.rowPitch, imageViewObject->getImageInfo().rowPitch);
    EXPECT_NE(0u, imageViewObject->getImageInfo().rowPitch);
    EXPECT_EQ(imageHW->imgInfo.offset, imageViewObject->getImageInfo().offset);
    EXPECT_EQ(imageHW->imgInfo.size, imageViewObject->getImageInfo().size);
    EXPECT_NE(0u, imageViewObject->getImageInfo().size);
    EXPECT_EQ(imageHW->imgInfo.linearStorage, imageViewObject->getImageInfo().linearStorage);

    Image::fromHandle(imageView)->destroy();
}

HWTEST2_F(ImageCreate, GivenNoBindlessFlagWhenSampledImageCreatedThenErrorIsReturned, ImageSupport) {
    const size_t width = 32;
    const size_t height = 32;
    const size_t depth = 1;

    auto bindlessHelper = new MockBindlesHeapsHelper(neoDevice,
                                                     neoDevice->getNumGenericSubDevices() > 1);
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->bindlessHeapsHelper.reset(bindlessHelper);

    ze_sampler_desc_t samplerDesc = {
        ZE_STRUCTURE_TYPE_SAMPLER_DESC,
        nullptr,
        ZE_SAMPLER_ADDRESS_MODE_CLAMP,
        ZE_SAMPLER_FILTER_MODE_LINEAR,
        false};

    ze_image_bindless_exp_desc_t bindlessExtDesc = {};
    bindlessExtDesc.stype = ZE_STRUCTURE_TYPE_BINDLESS_IMAGE_EXP_DESC;
    bindlessExtDesc.pNext = &samplerDesc;
    bindlessExtDesc.flags = ZE_IMAGE_BINDLESS_EXP_FLAG_SAMPLED_IMAGE;

    ze_image_desc_t srcImgDesc = {ZE_STRUCTURE_TYPE_IMAGE_DESC,
                                  &bindlessExtDesc,
                                  ZE_IMAGE_FLAG_KERNEL_WRITE,
                                  ZE_IMAGE_TYPE_2D,
                                  {ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8, ZE_IMAGE_FORMAT_TYPE_UINT,
                                   ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G,
                                   ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_A},
                                  width,
                                  height,
                                  depth,
                                  0,
                                  0};

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &srcImgDesc);
    ASSERT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, ret);
}

HWTEST2_F(ImageCreate, GivenNoSamplerDescWhenSampledImageCreatedThenErrorIsReturned, ImageSupport) {
    const size_t width = 32;
    const size_t height = 32;
    const size_t depth = 1;

    auto bindlessHelper = new MockBindlesHeapsHelper(neoDevice,
                                                     neoDevice->getNumGenericSubDevices() > 1);
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->bindlessHeapsHelper.reset(bindlessHelper);

    ze_image_bindless_exp_desc_t bindlessExtDesc = {};
    bindlessExtDesc.stype = ZE_STRUCTURE_TYPE_BINDLESS_IMAGE_EXP_DESC;
    bindlessExtDesc.pNext = nullptr;
    bindlessExtDesc.flags = ZE_IMAGE_BINDLESS_EXP_FLAG_BINDLESS | ZE_IMAGE_BINDLESS_EXP_FLAG_SAMPLED_IMAGE;

    ze_image_desc_t srcImgDesc = {ZE_STRUCTURE_TYPE_IMAGE_DESC,
                                  &bindlessExtDesc,
                                  ZE_IMAGE_FLAG_KERNEL_WRITE,
                                  ZE_IMAGE_TYPE_2D,
                                  {ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8, ZE_IMAGE_FORMAT_TYPE_UINT,
                                   ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G,
                                   ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_A},
                                  width,
                                  height,
                                  depth,
                                  0,
                                  0};

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &srcImgDesc);
    ASSERT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, ret);
}

HWTEST2_F(ImageCreate, GivenBindlessSampledImageWhenInitializedThenSamplerStateCopiedToSSH, SupportsLegacyRenderSurfaceStateAndImageSupport) {
    const size_t width = 32;
    const size_t height = 32;
    const size_t depth = 1;

    auto bindlessHelper = new MockBindlesHeapsHelper(neoDevice,
                                                     neoDevice->getNumGenericSubDevices() > 1);
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->bindlessHeapsHelper.reset(bindlessHelper);

    ze_sampler_desc_t samplerDesc = {
        ZE_STRUCTURE_TYPE_SAMPLER_DESC,
        nullptr,
        ZE_SAMPLER_ADDRESS_MODE_CLAMP,
        ZE_SAMPLER_FILTER_MODE_LINEAR,
        false};

    ze_image_bindless_exp_desc_t bindlessExtDesc = {};
    bindlessExtDesc.stype = ZE_STRUCTURE_TYPE_BINDLESS_IMAGE_EXP_DESC;
    bindlessExtDesc.pNext = &samplerDesc;
    bindlessExtDesc.flags = ZE_IMAGE_BINDLESS_EXP_FLAG_BINDLESS | ZE_IMAGE_BINDLESS_EXP_FLAG_SAMPLED_IMAGE;

    ze_image_desc_t srcImgDesc = {ZE_STRUCTURE_TYPE_IMAGE_DESC,
                                  &bindlessExtDesc,
                                  ZE_IMAGE_FLAG_KERNEL_WRITE,
                                  ZE_IMAGE_TYPE_2D,
                                  {ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8, ZE_IMAGE_FORMAT_TYPE_UINT,
                                   ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G,
                                   ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_A},
                                  width,
                                  height,
                                  depth,
                                  0,
                                  0};

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &srcImgDesc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    auto ssHeapInfo = imageHW->getBindlessSlot();
    ASSERT_NE(nullptr, ssHeapInfo);

    using RENDER_SURFACE_STATE = typename FamilyType::RENDER_SURFACE_STATE;
    auto *surfaceState = static_cast<RENDER_SURFACE_STATE *>(ssHeapInfo->ssPtr);
    ASSERT_EQ(surfaceState->getSurfaceType(), RENDER_SURFACE_STATE::SURFACE_TYPE_SURFTYPE_2D);
    ASSERT_EQ(surfaceState->getSurfaceFormat(),
              RENDER_SURFACE_STATE::SURFACE_FORMAT_R8G8B8A8_UINT);
    ASSERT_EQ(surfaceState->getWidth(), width);
    ASSERT_EQ(surfaceState->getHeight(), height);
    ASSERT_EQ(surfaceState->getDepth(), depth);

    using SAMPLER_STATE = typename FamilyType::SAMPLER_STATE;
    auto *samplerState = static_cast<SAMPLER_STATE *>(ptrOffset(ssHeapInfo->ssPtr, sizeof(RENDER_SURFACE_STATE) * NEO::BindlessImageSlot::sampler));

    ASSERT_EQ(samplerState->getTcxAddressControlMode(), SAMPLER_STATE::TEXTURE_COORDINATE_MODE_CLAMP);
    ASSERT_EQ(samplerState->getTcyAddressControlMode(), SAMPLER_STATE::TEXTURE_COORDINATE_MODE_CLAMP);
    ASSERT_EQ(samplerState->getTczAddressControlMode(), SAMPLER_STATE::TEXTURE_COORDINATE_MODE_CLAMP);

    ASSERT_EQ(samplerState->getMinModeFilter(), SAMPLER_STATE::MIN_MODE_FILTER_LINEAR);
    ASSERT_EQ(samplerState->getMagModeFilter(), SAMPLER_STATE::MAG_MODE_FILTER_LINEAR);
}

HWTEST2_F(ImageCreate, GivenBindlessSampledImageWhenInitializedThenSamplerStateIndirectStatePointerPointsToDefaultBorderColor, SupportsLegacyRenderSurfaceStateAndImageSupport) {
    auto bindlessHelper = new MockBindlesHeapsHelper(neoDevice,
                                                     neoDevice->getNumGenericSubDevices() > 1);
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->bindlessHeapsHelper.reset(bindlessHelper);
    if (bindlessHelper->heaplessEnabled) {
        GTEST_SKIP();
    }
    EXPECT_EQ(nullptr, bindlessHelper->borderColorStates.load());

    ze_sampler_desc_t samplerDesc = {
        ZE_STRUCTURE_TYPE_SAMPLER_DESC,
        nullptr,
        ZE_SAMPLER_ADDRESS_MODE_CLAMP,
        ZE_SAMPLER_FILTER_MODE_NEAREST,
        false};

    ze_image_bindless_exp_desc_t bindlessExtDesc = {};
    bindlessExtDesc.stype = ZE_STRUCTURE_TYPE_BINDLESS_IMAGE_EXP_DESC;
    bindlessExtDesc.pNext = &samplerDesc;
    bindlessExtDesc.flags = ZE_IMAGE_BINDLESS_EXP_FLAG_BINDLESS | ZE_IMAGE_BINDLESS_EXP_FLAG_SAMPLED_IMAGE;

    ze_image_desc_t srcImgDesc = {ZE_STRUCTURE_TYPE_IMAGE_DESC,
                                  &bindlessExtDesc,
                                  ZE_IMAGE_FLAG_KERNEL_WRITE,
                                  ZE_IMAGE_TYPE_2D,
                                  {ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8, ZE_IMAGE_FORMAT_TYPE_UINT,
                                   ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G,
                                   ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_A},
                                  32,
                                  32,
                                  1,
                                  0,
                                  0};

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &srcImgDesc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    auto ssHeapInfo = imageHW->getBindlessSlot();
    ASSERT_NE(nullptr, ssHeapInfo);

    using RENDER_SURFACE_STATE = typename FamilyType::RENDER_SURFACE_STATE;
    using SAMPLER_STATE = typename FamilyType::SAMPLER_STATE;
    auto *samplerState = static_cast<SAMPLER_STATE *>(ptrOffset(ssHeapInfo->ssPtr, sizeof(RENDER_SURFACE_STATE) * NEO::BindlessImageSlot::sampler));

    EXPECT_NE(nullptr, bindlessHelper->borderColorStates.load());
    EXPECT_EQ(bindlessHelper->getDefaultBorderColorOffset(), NEO::EncodeStates<FamilyType>::getSamplerStateBorderColorOffset(samplerState));
}

HWTEST2_F(ImageCreate, GivenBindlessSampledImageViewAndBorderColorAllocationFailsWhenInitializedThenOutOfMemoryErrorIsReturnedAndLaterCallSucceeds, SupportsLegacyRenderSurfaceStateAndImageSupport) {
    auto mockMemManager = static_cast<MockMemoryManager *>(neoDevice->getMemoryManager());
    auto bindlessHelper = new MockBindlesHeapsHelper(neoDevice,
                                                     neoDevice->getNumGenericSubDevices() > 1);
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->bindlessHeapsHelper.reset(bindlessHelper);
    if (bindlessHelper->heaplessEnabled) {
        GTEST_SKIP();
    }

    ze_sampler_desc_t samplerDesc = {
        ZE_STRUCTURE_TYPE_SAMPLER_DESC,
        nullptr,
        ZE_SAMPLER_ADDRESS_MODE_CLAMP,
        ZE_SAMPLER_FILTER_MODE_NEAREST,
        false};

    ze_image_bindless_exp_desc_t bindlessExtDesc = {};
    bindlessExtDesc.stype = ZE_STRUCTURE_TYPE_BINDLESS_IMAGE_EXP_DESC;
    bindlessExtDesc.flags = ZE_IMAGE_BINDLESS_EXP_FLAG_BINDLESS;

    ze_image_desc_t srcImgDesc = {ZE_STRUCTURE_TYPE_IMAGE_DESC,
                                  &bindlessExtDesc,
                                  ZE_IMAGE_FLAG_KERNEL_WRITE,
                                  ZE_IMAGE_TYPE_2D,
                                  {ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8, ZE_IMAGE_FORMAT_TYPE_UINT,
                                   ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G,
                                   ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_A},
                                  32,
                                  32,
                                  1,
                                  0,
                                  0};

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &srcImgDesc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);
    EXPECT_EQ(nullptr, bindlessHelper->borderColorStates.load());

    bindlessExtDesc.flags = ZE_IMAGE_BINDLESS_EXP_FLAG_BINDLESS | ZE_IMAGE_BINDLESS_EXP_FLAG_SAMPLED_IMAGE;
    bindlessExtDesc.pNext = &samplerDesc;

    mockMemManager->failInDevicePool = true;
    mockMemManager->failAllocateSystemMemory = true;
    mockMemManager->failAllocate32Bit = true;

    ze_image_handle_t imageView = nullptr;
    ret = imageHW->createView(device, &srcImgDesc, &imageView);
    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_HOST_MEMORY, ret);
    EXPECT_EQ(nullptr, imageView);
    EXPECT_EQ(nullptr, bindlessHelper->borderColorStates.load());

    mockMemManager->failInDevicePool = false;
    mockMemManager->failAllocateSystemMemory = false;
    mockMemManager->failAllocate32Bit = false;

    ret = imageHW->createView(device, &srcImgDesc, &imageView);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);
    EXPECT_NE(nullptr, bindlessHelper->borderColorStates.load());
    Image::fromHandle(imageView)->destroy();
}

HWTEST2_F(ImageCreate, GivenBindlessSampledImageViewFromUnsampledImageWhenInitializedThenSamplerStateCopiedToSSH, SupportsLegacyRenderSurfaceStateAndImageSupport) {
    const size_t width = 32;
    const size_t height = 32;
    const size_t depth = 1;

    auto bindlessHelper = new MockBindlesHeapsHelper(neoDevice,
                                                     neoDevice->getNumGenericSubDevices() > 1);
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->bindlessHeapsHelper.reset(bindlessHelper);

    ze_sampler_desc_t samplerDesc = {
        ZE_STRUCTURE_TYPE_SAMPLER_DESC,
        nullptr,
        ZE_SAMPLER_ADDRESS_MODE_CLAMP,
        ZE_SAMPLER_FILTER_MODE_LINEAR,
        false};

    ze_image_bindless_exp_desc_t bindlessExtDesc = {};
    bindlessExtDesc.stype = ZE_STRUCTURE_TYPE_BINDLESS_IMAGE_EXP_DESC;
    bindlessExtDesc.pNext = nullptr;
    bindlessExtDesc.flags = ZE_IMAGE_BINDLESS_EXP_FLAG_BINDLESS;

    ze_image_desc_t srcImgDesc = {ZE_STRUCTURE_TYPE_IMAGE_DESC,
                                  &bindlessExtDesc,
                                  ZE_IMAGE_FLAG_KERNEL_WRITE,
                                  ZE_IMAGE_TYPE_2D,
                                  {ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8, ZE_IMAGE_FORMAT_TYPE_UINT,
                                   ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G,
                                   ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_A},
                                  width,
                                  height,
                                  depth,
                                  0,
                                  0};

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &srcImgDesc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    EXPECT_TRUE(imageHW->bindlessImage);
    EXPECT_FALSE(imageHW->sampledImage);

    ze_image_handle_t imageView = {};
    bindlessExtDesc.flags = ZE_IMAGE_BINDLESS_EXP_FLAG_BINDLESS | ZE_IMAGE_BINDLESS_EXP_FLAG_SAMPLED_IMAGE;
    bindlessExtDesc.pNext = &samplerDesc;
    ret = imageHW->createView(device, &srcImgDesc, &imageView);
    EXPECT_EQ(ZE_RESULT_SUCCESS, ret);

    auto imageViewObject = static_cast<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>> *>(Image::fromHandle(imageView));

    EXPECT_TRUE(imageViewObject->bindlessImage);
    EXPECT_TRUE(imageViewObject->sampledImage);

    EXPECT_EQ(ZE_SAMPLER_ADDRESS_MODE_CLAMP, imageViewObject->samplerDesc.addressMode);
    EXPECT_EQ(ZE_SAMPLER_FILTER_MODE_LINEAR, imageViewObject->samplerDesc.filterMode);

    EXPECT_EQ(imageHW->imgInfo.slicePitch, imageViewObject->getImageInfo().slicePitch);
    EXPECT_NE(0u, imageViewObject->getImageInfo().slicePitch);
    EXPECT_EQ(imageHW->imgInfo.rowPitch, imageViewObject->getImageInfo().rowPitch);
    EXPECT_NE(0u, imageViewObject->getImageInfo().rowPitch);
    EXPECT_EQ(imageHW->imgInfo.offset, imageViewObject->getImageInfo().offset);
    EXPECT_EQ(imageHW->imgInfo.size, imageViewObject->getImageInfo().size);
    EXPECT_NE(0u, imageViewObject->getImageInfo().size);
    EXPECT_EQ(imageHW->imgInfo.linearStorage, imageViewObject->getImageInfo().linearStorage);

    auto ssHeapInfo = imageViewObject->getBindlessSlot();
    ASSERT_NE(nullptr, ssHeapInfo);
    EXPECT_NE(imageHW->getBindlessSlot(), ssHeapInfo);

    using RENDER_SURFACE_STATE = typename FamilyType::RENDER_SURFACE_STATE;
    auto *surfaceState = static_cast<RENDER_SURFACE_STATE *>(ssHeapInfo->ssPtr);
    ASSERT_EQ(surfaceState->getSurfaceType(), RENDER_SURFACE_STATE::SURFACE_TYPE_SURFTYPE_2D);
    ASSERT_EQ(surfaceState->getSurfaceFormat(), RENDER_SURFACE_STATE::SURFACE_FORMAT_R8G8B8A8_UINT);
    ASSERT_EQ(surfaceState->getWidth(), width);
    ASSERT_EQ(surfaceState->getHeight(), height);
    ASSERT_EQ(surfaceState->getDepth(), depth);

    using SAMPLER_STATE = typename FamilyType::SAMPLER_STATE;
    auto *samplerState = static_cast<SAMPLER_STATE *>(ptrOffset(ssHeapInfo->ssPtr, sizeof(RENDER_SURFACE_STATE) * NEO::BindlessImageSlot::sampler));

    ASSERT_EQ(samplerState->getTcxAddressControlMode(), SAMPLER_STATE::TEXTURE_COORDINATE_MODE_CLAMP);
    ASSERT_EQ(samplerState->getTcyAddressControlMode(), SAMPLER_STATE::TEXTURE_COORDINATE_MODE_CLAMP);
    ASSERT_EQ(samplerState->getTczAddressControlMode(), SAMPLER_STATE::TEXTURE_COORDINATE_MODE_CLAMP);

    ASSERT_EQ(samplerState->getMinModeFilter(), SAMPLER_STATE::MIN_MODE_FILTER_LINEAR);
    ASSERT_EQ(samplerState->getMagModeFilter(), SAMPLER_STATE::MAG_MODE_FILTER_LINEAR);

    Image::fromHandle(imageView)->destroy();
}

HWTEST2_F(ImageCreate, given2DImageFormatWithPixelSizeOf3BytesWhenRowPitchIsQueriedThenCorrectRowPitchIsReturned, ImageSupport) {
    ze_image_desc_t desc = {};

    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.type = ZE_IMAGE_TYPE_2D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8_8_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_UNORM;
    desc.width = 12;
    desc.height = 12;
    desc.depth = 1;

    desc.format.x = ZE_IMAGE_FORMAT_SWIZZLE_R;
    desc.format.y = ZE_IMAGE_FORMAT_SWIZZLE_G;
    desc.format.z = ZE_IMAGE_FORMAT_SWIZZLE_B;
    desc.format.w = ZE_IMAGE_FORMAT_SWIZZLE_X;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &desc);
    EXPECT_EQ(ZE_RESULT_SUCCESS, ret);

    size_t rowPitch = 0;
    uint32_t pixelSizeInBytes = 3;
    imageHW->getPitchFor2dImage(device->toHandle(), desc.width, desc.height, pixelSizeInBytes, &rowPitch);
    EXPECT_EQ(rowPitch, imageHW->imgInfo.rowPitch);
}

HWTEST2_F(ImageCreate, given2DImageFormatWithPixelSizeOf6BytesWhenRowPitchIsQueriedThenCorrectRowPitchIsReturned, ImageSupport) {
    ze_image_desc_t desc = {};

    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.type = ZE_IMAGE_TYPE_2D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_16_16_16;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_FLOAT;
    desc.width = 12;
    desc.height = 12;
    desc.depth = 1;

    desc.format.x = ZE_IMAGE_FORMAT_SWIZZLE_R;
    desc.format.y = ZE_IMAGE_FORMAT_SWIZZLE_G;
    desc.format.z = ZE_IMAGE_FORMAT_SWIZZLE_B;
    desc.format.w = ZE_IMAGE_FORMAT_SWIZZLE_X;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &desc);
    EXPECT_EQ(ZE_RESULT_SUCCESS, ret);

    size_t rowPitch = 0;
    uint32_t pixelSizeInBytes = 6;
    imageHW->getPitchFor2dImage(device->toHandle(), desc.width, desc.height, pixelSizeInBytes, &rowPitch);
    EXPECT_EQ(rowPitch, imageHW->imgInfo.rowPitch);
}

HWTEST_F(ImageCreate, givenValidImageDescriptionFor3ChannelWhenImageCreateThenImageIsCreatedCorrectly) {
    ze_image_desc_t zeDesc = {};
    zeDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    zeDesc.arraylevels = 1u;
    zeDesc.depth = 1u;
    zeDesc.height = 1u;
    zeDesc.width = 100u;
    zeDesc.miplevels = 1u;
    zeDesc.type = ZE_IMAGE_TYPE_2DARRAY;
    zeDesc.flags = ZE_IMAGE_FLAG_BIAS_UNCACHED;

    zeDesc.format = {ZE_IMAGE_FORMAT_LAYOUT_8_8_8,
                     ZE_IMAGE_FORMAT_TYPE_UNORM,
                     ZE_IMAGE_FORMAT_SWIZZLE_R,
                     ZE_IMAGE_FORMAT_SWIZZLE_G,
                     ZE_IMAGE_FORMAT_SWIZZLE_B,
                     ZE_IMAGE_FORMAT_SWIZZLE_1};

    Image *imagePtr;
    auto result = Image::create(device, &zeDesc, &imagePtr);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
    std::unique_ptr<L0::Image> image(imagePtr);

    ASSERT_NE(image, nullptr);
}

HWTEST_F(ImageCreate, givenValidImageDescriptionFor3Channel16BitFloatWhenImageCreateThenImageIsCreatedCorrectly) {
    ze_image_desc_t zeDesc = {};
    zeDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    zeDesc.arraylevels = 1u;
    zeDesc.depth = 1u;
    zeDesc.height = 1u;
    zeDesc.width = 100u;
    zeDesc.miplevels = 1u;
    zeDesc.type = ZE_IMAGE_TYPE_2DARRAY;
    zeDesc.flags = ZE_IMAGE_FLAG_BIAS_UNCACHED;

    zeDesc.format = {ZE_IMAGE_FORMAT_LAYOUT_16_16_16,
                     ZE_IMAGE_FORMAT_TYPE_FLOAT,
                     ZE_IMAGE_FORMAT_SWIZZLE_R,
                     ZE_IMAGE_FORMAT_SWIZZLE_G,
                     ZE_IMAGE_FORMAT_SWIZZLE_B,
                     ZE_IMAGE_FORMAT_SWIZZLE_1};

    Image *imagePtr;
    auto result = Image::create(device, &zeDesc, &imagePtr);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
    std::unique_ptr<L0::Image> image(imagePtr);

    ASSERT_NE(image, nullptr);
}

HWTEST_F(ImageCreateExternalMemoryTest, givenNTHandleWhenCreatingInteropImageThenSuccessIsReturned) {
    ze_external_memory_import_win32_handle_t importNTHandle = {};
    importNTHandle.handle = &imageHandle;
    importNTHandle.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_OPAQUE_WIN32;
    importNTHandle.stype = ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMPORT_WIN32;
    desc.pNext = &importNTHandle;

    delete driverHandle->svmAllocsManager;
    driverHandle->setMemoryManager(execEnv->memoryManager.get());
    driverHandle->svmAllocsManager = new NEO::SVMAllocsManager(execEnv->memoryManager.get());

    Image *imagePtr;
    auto result = Image::create(device, &desc, &imagePtr);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
    std::unique_ptr<L0::Image> image(imagePtr);

    ASSERT_NE(image, nullptr);
}

HWTEST_F(ImageCreate, givenFDWhenCreatingImageWith3Channel8bitUintThenSuccessIsReturned) {
    ze_image_desc_t desc = {};

    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.type = ZE_IMAGE_TYPE_3D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8_8_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
    desc.width = 11;
    desc.height = 13;
    desc.depth = 17;

    desc.format.x = ZE_IMAGE_FORMAT_SWIZZLE_R;
    desc.format.y = ZE_IMAGE_FORMAT_SWIZZLE_G;
    desc.format.z = ZE_IMAGE_FORMAT_SWIZZLE_B;
    desc.format.w = ZE_IMAGE_FORMAT_SWIZZLE_1;

    ze_external_memory_import_fd_t importFd = {};
    importFd.fd = 1;
    importFd.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_DMA_BUF;
    importFd.stype = ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMPORT_FD;
    desc.pNext = &importFd;

    Image *imagePtr;
    auto result = Image::create(device, &desc, &imagePtr);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
    std::unique_ptr<L0::Image> image(imagePtr);

    ASSERT_NE(image, nullptr);
}

HWTEST_F(ImageCreateExternalMemoryTest, givenNtHandleWhenCreatingImageWith3Channel8bitUintThenNotSupportedIsReturned) {
    ze_image_desc_t desc = {};

    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.type = ZE_IMAGE_TYPE_3D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8_8_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
    desc.width = 11;
    desc.height = 13;
    desc.depth = 17;

    desc.format.x = ZE_IMAGE_FORMAT_SWIZZLE_R;
    desc.format.y = ZE_IMAGE_FORMAT_SWIZZLE_G;
    desc.format.z = ZE_IMAGE_FORMAT_SWIZZLE_B;
    desc.format.w = ZE_IMAGE_FORMAT_SWIZZLE_1;

    ze_external_memory_import_win32_handle_t importNTHandle = {};
    importNTHandle.handle = &imageHandle;
    importNTHandle.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_OPAQUE_WIN32;
    importNTHandle.stype = ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMPORT_WIN32;
    desc.pNext = &importNTHandle;

    Image *imagePtr = nullptr;
    auto result = Image::create(device, &desc, &imagePtr);
    EXPECT_EQ(result, ZE_RESULT_ERROR_UNSUPPORTED_FEATURE);
    std::unique_ptr<L0::Image> image(imagePtr);
    EXPECT_EQ(image, nullptr);
}

HWTEST_F(ImageCreate, givenFDWhenCreatingImageWith3Channel16bitUintThenSuccessIsReturned) {
    ze_image_desc_t desc = {};

    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.type = ZE_IMAGE_TYPE_3D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_16_16_16;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
    desc.width = 11;
    desc.height = 13;
    desc.depth = 17;

    desc.format.x = ZE_IMAGE_FORMAT_SWIZZLE_R;
    desc.format.y = ZE_IMAGE_FORMAT_SWIZZLE_G;
    desc.format.z = ZE_IMAGE_FORMAT_SWIZZLE_B;
    desc.format.w = ZE_IMAGE_FORMAT_SWIZZLE_1;

    ze_external_memory_import_fd_t importFd = {};
    importFd.fd = 1;
    importFd.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_DMA_BUF;
    importFd.stype = ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMPORT_FD;
    desc.pNext = &importFd;

    Image *imagePtr;
    auto result = Image::create(device, &desc, &imagePtr);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
    std::unique_ptr<L0::Image> image(imagePtr);

    ASSERT_NE(image, nullptr);
}

HWTEST_F(ImageCreate, givenValidImageDescriptionFor3Channel32BitFloatWhenImageCreateThenUnsupportedIsReturned) {
    ze_image_desc_t zeDesc = {};
    zeDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    zeDesc.arraylevels = 1u;
    zeDesc.depth = 1u;
    zeDesc.height = 1u;
    zeDesc.width = 100u;
    zeDesc.miplevels = 1u;
    zeDesc.type = ZE_IMAGE_TYPE_2DARRAY;
    zeDesc.flags = ZE_IMAGE_FLAG_BIAS_UNCACHED;

    zeDesc.format = {ZE_IMAGE_FORMAT_LAYOUT_32_32_32,
                     ZE_IMAGE_FORMAT_TYPE_FLOAT,
                     ZE_IMAGE_FORMAT_SWIZZLE_R,
                     ZE_IMAGE_FORMAT_SWIZZLE_G,
                     ZE_IMAGE_FORMAT_SWIZZLE_B,
                     ZE_IMAGE_FORMAT_SWIZZLE_1};

    Image *imagePtr;
    auto result = Image::create(device, &zeDesc, &imagePtr);
    EXPECT_EQ(result, ZE_RESULT_ERROR_UNSUPPORTED_FEATURE);
    std::unique_ptr<L0::Image> image(imagePtr);

    EXPECT_EQ(image, nullptr);
}

HWTEST_F(ImageView, given3ChannelImageWhenCreateImageViewWithNtHandleIsCalledThenNotSupportedIsReturned) {
    const size_t width = 32;
    const size_t height = 32;
    const size_t depth = 1;

    ze_image_desc_t srcImgDesc = {ZE_STRUCTURE_TYPE_IMAGE_DESC,
                                  nullptr,
                                  (ZE_IMAGE_FLAG_KERNEL_WRITE | ZE_IMAGE_FLAG_BIAS_UNCACHED),
                                  ZE_IMAGE_TYPE_2D,
                                  {ZE_IMAGE_FORMAT_LAYOUT_8_8_8, ZE_IMAGE_FORMAT_TYPE_UNORM,
                                   ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G,
                                   ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_1},
                                  width,
                                  height,
                                  depth,
                                  0,
                                  0};

    Image *imagePtr;
    auto result = Image::create(device, &srcImgDesc, &imagePtr);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
    ze_image_handle_t imgHandle = imagePtr->toHandle();

    uint64_t ntHandle = 0x1;
    ze_external_memory_import_win32_handle_t importNTHandle = {};
    importNTHandle.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_OPAQUE_WIN32;
    importNTHandle.stype = ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMPORT_WIN32;
    importNTHandle.handle = &ntHandle;
    srcImgDesc.pNext = &importNTHandle;

    ze_image_handle_t viewHandle;
    auto ret = L0::Image::fromHandle(imgHandle)->createView(device, &srcImgDesc, &viewHandle);
    ASSERT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, ret);

    zeImageDestroy(imgHandle);
}

HWTEST_F(ImageCreate, givenImageWhenAllocateImplicitArgsOnDemandCalledMultipleTimesThenAllocationIsCreatedOnlyOnce) {
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->bindlessHeapsHelper.reset();
    ze_image_desc_t desc = {};
    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.type = ZE_IMAGE_TYPE_3D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
    desc.width = 11;
    desc.height = 13;
    desc.depth = 17;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &desc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);
    EXPECT_EQ(nullptr, imageHW->getImplicitArgsAllocation());

    ret = imageHW->allocateImplicitArgsOnDemand();
    EXPECT_EQ(ZE_RESULT_SUCCESS, ret);
    auto firstAllocation = imageHW->getImplicitArgsAllocation();
    EXPECT_NE(nullptr, firstAllocation);

    ret = imageHW->allocateImplicitArgsOnDemand();
    EXPECT_EQ(ZE_RESULT_SUCCESS, ret);
    EXPECT_EQ(firstAllocation, imageHW->getImplicitArgsAllocation());
}

HWTEST_F(ImageCreate, givenImageWhenEncodeImplicitArgsSurfaceStateCalledThenSurfaceStateIsProperlyInitialized) {

    ze_image_desc_t desc = {};
    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.type = ZE_IMAGE_TYPE_3D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
    desc.width = 11;
    desc.height = 13;
    desc.depth = 17;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &desc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    ret = imageHW->allocateImplicitArgsOnDemand();
    EXPECT_EQ(ZE_RESULT_SUCCESS, ret);
    EXPECT_NE(nullptr, imageHW->getImplicitArgsAllocation());

    imageHW->encodeImplicitArgsSurfaceState();

    auto &implicitArgsSS = imageHW->getImplicitArgsSurfaceState();
    EXPECT_NE(0u, implicitArgsSS.getRawData(0));
    uint64_t gpuAddress = imageHW->getImplicitArgsAllocation()->getGpuAddress();
    EXPECT_NE(0u, gpuAddress);
}

HWTEST2_F(ImageCreate, givenBindlessModeAndBindlessHeapsHelperWhenImageInitializedThenImplicitArgsAllocatedAndSurfaceStateCopied, SupportsLegacyRenderSurfaceState) {

    DebugManagerStateRestore restore;
    NEO::debugManager.flags.UseBindlessMode.set(1);

    auto bindlessHelper = new MockBindlesHeapsHelper(neoDevice,
                                                     neoDevice->getNumGenericSubDevices() > 1);
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->bindlessHeapsHelper.reset(bindlessHelper);

    ze_image_desc_t desc = {};
    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.type = ZE_IMAGE_TYPE_3D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
    desc.width = 11;
    desc.height = 13;
    desc.depth = 17;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &desc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    auto implicitArgsAlloc = imageHW->getImplicitArgsAllocation();
    EXPECT_NE(nullptr, implicitArgsAlloc);

    auto &implicitArgsSS = imageHW->getImplicitArgsSurfaceState();
    auto baseAddr = implicitArgsSS.getSurfaceBaseAddress();
    EXPECT_EQ(baseAddr, implicitArgsAlloc->getGpuAddress());
}
HWTEST2_F(ImageCreate, givenNonBindlessImageAndBindlessHeapsHelperPresentWhenImageInitializedThenImplicitArgsAllocatedOnDemandInInitialize, SupportsLegacyRenderSurfaceState) {

    auto bindlessHelper = new MockBindlesHeapsHelper(neoDevice,
                                                     neoDevice->getNumGenericSubDevices() > 1);
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->bindlessHeapsHelper.reset(bindlessHelper);

    ze_image_desc_t desc = {};
    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.type = ZE_IMAGE_TYPE_3D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
    desc.width = 11;
    desc.height = 13;
    desc.depth = 17;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &desc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    auto implicitArgsAlloc = imageHW->getImplicitArgsAllocation();
    EXPECT_NE(nullptr, implicitArgsAlloc);

    auto &implicitArgsSS = imageHW->getImplicitArgsSurfaceState();
    auto baseAddr = implicitArgsSS.getSurfaceBaseAddress();
    EXPECT_EQ(baseAddr, implicitArgsAlloc->getGpuAddress());
}

uint64_t getImplicitArgsSurfaceStateBaseAddress(L0::Device *device, void *implicitArgsSurfaceState) {
    return device->getGfxCoreHelper().getRenderSurfaceStateBaseAddress(implicitArgsSurfaceState, device->getNEODevice()->getRootDeviceEnvironment());
}

HWTEST_F(ImageCreate, givenImageWhenAllocateImplicitArgsOnDemandCalledThenImplicitArgsAreStoredInTagFromDeviceAllocator) {
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->bindlessHeapsHelper.reset();
    ze_image_desc_t desc = {};
    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.type = ZE_IMAGE_TYPE_3D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
    desc.width = 11;
    desc.height = 13;
    desc.depth = 17;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &desc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);
    EXPECT_EQ(nullptr, imageHW->implicitArgsTag);

    ret = imageHW->allocateImplicitArgsOnDemand();
    EXPECT_EQ(ZE_RESULT_SUCCESS, ret);
    ASSERT_NE(nullptr, imageHW->implicitArgsTag);

    auto tagAllocation = imageHW->implicitArgsTag->getBaseGraphicsAllocation()->getGraphicsAllocation(device->getRootDeviceIndex());
    EXPECT_EQ(tagAllocation, imageHW->getImplicitArgsAllocation());
    EXPECT_EQ(NEO::AllocationType::gpuTimestampDeviceBuffer, tagAllocation->getAllocationType());

    auto imgImplicitArgs = static_cast<ImageImplicitArgs *>(imageHW->implicitArgsTag->getCpuBase());
    EXPECT_EQ(ImageImplicitArgs::getSize(), imgImplicitArgs->structSize);
    EXPECT_EQ(desc.width, imgImplicitArgs->imageWidth);
    EXPECT_EQ(desc.height, imgImplicitArgs->imageHeight);
    EXPECT_EQ(desc.depth, imgImplicitArgs->imageDepth);

    EXPECT_EQ(imageHW->implicitArgsTag->getGpuAddress(), getImplicitArgsSurfaceStateBaseAddress(device, &imageHW->getImplicitArgsSurfaceState()));
}

TEST(ImageImplicitArgsNodeTypeTest, givenImageImplicitArgsNodeTypeThenItDescribesCacheLineSizedNodesInCpuAccessibleDeviceAllocation) {
    EXPECT_EQ(NEO::TagNodeType::imageImplicitArgs, NEO::ImageImplicitArgsNodeType::getTagNodeType());
    EXPECT_EQ(NEO::AllocationType::gpuTimestampDeviceBuffer, NEO::ImageImplicitArgsNodeType::getAllocationType());
    EXPECT_TRUE(NEO::GraphicsAllocation::isCpuAccessRequired(NEO::ImageImplicitArgsNodeType::getAllocationType()));
    EXPECT_EQ(MemoryConstants::cacheLineSize, NEO::ImageImplicitArgsNodeType::getSinglePacketSize());
    EXPECT_GE(NEO::ImageImplicitArgsNodeType::getSinglePacketSize(), static_cast<size_t>(ImageImplicitArgs::getSize()));
}

HWTEST_F(ImageCreate, givenImageWithImplicitArgsTagWhenImageInitializedThenTagPoolIsPlacedInLocalMemoryWhenSupported) {
    auto bindlessHelper = new MockBindlesHeapsHelper(neoDevice,
                                                     neoDevice->getNumGenericSubDevices() > 1);
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->bindlessHeapsHelper.reset(bindlessHelper);

    ze_image_desc_t desc = {};
    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.type = ZE_IMAGE_TYPE_2D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_32;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_FLOAT;
    desc.width = 73;
    desc.height = 49;
    desc.depth = 1;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    ASSERT_EQ(ZE_RESULT_SUCCESS, imageHW->initialize(device, &desc));
    ASSERT_NE(nullptr, imageHW->implicitArgsTag);

    auto tagAllocation = imageHW->getImplicitArgsAllocation();
    ASSERT_NE(nullptr, tagAllocation);
    EXPECT_EQ(NEO::AllocationType::gpuTimestampDeviceBuffer, tagAllocation->getAllocationType());
    EXPECT_EQ(neoDevice->getMemoryManager()->isLocalMemorySupported(neoDevice->getRootDeviceIndex()), tagAllocation->isAllocatedInLocalMemoryPool());
    EXPECT_NE(nullptr, tagAllocation->getUnderlyingBuffer());
    EXPECT_EQ(ptrOffset(tagAllocation->getUnderlyingBuffer(), imageHW->implicitArgsTag->getGpuAddress() - tagAllocation->getGpuAddress()), imageHW->implicitArgsTag->getCpuBase());
}

HWTEST_F(ImageCreate, givenBindlessHeapsHelperWhenMultipleImagesCreatedThenImplicitArgsShareOneAllocationWithSeparateTags) {
    auto bindlessHelper = new MockBindlesHeapsHelper(neoDevice,
                                                     neoDevice->getNumGenericSubDevices() > 1);
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->bindlessHeapsHelper.reset(bindlessHelper);

    ze_image_desc_t desc = {};
    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.type = ZE_IMAGE_TYPE_2D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_32;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_FLOAT;
    desc.width = 73;
    desc.height = 49;
    desc.depth = 1;

    auto imageHW1 = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    ASSERT_EQ(ZE_RESULT_SUCCESS, imageHW1->initialize(device, &desc));

    desc.width = 146;
    desc.height = 97;
    auto imageHW2 = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    ASSERT_EQ(ZE_RESULT_SUCCESS, imageHW2->initialize(device, &desc));

    ASSERT_NE(nullptr, imageHW1->implicitArgsTag);
    ASSERT_NE(nullptr, imageHW2->implicitArgsTag);
    EXPECT_NE(imageHW1->implicitArgsTag, imageHW2->implicitArgsTag);
    EXPECT_EQ(imageHW1->getImplicitArgsAllocation(), imageHW2->getImplicitArgsAllocation());
    EXPECT_NE(imageHW1->implicitArgsTag->getGpuAddress(), imageHW2->implicitArgsTag->getGpuAddress());

    EXPECT_EQ(imageHW1->implicitArgsTag->getGpuAddress(), getImplicitArgsSurfaceStateBaseAddress(device, &imageHW1->getImplicitArgsSurfaceState()));
    EXPECT_EQ(imageHW2->implicitArgsTag->getGpuAddress(), getImplicitArgsSurfaceStateBaseAddress(device, &imageHW2->getImplicitArgsSurfaceState()));

    EXPECT_EQ(73u, static_cast<ImageImplicitArgs *>(imageHW1->implicitArgsTag->getCpuBase())->imageWidth);
    EXPECT_EQ(146u, static_cast<ImageImplicitArgs *>(imageHW2->implicitArgsTag->getCpuBase())->imageWidth);
}

HWTEST_F(ImageCreate, givenBindlessHeapsHelperWhenImageIsDestroyedThenItsImplicitArgsTagIsReusedByNextImage) {
    auto bindlessHelper = new MockBindlesHeapsHelper(neoDevice,
                                                     neoDevice->getNumGenericSubDevices() > 1);
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->bindlessHeapsHelper.reset(bindlessHelper);

    ze_image_desc_t desc = {};
    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.type = ZE_IMAGE_TYPE_2D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_32;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_FLOAT;
    desc.width = 73;
    desc.height = 49;
    desc.depth = 1;

    auto imageHW1 = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    ASSERT_EQ(ZE_RESULT_SUCCESS, imageHW1->initialize(device, &desc));
    ASSERT_NE(nullptr, imageHW1->implicitArgsTag);
    auto firstTag = imageHW1->implicitArgsTag;
    auto firstAllocation = imageHW1->getImplicitArgsAllocation();
    imageHW1.reset();

    desc.width = 146;
    desc.height = 97;
    auto imageHW2 = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    ASSERT_EQ(ZE_RESULT_SUCCESS, imageHW2->initialize(device, &desc));

    EXPECT_EQ(firstTag, imageHW2->implicitArgsTag);
    EXPECT_EQ(firstAllocation, imageHW2->getImplicitArgsAllocation());
    EXPECT_EQ(146u, static_cast<ImageImplicitArgs *>(imageHW2->implicitArgsTag->getCpuBase())->imageWidth);
    EXPECT_EQ(97u, static_cast<ImageImplicitArgs *>(imageHW2->implicitArgsTag->getCpuBase())->imageHeight);
}

HWTEST_F(ImageCreate, givenBindlessImageWhenImageInitializedThenImplicitArgsAreStoredInTagFromDeviceAllocator) {
    auto bindlessHelper = new MockBindlesHeapsHelper(neoDevice,
                                                     neoDevice->getNumGenericSubDevices() > 1);
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->bindlessHeapsHelper.reset(bindlessHelper);

    ze_image_bindless_exp_desc_t bindlessExtDesc = {};
    bindlessExtDesc.stype = ZE_STRUCTURE_TYPE_BINDLESS_IMAGE_EXP_DESC;
    bindlessExtDesc.flags = ZE_IMAGE_BINDLESS_EXP_FLAG_BINDLESS;

    ze_image_desc_t desc = {};
    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.pNext = &bindlessExtDesc;
    desc.type = ZE_IMAGE_TYPE_2D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_32;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_FLOAT;
    desc.width = 73;
    desc.height = 49;
    desc.depth = 1;

    auto imageHW1 = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    ASSERT_EQ(ZE_RESULT_SUCCESS, imageHW1->initialize(device, &desc));
    auto imageHW2 = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    ASSERT_EQ(ZE_RESULT_SUCCESS, imageHW2->initialize(device, &desc));

    ASSERT_NE(nullptr, imageHW1->implicitArgsTag);
    ASSERT_NE(nullptr, imageHW2->implicitArgsTag);
    EXPECT_EQ(imageHW1->getImplicitArgsAllocation(), imageHW2->getImplicitArgsAllocation());
    EXPECT_EQ(NEO::AllocationType::gpuTimestampDeviceBuffer, imageHW1->getImplicitArgsAllocation()->getAllocationType());

    EXPECT_EQ(imageHW2->implicitArgsTag->getGpuAddress(), getImplicitArgsSurfaceStateBaseAddress(device, &imageHW2->getImplicitArgsSurfaceState()));
    EXPECT_EQ(73u, static_cast<ImageImplicitArgs *>(imageHW2->implicitArgsTag->getCpuBase())->imageWidth);
    EXPECT_EQ(49u, static_cast<ImageImplicitArgs *>(imageHW2->implicitArgsTag->getCpuBase())->imageHeight);
}

HWTEST_F(ImageCreateWithFailMemoryManagerMock, givenImageWhenAllocateImplicitArgsOnDemandFailsThenOutOfHostMemoryIsReturned) {
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->bindlessHeapsHelper.reset();
    ze_image_desc_t desc = {};
    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.type = ZE_IMAGE_TYPE_3D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
    desc.width = 11;
    desc.height = 13;
    desc.depth = 17;

    delete driverHandle->svmAllocsManager;
    driverHandle->setMemoryManager(execEnv->memoryManager.get());
    driverHandle->svmAllocsManager = new NEO::SVMAllocsManager(execEnv->memoryManager.get());

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &desc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);
    EXPECT_EQ(nullptr, imageHW->getImplicitArgsAllocation());

    static_cast<FailMemoryManagerMock *>(execEnv->memoryManager.get())->fail = true;

    ret = imageHW->allocateImplicitArgsOnDemand();
    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_HOST_MEMORY, ret);
    EXPECT_EQ(nullptr, imageHW->getImplicitArgsAllocation());
    EXPECT_EQ(nullptr, imageHW->implicitArgsTag);
}

HWTEST2_F(ImageCreate, givenMipmappedImageWhenAllocatingBindlessSlotWithMipmapThenEachLevelGetsSeededSlotWithItsOwnLod, SupportsLegacyRenderSurfaceStateAndImageSupport) {
    using RENDER_SURFACE_STATE = typename FamilyType::RENDER_SURFACE_STATE;

    auto bindlessHelper = new MockBindlesHeapsHelper(neoDevice, neoDevice->getNumGenericSubDevices() > 1);
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->bindlessHeapsHelper.reset(bindlessHelper);

    ze_image_bindless_exp_desc_t bindlessExtDesc = {};
    bindlessExtDesc.stype = ZE_STRUCTURE_TYPE_BINDLESS_IMAGE_EXP_DESC;
    bindlessExtDesc.flags = ZE_IMAGE_BINDLESS_EXP_FLAG_BINDLESS;

    ze_image_desc_t desc = {};
    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.pNext = &bindlessExtDesc;
    desc.arraylevels = 1u;
    desc.depth = 1u;
    desc.height = 135u;
    desc.width = 28u;
    desc.miplevels = 4u;
    desc.type = ZE_IMAGE_TYPE_2D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_SINT;
    desc.format.x = ZE_IMAGE_FORMAT_SWIZZLE_R;
    desc.format.y = ZE_IMAGE_FORMAT_SWIZZLE_0;
    desc.format.z = ZE_IMAGE_FORMAT_SWIZZLE_0;
    desc.format.w = ZE_IMAGE_FORMAT_SWIZZLE_1;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    ASSERT_EQ(ZE_RESULT_SUCCESS, imageHW->initialize(device, &desc));

    ASSERT_NE(nullptr, imageHW->getBindlessSlot());
    EXPECT_EQ(imageHW->getBindlessSlot(), imageHW->getBindlessSlotWithMipmap(0u));

    const auto baseSlotOffset = imageHW->getBindlessSlot()->surfaceStateOffset;
    const auto surfaceStateSize = device->getGfxCoreHelper().getRenderSurfaceStateSize(neoDevice->getRootDeviceEnvironment());
    const auto samplerSlotOffset = surfaceStateSize * NEO::BindlessImageSlot::sampler;

    for (uint32_t mipLevel = 1u; mipLevel < desc.miplevels; mipLevel++) {
        ASSERT_EQ(ZE_RESULT_SUCCESS, imageHW->allocateBindlessSlotWithMipmap(mipLevel));

        auto baseSlot = imageHW->getBindlessSlot();
        auto mipLevelSlot = imageHW->getBindlessSlotWithMipmap(mipLevel);
        ASSERT_NE(nullptr, mipLevelSlot);
        EXPECT_EQ(baseSlotOffset, baseSlot->surfaceStateOffset);
        EXPECT_NE(baseSlotOffset, mipLevelSlot->surfaceStateOffset);

        auto redescribedState = reinterpret_cast<RENDER_SURFACE_STATE *>(ptrOffset(mipLevelSlot->ssPtr, surfaceStateSize * NEO::BindlessImageSlot::redescribedImage));
        EXPECT_EQ(mipLevel, redescribedState->getSurfaceMinLOD());

        auto imageState = reinterpret_cast<RENDER_SURFACE_STATE *>(mipLevelSlot->ssPtr);
        EXPECT_EQ(mipLevel, imageState->getSurfaceMinLOD());

        // slots which do not depend on the mip level are seeded from mip level 0
        EXPECT_EQ(0, memcmp(ptrOffset(mipLevelSlot->ssPtr, samplerSlotOffset),
                            ptrOffset(baseSlot->ssPtr, samplerSlotOffset), surfaceStateSize));

        // mip level 0 keeps its own state
        auto baseRedescribedState = reinterpret_cast<RENDER_SURFACE_STATE *>(ptrOffset(baseSlot->ssPtr, surfaceStateSize * NEO::BindlessImageSlot::redescribedImage));
        EXPECT_EQ(0u, baseRedescribedState->getSurfaceMinLOD());
    }

    // allocating the same level again reuses the slot
    auto mipLevel1Slot = imageHW->getBindlessSlotWithMipmap(1u);
    ASSERT_EQ(ZE_RESULT_SUCCESS, imageHW->allocateBindlessSlotWithMipmap(1u));
    EXPECT_EQ(mipLevel1Slot, imageHW->getBindlessSlotWithMipmap(1u));

    // out of range levels are clamped to the last one
    EXPECT_EQ(imageHW->getBindlessSlotWithMipmap(desc.miplevels - 1u), imageHW->getBindlessSlotWithMipmap(desc.miplevels + 100u));
}

HWTEST2_F(ImageCreate, givenImageWhenAllocatingBindlessSlotAgainThenPreviouslyReturnedSlotStaysValid, ImageSupport) {
    auto bindlessHelper = new MockBindlesHeapsHelper(neoDevice, neoDevice->getNumGenericSubDevices() > 1);
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->bindlessHeapsHelper.reset(bindlessHelper);

    ze_image_bindless_exp_desc_t bindlessExtDesc = {};
    bindlessExtDesc.stype = ZE_STRUCTURE_TYPE_BINDLESS_IMAGE_EXP_DESC;
    bindlessExtDesc.flags = ZE_IMAGE_BINDLESS_EXP_FLAG_BINDLESS;

    ze_image_desc_t desc = {};
    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.pNext = &bindlessExtDesc;
    desc.arraylevels = 1u;
    desc.depth = 1u;
    desc.height = 135u;
    desc.width = 28u;
    desc.miplevels = 4u;
    desc.type = ZE_IMAGE_TYPE_2D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_SINT;
    desc.format.x = ZE_IMAGE_FORMAT_SWIZZLE_R;
    desc.format.y = ZE_IMAGE_FORMAT_SWIZZLE_0;
    desc.format.z = ZE_IMAGE_FORMAT_SWIZZLE_0;
    desc.format.w = ZE_IMAGE_FORMAT_SWIZZLE_1;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    ASSERT_EQ(ZE_RESULT_SUCCESS, imageHW->initialize(device, &desc));

    auto baseSlot = imageHW->getBindlessSlot();
    ASSERT_NE(nullptr, baseSlot);
    const auto baseSlotOffset = baseSlot->surfaceStateOffset;

    ASSERT_EQ(ZE_RESULT_SUCCESS, imageHW->allocateBindlessSlot());
    EXPECT_EQ(baseSlot, imageHW->getBindlessSlot());

    ASSERT_EQ(ZE_RESULT_SUCCESS, imageHW->allocateBindlessSlotWithMipmap(2u));
    EXPECT_EQ(baseSlot, imageHW->getBindlessSlot());
    EXPECT_EQ(baseSlotOffset, baseSlot->surfaceStateOffset);
}

HWTEST2_F(ImageCreate, givenMipmappedImageWhenAllocatingBindlessSlotWithMipmapThenPackedSlotGetsItsOwnLod, SupportsLegacyRenderSurfaceStateAndImageSupport) {
    using RENDER_SURFACE_STATE = typename FamilyType::RENDER_SURFACE_STATE;

    auto bindlessHelper = new MockBindlesHeapsHelper(neoDevice, neoDevice->getNumGenericSubDevices() > 1);
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->bindlessHeapsHelper.reset(bindlessHelper);

    ze_image_bindless_exp_desc_t bindlessExtDesc = {};
    bindlessExtDesc.stype = ZE_STRUCTURE_TYPE_BINDLESS_IMAGE_EXP_DESC;
    bindlessExtDesc.flags = ZE_IMAGE_BINDLESS_EXP_FLAG_BINDLESS;

    ze_image_desc_t desc = {};
    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.pNext = &bindlessExtDesc;
    desc.arraylevels = 1u;
    desc.depth = 1u;
    desc.height = 135u;
    desc.width = 28u;
    desc.miplevels = 4u;
    desc.type = ZE_IMAGE_TYPE_2D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_SINT;
    desc.format.x = ZE_IMAGE_FORMAT_SWIZZLE_R;
    desc.format.y = ZE_IMAGE_FORMAT_SWIZZLE_0;
    desc.format.z = ZE_IMAGE_FORMAT_SWIZZLE_0;
    desc.format.w = ZE_IMAGE_FORMAT_SWIZZLE_1;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    ASSERT_EQ(ZE_RESULT_SUCCESS, imageHW->initialize(device, &desc));

    auto baseSlot = imageHW->getBindlessSlot();
    ASSERT_NE(nullptr, baseSlot);

    const auto surfaceStateSize = device->getGfxCoreHelper().getRenderSurfaceStateSize(neoDevice->getRootDeviceEnvironment());
    const auto packedSlotOffset = surfaceStateSize * NEO::BindlessImageSlot::packedImage;
    constexpr uint32_t mipLevel = 2u;

    ASSERT_EQ(ZE_RESULT_SUCCESS, imageHW->allocateBindlessSlotWithMipmap(mipLevel));

    auto mipLevelSlot = imageHW->getBindlessSlotWithMipmap(mipLevel);
    ASSERT_NE(nullptr, mipLevelSlot);
    EXPECT_NE(baseSlot->surfaceStateOffset, mipLevelSlot->surfaceStateOffset);

    auto packedState = reinterpret_cast<RENDER_SURFACE_STATE *>(ptrOffset(mipLevelSlot->ssPtr, packedSlotOffset));
    EXPECT_EQ(mipLevel, packedState->getSurfaceMinLOD());
    EXPECT_EQ(desc.miplevels - 1u, packedState->getMIPCountLOD());

    // mip level 0 keeps its own packed state
    auto basePackedState = reinterpret_cast<RENDER_SURFACE_STATE *>(ptrOffset(baseSlot->ssPtr, packedSlotOffset));
    EXPECT_EQ(0u, basePackedState->getSurfaceMinLOD());

    // out of range levels are clamped to the last one
    imageHW->copySurfaceStateToSSH(ptrOffset(mipLevelSlot->ssPtr, packedSlotOffset), 0u,
                                   NEO::BindlessImageSlot::packedImage, false, desc.miplevels + 100u);
    EXPECT_EQ(desc.miplevels - 1u, packedState->getSurfaceMinLOD());
}

HWTEST2_F(ImageCreate, givenNonMipmappedImageWhenAllocatingBindlessSlotWithMipmapThenBaseSlotIsUsed, ImageSupport) {
    auto bindlessHelper = new MockBindlesHeapsHelper(neoDevice, neoDevice->getNumGenericSubDevices() > 1);
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->bindlessHeapsHelper.reset(bindlessHelper);

    ze_image_bindless_exp_desc_t bindlessExtDesc = {};
    bindlessExtDesc.stype = ZE_STRUCTURE_TYPE_BINDLESS_IMAGE_EXP_DESC;
    bindlessExtDesc.flags = ZE_IMAGE_BINDLESS_EXP_FLAG_BINDLESS;

    ze_image_desc_t desc = {};
    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.pNext = &bindlessExtDesc;
    desc.arraylevels = 1u;
    desc.depth = 1u;
    desc.height = 32u;
    desc.width = 32u;
    desc.type = ZE_IMAGE_TYPE_2D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_SINT;
    desc.format.x = ZE_IMAGE_FORMAT_SWIZZLE_R;
    desc.format.y = ZE_IMAGE_FORMAT_SWIZZLE_0;
    desc.format.z = ZE_IMAGE_FORMAT_SWIZZLE_0;
    desc.format.w = ZE_IMAGE_FORMAT_SWIZZLE_1;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    ASSERT_EQ(ZE_RESULT_SUCCESS, imageHW->initialize(device, &desc));

    ASSERT_NE(nullptr, imageHW->getBindlessSlot());
    const auto baseSlotOffset = imageHW->getBindlessSlot()->surfaceStateOffset;

    ASSERT_EQ(ZE_RESULT_SUCCESS, imageHW->allocateBindlessSlotWithMipmap(3u));
    EXPECT_EQ(imageHW->getBindlessSlot(), imageHW->getBindlessSlotWithMipmap(3u));
    EXPECT_EQ(baseSlotOffset, imageHW->getBindlessSlotWithMipmap(3u)->surfaceStateOffset);
}

HWTEST2_F(ImageCreate, givenMipmappedImageWhenGettingSlotForNotAllocatedMipLevelThenUnrecoverableIsTriggered, ImageSupport) {
    auto bindlessHelper = new MockBindlesHeapsHelper(neoDevice, neoDevice->getNumGenericSubDevices() > 1);
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->bindlessHeapsHelper.reset(bindlessHelper);

    ze_image_bindless_exp_desc_t bindlessExtDesc = {};
    bindlessExtDesc.stype = ZE_STRUCTURE_TYPE_BINDLESS_IMAGE_EXP_DESC;
    bindlessExtDesc.flags = ZE_IMAGE_BINDLESS_EXP_FLAG_BINDLESS;

    ze_image_desc_t desc = {};
    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.pNext = &bindlessExtDesc;
    desc.arraylevels = 1u;
    desc.depth = 1u;
    desc.height = 135u;
    desc.width = 28u;
    desc.miplevels = 4u;
    desc.type = ZE_IMAGE_TYPE_2D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_SINT;
    desc.format.x = ZE_IMAGE_FORMAT_SWIZZLE_R;
    desc.format.y = ZE_IMAGE_FORMAT_SWIZZLE_0;
    desc.format.z = ZE_IMAGE_FORMAT_SWIZZLE_0;
    desc.format.w = ZE_IMAGE_FORMAT_SWIZZLE_1;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    ASSERT_EQ(ZE_RESULT_SUCCESS, imageHW->initialize(device, &desc));

    auto baseSlot = imageHW->getBindlessSlot();
    ASSERT_NE(nullptr, baseSlot);

    EXPECT_ANY_THROW(imageHW->getBindlessSlotWithMipmap(2u));

    ASSERT_EQ(ZE_RESULT_SUCCESS, imageHW->allocateBindlessSlotWithMipmap(2u));
    EXPECT_NE(baseSlot, imageHW->getBindlessSlotWithMipmap(2u));

    EXPECT_ANY_THROW(imageHW->getBindlessSlotWithMipmap(1u));
}

HWTEST2_F(ImageCreate, givenMipmappedImageWhenMipLevelSlotAllocationFailsThenOutOfHostMemoryIsReturned, ImageSupport) {
    auto bindlessHelper = new MockBindlesHeapsHelper(neoDevice, neoDevice->getNumGenericSubDevices() > 1);
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->bindlessHeapsHelper.reset(bindlessHelper);

    ze_image_bindless_exp_desc_t bindlessExtDesc = {};
    bindlessExtDesc.stype = ZE_STRUCTURE_TYPE_BINDLESS_IMAGE_EXP_DESC;
    bindlessExtDesc.flags = ZE_IMAGE_BINDLESS_EXP_FLAG_BINDLESS;

    ze_image_desc_t desc = {};
    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.pNext = &bindlessExtDesc;
    desc.arraylevels = 1u;
    desc.depth = 1u;
    desc.height = 135u;
    desc.width = 28u;
    desc.miplevels = 4u;
    desc.type = ZE_IMAGE_TYPE_2D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_SINT;
    desc.format.x = ZE_IMAGE_FORMAT_SWIZZLE_R;
    desc.format.y = ZE_IMAGE_FORMAT_SWIZZLE_0;
    desc.format.z = ZE_IMAGE_FORMAT_SWIZZLE_0;
    desc.format.w = ZE_IMAGE_FORMAT_SWIZZLE_1;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    ASSERT_EQ(ZE_RESULT_SUCCESS, imageHW->initialize(device, &desc));
    ASSERT_NE(nullptr, imageHW->getBindlessSlot());

    bindlessHelper->failAllocateSS = true;

    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_HOST_MEMORY, imageHW->allocateBindlessSlotWithMipmap(2u));
    EXPECT_ANY_THROW(imageHW->getBindlessSlotWithMipmap(2u));
}

HWTEST2_F(ImageCreate, givenMipmappedImageWithoutBindlessSlotWhenAllocatingBindlessSlotWithMipmapThenNoMipLevelSlotIsAllocated, ImageSupport) {
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->bindlessHeapsHelper.reset(nullptr);

    ze_image_desc_t desc = {};
    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.arraylevels = 1u;
    desc.depth = 1u;
    desc.height = 135u;
    desc.width = 28u;
    desc.miplevels = 4u;
    desc.type = ZE_IMAGE_TYPE_2D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_SINT;
    desc.format.x = ZE_IMAGE_FORMAT_SWIZZLE_R;
    desc.format.y = ZE_IMAGE_FORMAT_SWIZZLE_0;
    desc.format.z = ZE_IMAGE_FORMAT_SWIZZLE_0;
    desc.format.w = ZE_IMAGE_FORMAT_SWIZZLE_1;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    ASSERT_EQ(ZE_RESULT_SUCCESS, imageHW->initialize(device, &desc));

    // without a bindless heaps helper the image has no base slot to seed a mip level slot from
    ASSERT_EQ(nullptr, imageHW->getBindlessSlot());

    EXPECT_EQ(ZE_RESULT_SUCCESS, imageHW->allocateBindlessSlotWithMipmap(2u));
    EXPECT_ANY_THROW(imageHW->getBindlessSlotWithMipmap(2u));
}

template <GFXCORE_FAMILY gfxCoreFamily>
struct CopySurfaceStateTrackingImage : public WhiteBox<::L0::ImageCoreFamily<gfxCoreFamily>> {
    using BaseClass = WhiteBox<::L0::ImageCoreFamily<gfxCoreFamily>>;

    struct CopiedSurfaceState {
        void *destination = nullptr;
        uint32_t bindlessSlot = 0u;
        bool isMediaBlockArg = false;
        uint32_t mipLevel = 0u;
    };

    void copySurfaceStateToSSH(void *surfaceStateHeap,
                               uint32_t surfaceStateOffset,
                               uint32_t bindlessSlot,
                               bool isMediaBlockArg,
                               uint32_t mipLevel) override {
        copiedSurfaceStates.push_back({ptrOffset(surfaceStateHeap, surfaceStateOffset), bindlessSlot, isMediaBlockArg, mipLevel});
        BaseClass::copySurfaceStateToSSH(surfaceStateHeap, surfaceStateOffset, bindlessSlot, isMediaBlockArg, mipLevel);
    }

    std::vector<CopiedSurfaceState> copiedSurfaceStates;
};

HWTEST2_F(ImageCreate, givenMipmappedImageWhenGettingOrInitializingBindlessSlotRepeatedlyThenEachSlotIsWrittenOnlyOnce, ImageSupport) {
    auto bindlessHelper = new MockBindlesHeapsHelper(neoDevice, neoDevice->getNumGenericSubDevices() > 1);
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->bindlessHeapsHelper.reset(bindlessHelper);

    ze_image_desc_t desc = {};
    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.arraylevels = 1u;
    desc.depth = 1u;
    desc.height = 135u;
    desc.width = 28u;
    desc.miplevels = 4u;
    desc.type = ZE_IMAGE_TYPE_2D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_SINT;
    desc.format.x = ZE_IMAGE_FORMAT_SWIZZLE_R;
    desc.format.y = ZE_IMAGE_FORMAT_SWIZZLE_0;
    desc.format.z = ZE_IMAGE_FORMAT_SWIZZLE_0;
    desc.format.w = ZE_IMAGE_FORMAT_SWIZZLE_1;

    auto imageHW = std::make_unique<CopySurfaceStateTrackingImage<FamilyType::gfxCoreFamily>>();
    ASSERT_EQ(ZE_RESULT_SUCCESS, imageHW->initialize(device, &desc));
    imageHW->copiedSurfaceStates.clear();

    const auto surfaceStateSize = device->getGfxCoreHelper().getRenderSurfaceStateSize(neoDevice->getRootDeviceEnvironment());

    auto baseSlot = imageHW->getOrInitializeBindlessSlot(NEO::BindlessImageSlot::redescribedImage, 0u, false);
    ASSERT_NE(nullptr, baseSlot);
    EXPECT_EQ(imageHW->getBindlessSlot(), baseSlot);
    ASSERT_EQ(4u, imageHW->copiedSurfaceStates.size());
    for (const auto &copiedSurfaceState : imageHW->copiedSurfaceStates) {
        EXPECT_EQ(ptrOffset(baseSlot->ssPtr, surfaceStateSize * copiedSurfaceState.bindlessSlot), copiedSurfaceState.destination);
        EXPECT_EQ(0u, copiedSurfaceState.mipLevel);
    }

    EXPECT_EQ(baseSlot, imageHW->getOrInitializeBindlessSlot(NEO::BindlessImageSlot::redescribedImage, 0u, false));
    EXPECT_EQ(4u, imageHW->copiedSurfaceStates.size());

    constexpr uint32_t mipLevel = 2u;
    auto mipLevelSlot = imageHW->getOrInitializeBindlessSlot(NEO::BindlessImageSlot::redescribedImage, mipLevel, false);
    ASSERT_NE(nullptr, mipLevelSlot);
    EXPECT_NE(baseSlot, mipLevelSlot);
    EXPECT_EQ(imageHW->getBindlessSlotWithMipmap(mipLevel), mipLevelSlot);

    ASSERT_EQ(7u, imageHW->copiedSurfaceStates.size());
    for (uint32_t i = 4u; i < 7u; i++) {
        EXPECT_EQ(mipLevel, imageHW->copiedSurfaceStates[i].mipLevel);
        EXPECT_FALSE(imageHW->copiedSurfaceStates[i].isMediaBlockArg);
        EXPECT_EQ(ptrOffset(mipLevelSlot->ssPtr, surfaceStateSize * imageHW->copiedSurfaceStates[i].bindlessSlot), imageHW->copiedSurfaceStates[i].destination);
    }

    for (const auto slot : {NEO::BindlessImageSlot::image, NEO::BindlessImageSlot::redescribedImage, NEO::BindlessImageSlot::packedImage}) {
        EXPECT_EQ(mipLevelSlot, imageHW->getOrInitializeBindlessSlot(slot, mipLevel, false));
    }
    EXPECT_EQ(7u, imageHW->copiedSurfaceStates.size());

    EXPECT_EQ(imageHW->getOrInitializeBindlessSlot(NEO::BindlessImageSlot::redescribedImage, desc.miplevels - 1u, false),
              imageHW->getOrInitializeBindlessSlot(NEO::BindlessImageSlot::redescribedImage, desc.miplevels + 100u, false));
}

template <typename ImageType>
void writeMainSlotsAfterStateCacheInvalidation(ImageType &imageHW, MockBindlesHeapsHelper &bindlessHelper) {
    ASSERT_EQ(ZE_RESULT_SUCCESS, imageHW.allocateBindlessSlot());
    ASSERT_NE(nullptr, imageHW.getBindlessSlot());
    ASSERT_FALSE(bindlessHelper.stateCacheDirtyForContext.empty());
    std::fill(bindlessHelper.stateCacheDirtyForContext.begin(), bindlessHelper.stateCacheDirtyForContext.end(), false);

    ASSERT_NE(nullptr, imageHW.getOrInitializeBindlessSlot(NEO::BindlessImageSlot::image, 0u, false));
}

HWTEST2_F(ImageCreate, givenMainBindlessSlotReusedFromPoolWhenItsSurfaceStatesAreWrittenAfterStateCacheInvalidationThenStateCacheIsDirtyForAllContexts, ImageSupport) {
    auto bindlessHelper = new MockBindlesHeapsHelper(neoDevice, neoDevice->getNumGenericSubDevices() > 1);
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->bindlessHeapsHelper.reset(bindlessHelper);
    bindlessHelper->reuseSlotCountThreshold = 1;

    const auto imageSlotSize = NEO::BindlessImageSlot::max * bindlessHelper->surfaceStateSize;
    NEO::SurfaceStateInHeapInfo releasedSlots[2];
    for (auto &releasedSlot : releasedSlots) {
        releasedSlot = bindlessHelper->allocateSSInHeap(imageSlotSize, nullptr, NEO::BindlessHeapsHelper::globalSsh);
    }
    for (auto &releasedSlot : releasedSlots) {
        bindlessHelper->releaseSSToReusePool(releasedSlot);
    }

    ze_image_desc_t desc = {};
    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.type = ZE_IMAGE_TYPE_2D;
    desc.width = 16u;
    desc.height = 16u;
    desc.depth = 1u;
    desc.arraylevels = 1u;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    ASSERT_EQ(ZE_RESULT_SUCCESS, imageHW->initialize(device, &desc));

    writeMainSlotsAfterStateCacheInvalidation(*imageHW, *bindlessHelper);

    EXPECT_TRUE(imageHW->getAllocation()->getBindlessInfo().reusedFromPool);
    EXPECT_FALSE(imageHW->getBindlessSlot()->reusedFromPool);
    EXPECT_TRUE(std::all_of(bindlessHelper->stateCacheDirtyForContext.begin(), bindlessHelper->stateCacheDirtyForContext.end(), [](const auto &dirty) { return dirty.load(); }));
}

HWTEST2_F(ImageCreate, givenMainBindlessSlotFromFreshHeapSpaceWhenItsSurfaceStatesAreWrittenThenStateCacheIsNotDirty, ImageSupport) {
    auto bindlessHelper = new MockBindlesHeapsHelper(neoDevice, neoDevice->getNumGenericSubDevices() > 1);
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->bindlessHeapsHelper.reset(bindlessHelper);

    ze_image_desc_t desc = {};
    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.type = ZE_IMAGE_TYPE_2D;
    desc.width = 16u;
    desc.height = 16u;
    desc.depth = 1u;
    desc.arraylevels = 1u;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    ASSERT_EQ(ZE_RESULT_SUCCESS, imageHW->initialize(device, &desc));

    writeMainSlotsAfterStateCacheInvalidation(*imageHW, *bindlessHelper);

    EXPECT_FALSE(imageHW->getAllocation()->getBindlessInfo().reusedFromPool);
    EXPECT_FALSE(imageHW->getBindlessSlot()->reusedFromPool);
    EXPECT_TRUE(std::none_of(bindlessHelper->stateCacheDirtyForContext.begin(), bindlessHelper->stateCacheDirtyForContext.end(), [](const auto &dirty) { return dirty.load(); }));
}

HWTEST2_F(ImageCreate, givenImageWhenGettingOrInitializingMediaBlockBindlessSlotThenSeparateSlotIsWrittenOnceWithMediaBlockState, ImageSupport) {
    auto bindlessHelper = new MockBindlesHeapsHelper(neoDevice, neoDevice->getNumGenericSubDevices() > 1);
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->bindlessHeapsHelper.reset(bindlessHelper);

    ze_image_desc_t desc = {};
    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.arraylevels = 1u;
    desc.depth = 1u;
    desc.height = 32u;
    desc.width = 32u;
    desc.type = ZE_IMAGE_TYPE_2D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
    desc.format.x = ZE_IMAGE_FORMAT_SWIZZLE_R;
    desc.format.y = ZE_IMAGE_FORMAT_SWIZZLE_G;
    desc.format.z = ZE_IMAGE_FORMAT_SWIZZLE_B;
    desc.format.w = ZE_IMAGE_FORMAT_SWIZZLE_A;

    auto imageHW = std::make_unique<CopySurfaceStateTrackingImage<FamilyType::gfxCoreFamily>>();
    ASSERT_EQ(ZE_RESULT_SUCCESS, imageHW->initialize(device, &desc));

    auto baseSlot = imageHW->getOrInitializeBindlessSlot(NEO::BindlessImageSlot::image, 0u, false);
    ASSERT_NE(nullptr, baseSlot);
    imageHW->copiedSurfaceStates.clear();

    const auto surfaceStateSize = device->getGfxCoreHelper().getRenderSurfaceStateSize(neoDevice->getRootDeviceEnvironment());

    auto mediaBlockSlot = imageHW->getOrInitializeBindlessSlot(NEO::BindlessImageSlot::image, 0u, true);
    ASSERT_NE(nullptr, mediaBlockSlot);
    EXPECT_NE(baseSlot, mediaBlockSlot);
    EXPECT_NE(baseSlot->surfaceStateOffset, mediaBlockSlot->surfaceStateOffset);

    ASSERT_EQ(2u, imageHW->copiedSurfaceStates.size());
    EXPECT_EQ(ptrOffset(mediaBlockSlot->ssPtr, surfaceStateSize * NEO::BindlessImageSlot::image), imageHW->copiedSurfaceStates[0].destination);
    EXPECT_EQ(NEO::BindlessImageSlot::image, imageHW->copiedSurfaceStates[0].bindlessSlot);
    EXPECT_TRUE(imageHW->copiedSurfaceStates[0].isMediaBlockArg);
    EXPECT_EQ(ptrOffset(mediaBlockSlot->ssPtr, surfaceStateSize * NEO::BindlessImageSlot::implicitArgs), imageHW->copiedSurfaceStates[1].destination);
    EXPECT_EQ(NEO::BindlessImageSlot::implicitArgs, imageHW->copiedSurfaceStates[1].bindlessSlot);
    EXPECT_FALSE(imageHW->copiedSurfaceStates[1].isMediaBlockArg);

    EXPECT_EQ(mediaBlockSlot, imageHW->getOrInitializeBindlessSlot(NEO::BindlessImageSlot::image, 0u, true));
    EXPECT_EQ(mediaBlockSlot, imageHW->getOrInitializeBindlessSlot(NEO::BindlessImageSlot::implicitArgs, 0u, true));
    EXPECT_EQ(baseSlot, imageHW->getOrInitializeBindlessSlot(NEO::BindlessImageSlot::image, 0u, false));
    EXPECT_EQ(2u, imageHW->copiedSurfaceStates.size());
}

HWTEST2_F(ImageCreate, givenImageWhenMediaBlockBindlessSlotAllocationFailsThenNullptrIsReturned, ImageSupport) {
    auto bindlessHelper = new MockBindlesHeapsHelper(neoDevice, neoDevice->getNumGenericSubDevices() > 1);
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->bindlessHeapsHelper.reset(bindlessHelper);

    ze_image_desc_t desc = {};
    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.arraylevels = 1u;
    desc.depth = 1u;
    desc.height = 32u;
    desc.width = 32u;
    desc.type = ZE_IMAGE_TYPE_2D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
    desc.format.x = ZE_IMAGE_FORMAT_SWIZZLE_R;
    desc.format.y = ZE_IMAGE_FORMAT_SWIZZLE_G;
    desc.format.z = ZE_IMAGE_FORMAT_SWIZZLE_B;
    desc.format.w = ZE_IMAGE_FORMAT_SWIZZLE_A;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    ASSERT_EQ(ZE_RESULT_SUCCESS, imageHW->initialize(device, &desc));
    ASSERT_NE(nullptr, imageHW->getOrInitializeBindlessSlot(NEO::BindlessImageSlot::image, 0u, false));

    bindlessHelper->failAllocateSS = true;

    EXPECT_EQ(nullptr, imageHW->getOrInitializeBindlessSlot(NEO::BindlessImageSlot::image, 0u, true));
}

HWTEST2_F(ImageCreate, givenImageWithoutBindlessSlotWhenBaseSlotAllocationFailsForMediaBlockBindlessSlotThenNullptrIsReturned, ImageSupport) {
    auto bindlessHelper = new MockBindlesHeapsHelper(neoDevice, neoDevice->getNumGenericSubDevices() > 1);
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->bindlessHeapsHelper.reset(bindlessHelper);

    ze_image_desc_t desc = {};
    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.arraylevels = 1u;
    desc.depth = 1u;
    desc.height = 32u;
    desc.width = 32u;
    desc.type = ZE_IMAGE_TYPE_2D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
    desc.format.x = ZE_IMAGE_FORMAT_SWIZZLE_R;
    desc.format.y = ZE_IMAGE_FORMAT_SWIZZLE_G;
    desc.format.z = ZE_IMAGE_FORMAT_SWIZZLE_B;
    desc.format.w = ZE_IMAGE_FORMAT_SWIZZLE_A;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    ASSERT_EQ(ZE_RESULT_SUCCESS, imageHW->initialize(device, &desc));
    ASSERT_EQ(nullptr, imageHW->getBindlessSlot());

    bindlessHelper->failAllocateSS = true;

    EXPECT_EQ(nullptr, imageHW->getOrInitializeBindlessSlot(NEO::BindlessImageSlot::image, 0u, true));
    EXPECT_EQ(nullptr, imageHW->getBindlessSlot());
}

HWTEST2_F(ImageCreate, givenNonMipmappedImageWhenGettingOrInitializingBindlessSlotForNonZeroMipLevelThenBaseSlotIsReturned, ImageSupport) {
    auto bindlessHelper = new MockBindlesHeapsHelper(neoDevice, neoDevice->getNumGenericSubDevices() > 1);
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->bindlessHeapsHelper.reset(bindlessHelper);

    ze_image_desc_t desc = {};
    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.arraylevels = 1u;
    desc.depth = 1u;
    desc.height = 32u;
    desc.width = 32u;
    desc.type = ZE_IMAGE_TYPE_2D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
    desc.format.x = ZE_IMAGE_FORMAT_SWIZZLE_R;
    desc.format.y = ZE_IMAGE_FORMAT_SWIZZLE_G;
    desc.format.z = ZE_IMAGE_FORMAT_SWIZZLE_B;
    desc.format.w = ZE_IMAGE_FORMAT_SWIZZLE_A;

    auto imageHW = std::make_unique<CopySurfaceStateTrackingImage<FamilyType::gfxCoreFamily>>();
    ASSERT_EQ(ZE_RESULT_SUCCESS, imageHW->initialize(device, &desc));
    imageHW->copiedSurfaceStates.clear();

    auto slot = imageHW->getOrInitializeBindlessSlot(NEO::BindlessImageSlot::redescribedImage, 3u, false);
    ASSERT_NE(nullptr, slot);
    EXPECT_EQ(imageHW->getBindlessSlot(), slot);
    ASSERT_EQ(4u, imageHW->copiedSurfaceStates.size());
    for (const auto &copiedSurfaceState : imageHW->copiedSurfaceStates) {
        EXPECT_EQ(0u, copiedSurfaceState.mipLevel);
    }

    EXPECT_EQ(slot, imageHW->getOrInitializeBindlessSlot(NEO::BindlessImageSlot::redescribedImage, 0u, false));
    EXPECT_EQ(4u, imageHW->copiedSurfaceStates.size());
}

HWTEST2_F(ImageCreate, givenImageWhenBindlessSlotIsInitializedForAnySlotThenAllMainSlotsAreWrittenBeforeSlotIsReturned, ImageSupport) {
    auto bindlessHelper = new MockBindlesHeapsHelper(neoDevice, neoDevice->getNumGenericSubDevices() > 1);
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->bindlessHeapsHelper.reset(bindlessHelper);

    ze_image_desc_t desc = {};
    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.arraylevels = 1u;
    desc.depth = 1u;
    desc.height = 32u;
    desc.width = 32u;
    desc.type = ZE_IMAGE_TYPE_2D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
    desc.format.x = ZE_IMAGE_FORMAT_SWIZZLE_R;
    desc.format.y = ZE_IMAGE_FORMAT_SWIZZLE_G;
    desc.format.z = ZE_IMAGE_FORMAT_SWIZZLE_B;
    desc.format.w = ZE_IMAGE_FORMAT_SWIZZLE_A;

    const auto surfaceStateSize = device->getGfxCoreHelper().getRenderSurfaceStateSize(neoDevice->getRootDeviceEnvironment());
    const std::array<uint32_t, 4> mainSlots = {NEO::BindlessImageSlot::image, NEO::BindlessImageSlot::implicitArgs,
                                               NEO::BindlessImageSlot::redescribedImage, NEO::BindlessImageSlot::packedImage};

    for (const auto requestedSlot : mainSlots) {
        auto imageHW = std::make_unique<CopySurfaceStateTrackingImage<FamilyType::gfxCoreFamily>>();
        ASSERT_EQ(ZE_RESULT_SUCCESS, imageHW->initialize(device, &desc));
        imageHW->copiedSurfaceStates.clear();

        auto slot = imageHW->getOrInitializeBindlessSlot(requestedSlot, 0u, false);
        ASSERT_NE(nullptr, slot);

        ASSERT_EQ(mainSlots.size(), imageHW->copiedSurfaceStates.size());
        for (const auto expectedSlot : mainSlots) {
            auto copiedSurfaceState = std::find_if(imageHW->copiedSurfaceStates.begin(), imageHW->copiedSurfaceStates.end(),
                                                   [&](const auto &copied) { return copied.bindlessSlot == expectedSlot; });
            ASSERT_NE(imageHW->copiedSurfaceStates.end(), copiedSurfaceState);
            EXPECT_EQ(ptrOffset(slot->ssPtr, surfaceStateSize * expectedSlot), copiedSurfaceState->destination);
            EXPECT_EQ(0u, copiedSurfaceState->mipLevel);
            EXPECT_FALSE(copiedSurfaceState->isMediaBlockArg);
        }

        for (const auto otherSlot : mainSlots) {
            EXPECT_EQ(slot, imageHW->getOrInitializeBindlessSlot(otherSlot, 0u, false));
        }
        EXPECT_EQ(mainSlots.size(), imageHW->copiedSurfaceStates.size());
    }
}

HWTEST2_F(ImageCreate, givenImageWithoutWrittenMainSlotsWhenMediaBlockSlotIsRequestedThenMainSlotsAreWrittenBeforeMediaBlockCopy, ImageSupport) {
    auto bindlessHelper = new MockBindlesHeapsHelper(neoDevice, neoDevice->getNumGenericSubDevices() > 1);
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->bindlessHeapsHelper.reset(bindlessHelper);

    ze_image_desc_t desc = {};
    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.arraylevels = 1u;
    desc.depth = 1u;
    desc.height = 32u;
    desc.width = 32u;
    desc.type = ZE_IMAGE_TYPE_2D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
    desc.format.x = ZE_IMAGE_FORMAT_SWIZZLE_R;
    desc.format.y = ZE_IMAGE_FORMAT_SWIZZLE_G;
    desc.format.z = ZE_IMAGE_FORMAT_SWIZZLE_B;
    desc.format.w = ZE_IMAGE_FORMAT_SWIZZLE_A;

    auto imageHW = std::make_unique<CopySurfaceStateTrackingImage<FamilyType::gfxCoreFamily>>();
    ASSERT_EQ(ZE_RESULT_SUCCESS, imageHW->initialize(device, &desc));
    imageHW->copiedSurfaceStates.clear();

    auto mediaBlockSlot = imageHW->getOrInitializeBindlessSlot(NEO::BindlessImageSlot::image, 0u, true);
    ASSERT_NE(nullptr, mediaBlockSlot);
    auto baseSlot = imageHW->getBindlessSlot();
    ASSERT_NE(nullptr, baseSlot);
    EXPECT_NE(baseSlot, mediaBlockSlot);

    const auto surfaceStateSize = device->getGfxCoreHelper().getRenderSurfaceStateSize(neoDevice->getRootDeviceEnvironment());
    ASSERT_EQ(6u, imageHW->copiedSurfaceStates.size());
    for (uint32_t i = 0u; i < 4u; i++) {
        EXPECT_EQ(ptrOffset(baseSlot->ssPtr, surfaceStateSize * imageHW->copiedSurfaceStates[i].bindlessSlot), imageHW->copiedSurfaceStates[i].destination);
        EXPECT_FALSE(imageHW->copiedSurfaceStates[i].isMediaBlockArg);
    }
    for (uint32_t i = 4u; i < 6u; i++) {
        EXPECT_EQ(ptrOffset(mediaBlockSlot->ssPtr, surfaceStateSize * imageHW->copiedSurfaceStates[i].bindlessSlot), imageHW->copiedSurfaceStates[i].destination);
    }

    EXPECT_EQ(baseSlot, imageHW->getOrInitializeBindlessSlot(NEO::BindlessImageSlot::redescribedImage, 0u, false));
    EXPECT_EQ(6u, imageHW->copiedSurfaceStates.size());
}

HWTEST2_F(ImageCreate, givenBindlessImageWhenInitializedThenAllMainSlotsAreWrittenAndNotRewrittenOnSlotRequest, ImageSupport) {
    auto bindlessHelper = new MockBindlesHeapsHelper(neoDevice, neoDevice->getNumGenericSubDevices() > 1);
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->bindlessHeapsHelper.reset(bindlessHelper);

    ze_image_bindless_exp_desc_t bindlessExtDesc = {};
    bindlessExtDesc.stype = ZE_STRUCTURE_TYPE_BINDLESS_IMAGE_EXP_DESC;
    bindlessExtDesc.flags = ZE_IMAGE_BINDLESS_EXP_FLAG_BINDLESS;

    ze_image_desc_t desc = {};
    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.pNext = &bindlessExtDesc;
    desc.arraylevels = 1u;
    desc.depth = 1u;
    desc.height = 32u;
    desc.width = 32u;
    desc.type = ZE_IMAGE_TYPE_2D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
    desc.format.x = ZE_IMAGE_FORMAT_SWIZZLE_R;
    desc.format.y = ZE_IMAGE_FORMAT_SWIZZLE_G;
    desc.format.z = ZE_IMAGE_FORMAT_SWIZZLE_B;
    desc.format.w = ZE_IMAGE_FORMAT_SWIZZLE_A;

    auto imageHW = std::make_unique<CopySurfaceStateTrackingImage<FamilyType::gfxCoreFamily>>();
    ASSERT_EQ(ZE_RESULT_SUCCESS, imageHW->initialize(device, &desc));

    auto baseSlot = imageHW->getBindlessSlot();
    ASSERT_NE(nullptr, baseSlot);
    const auto surfaceStateSize = device->getGfxCoreHelper().getRenderSurfaceStateSize(neoDevice->getRootDeviceEnvironment());
    ASSERT_EQ(4u, imageHW->copiedSurfaceStates.size());
    for (const auto expectedSlot : {NEO::BindlessImageSlot::image, NEO::BindlessImageSlot::implicitArgs,
                                    NEO::BindlessImageSlot::redescribedImage, NEO::BindlessImageSlot::packedImage}) {
        auto copiedSurfaceState = std::find_if(imageHW->copiedSurfaceStates.begin(), imageHW->copiedSurfaceStates.end(),
                                               [&](const auto &copied) { return copied.bindlessSlot == expectedSlot; });
        ASSERT_NE(imageHW->copiedSurfaceStates.end(), copiedSurfaceState);
        EXPECT_EQ(ptrOffset(baseSlot->ssPtr, surfaceStateSize * expectedSlot), copiedSurfaceState->destination);
    }

    EXPECT_EQ(baseSlot, imageHW->getOrInitializeBindlessSlot(NEO::BindlessImageSlot::redescribedImage, 0u, false));
    EXPECT_EQ(4u, imageHW->copiedSurfaceStates.size());
}

HWTEST2_F(ImageCreate, givenImageWithMediaBlockBindlessSlotWhenDestroyingImageThenMediaBlockSlotIsReleasedToReusePool, ImageSupport) {
    auto bindlessHelper = new MockBindlesHeapsHelper(neoDevice, neoDevice->getNumGenericSubDevices() > 1);
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->bindlessHeapsHelper.reset(bindlessHelper);

    ze_image_desc_t desc = {};
    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.arraylevels = 1u;
    desc.depth = 1u;
    desc.height = 32u;
    desc.width = 32u;
    desc.type = ZE_IMAGE_TYPE_2D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
    desc.format.x = ZE_IMAGE_FORMAT_SWIZZLE_R;
    desc.format.y = ZE_IMAGE_FORMAT_SWIZZLE_G;
    desc.format.z = ZE_IMAGE_FORMAT_SWIZZLE_B;
    desc.format.w = ZE_IMAGE_FORMAT_SWIZZLE_A;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    ASSERT_EQ(ZE_RESULT_SUCCESS, imageHW->initialize(device, &desc));

    auto mediaBlockSlot = imageHW->getOrInitializeBindlessSlot(NEO::BindlessImageSlot::image, 0u, true);
    ASSERT_NE(nullptr, mediaBlockSlot);
    const auto mediaBlockSlotOffset = mediaBlockSlot->surfaceStateOffset;

    imageHW.reset();

    bool mediaBlockSlotReleased = false;
    for (const auto &reuseVector : bindlessHelper->surfaceStateInHeapVectorReuse[bindlessHelper->releasePoolIndex]) {
        for (const auto &surfaceStateInfo : reuseVector) {
            mediaBlockSlotReleased |= (surfaceStateInfo.surfaceStateOffset == mediaBlockSlotOffset);
        }
    }
    EXPECT_TRUE(mediaBlockSlotReleased);
}

HWTEST2_F(ImageCreate, givenMipmappedImageWhenCopySurfaceStateToSSHThenXOffsetAndYOffsetAreZero, SupportsLegacyRenderSurfaceState) {
    using RENDER_SURFACE_STATE = typename FamilyType::RENDER_SURFACE_STATE;

    ze_image_desc_t desc = {};
    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.arraylevels = 1u;
    desc.depth = 1u;
    desc.height = 135u;
    desc.width = 28u;
    desc.miplevels = 2u;
    desc.type = ZE_IMAGE_TYPE_2D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_SINT;
    desc.format.x = ZE_IMAGE_FORMAT_SWIZZLE_R;
    desc.format.y = ZE_IMAGE_FORMAT_SWIZZLE_0;
    desc.format.z = ZE_IMAGE_FORMAT_SWIZZLE_0;
    desc.format.w = ZE_IMAGE_FORMAT_SWIZZLE_1;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &desc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    RENDER_SURFACE_STATE rss = {};

    for (uint32_t mipLevel = 0; mipLevel < desc.miplevels; mipLevel++) {
        memset(&rss, 0, sizeof(rss));
        imageHW->copySurfaceStateToSSH(&rss, 0u, NEO::BindlessImageSlot::image, false, mipLevel);
        EXPECT_EQ(rss.getXOffset(), 0u) << "mipLevel=" << mipLevel;
        EXPECT_EQ(rss.getYOffset(), 0u) << "mipLevel=" << mipLevel;
    }

    for (uint32_t mipLevel = 0; mipLevel < desc.miplevels; mipLevel++) {
        memset(&rss, 0, sizeof(rss));
        imageHW->copySurfaceStateToSSH(&rss, 0u, NEO::BindlessImageSlot::redescribedImage, false, mipLevel);
        EXPECT_EQ(rss.getXOffset(), 0u) << "mipLevel=" << mipLevel;
        EXPECT_EQ(rss.getYOffset(), 0u) << "mipLevel=" << mipLevel;
    }
}

HWTEST2_F(ImageCreate, givenMipmappedImageWithMultipleMipLevelsWhenCopySurfaceStateToSSHThenMipFieldsAreCorrect, SupportsLegacyRenderSurfaceState) {
    using RENDER_SURFACE_STATE = typename FamilyType::RENDER_SURFACE_STATE;

    ze_image_desc_t desc = {};
    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.arraylevels = 1u;
    desc.depth = 1u;
    desc.height = 177u;
    desc.width = 167u;
    desc.miplevels = 6u;
    desc.type = ZE_IMAGE_TYPE_2D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_SINT;
    desc.format.x = ZE_IMAGE_FORMAT_SWIZZLE_R;
    desc.format.y = ZE_IMAGE_FORMAT_SWIZZLE_G;
    desc.format.z = ZE_IMAGE_FORMAT_SWIZZLE_B;
    desc.format.w = ZE_IMAGE_FORMAT_SWIZZLE_A;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &desc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    RENDER_SURFACE_STATE rss = {};
    const uint32_t expectedMipCountLod = desc.miplevels - 1u;

    for (uint32_t mipLevel = 0; mipLevel < desc.miplevels; mipLevel++) {
        memset(&rss, 0, sizeof(rss));
        imageHW->copySurfaceStateToSSH(&rss, 0u, NEO::BindlessImageSlot::image, false, mipLevel);
        EXPECT_EQ(rss.getSurfaceMinLOD(), mipLevel) << "mipLevel=" << mipLevel;
        EXPECT_EQ(rss.getMIPCountLOD(), expectedMipCountLod) << "mipLevel=" << mipLevel;
        EXPECT_EQ(rss.getXOffset(), 0u) << "mipLevel=" << mipLevel;
        EXPECT_EQ(rss.getYOffset(), 0u) << "mipLevel=" << mipLevel;
    }

    for (uint32_t mipLevel = 0; mipLevel < desc.miplevels; mipLevel++) {
        memset(&rss, 0, sizeof(rss));
        imageHW->copySurfaceStateToSSH(&rss, 0u, NEO::BindlessImageSlot::redescribedImage, false, mipLevel);
        EXPECT_EQ(rss.getSurfaceMinLOD(), mipLevel) << "mipLevel=" << mipLevel;
        EXPECT_EQ(rss.getMIPCountLOD(), expectedMipCountLod) << "mipLevel=" << mipLevel;
        EXPECT_EQ(rss.getXOffset(), 0u) << "mipLevel=" << mipLevel;
        EXPECT_EQ(rss.getYOffset(), 0u) << "mipLevel=" << mipLevel;
    }
}

HWTEST_F(ImageCreate, givenNonMipmappedImageWhenCopySurfaceStateToSSHThenXOffsetAndYOffsetArePreserved) {
    using RENDER_SURFACE_STATE = typename FamilyType::RENDER_SURFACE_STATE;

    ze_image_desc_t desc = {};
    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.arraylevels = 1u;
    desc.depth = 1u;
    desc.height = 64u;
    desc.width = 64u;
    desc.miplevels = 1u;
    desc.type = ZE_IMAGE_TYPE_2D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
    desc.format.x = ZE_IMAGE_FORMAT_SWIZZLE_R;
    desc.format.y = ZE_IMAGE_FORMAT_SWIZZLE_G;
    desc.format.z = ZE_IMAGE_FORMAT_SWIZZLE_B;
    desc.format.w = ZE_IMAGE_FORMAT_SWIZZLE_A;

    auto imageHW = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto ret = imageHW->initialize(device, &desc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    auto originalXOffset = imageHW->getSurfaceState().getXOffset();
    auto originalYOffset = imageHW->getSurfaceState().getYOffset();

    RENDER_SURFACE_STATE rss = {};
    imageHW->copySurfaceStateToSSH(&rss, 0u, NEO::BindlessImageSlot::image, false, 0u);

    EXPECT_EQ(rss.getXOffset(), originalXOffset);
    EXPECT_EQ(rss.getYOffset(), originalYOffset);
}

HWTEST_F(ImageCreate, givenCustomPitchDescWhenImageCreateThenCustomPitchesAreUsed) {
    ze_image_desc_t zeDesc = {};
    zeDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    zeDesc.arraylevels = 1u;
    zeDesc.depth = 1u;
    zeDesc.height = 32u;
    zeDesc.width = 64u;
    zeDesc.miplevels = 1u;
    zeDesc.type = ZE_IMAGE_TYPE_2D;
    zeDesc.flags = ZE_IMAGE_FLAG_KERNEL_WRITE;

    zeDesc.format = {ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8, ZE_IMAGE_FORMAT_TYPE_UINT,
                     ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G,
                     ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_A};

    ze_custom_pitch_exp_desc_t customPitchDesc = {};
    customPitchDesc.stype = ZE_STRUCTURE_TYPE_CUSTOM_PITCH_EXP_DESC;
    customPitchDesc.pNext = nullptr;
    customPitchDesc.rowPitch = 512;
    customPitchDesc.slicePitch = 512 * 32;

    zeDesc.pNext = &customPitchDesc;

    Image *imagePtr = nullptr;
    auto result = Image::create(device, &zeDesc, &imagePtr);
    ASSERT_EQ(result, ZE_RESULT_SUCCESS);
    ASSERT_NE(imagePtr, nullptr);

    auto imageImp = static_cast<ImageImp *>(imagePtr);
    EXPECT_TRUE(imageImp->hasCustomPitch());
    EXPECT_EQ(512u, imageImp->getCustomRowPitch());
    EXPECT_EQ(512u * 32u, imageImp->getCustomSlicePitch());
    EXPECT_EQ(512u, imageImp->getImageInfo().rowPitch);
    EXPECT_EQ(512u * 32u, imageImp->getImageInfo().slicePitch);

    imagePtr->destroy();
}

HWTEST_F(ImageCreate, givenCustomPitchDescWithOnlyRowPitchWhenImageCreateThenOnlyRowPitchIsCustom) {
    ze_image_desc_t zeDesc = {};
    zeDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    zeDesc.arraylevels = 1u;
    zeDesc.depth = 1u;
    zeDesc.height = 32u;
    zeDesc.width = 64u;
    zeDesc.miplevels = 1u;
    zeDesc.type = ZE_IMAGE_TYPE_2D;
    zeDesc.flags = ZE_IMAGE_FLAG_KERNEL_WRITE;

    zeDesc.format = {ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8, ZE_IMAGE_FORMAT_TYPE_UINT,
                     ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G,
                     ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_A};

    ze_custom_pitch_exp_desc_t customPitchDesc = {};
    customPitchDesc.stype = ZE_STRUCTURE_TYPE_CUSTOM_PITCH_EXP_DESC;
    customPitchDesc.pNext = nullptr;
    customPitchDesc.rowPitch = 1024;
    customPitchDesc.slicePitch = 0;

    zeDesc.pNext = &customPitchDesc;

    Image *imagePtr = nullptr;
    auto result = Image::create(device, &zeDesc, &imagePtr);
    ASSERT_EQ(result, ZE_RESULT_SUCCESS);
    ASSERT_NE(imagePtr, nullptr);

    auto imageImp = static_cast<ImageImp *>(imagePtr);
    EXPECT_TRUE(imageImp->hasCustomPitch());
    EXPECT_EQ(1024u, imageImp->getCustomRowPitch());
    EXPECT_EQ(0u, imageImp->getCustomSlicePitch());
    EXPECT_EQ(1024u, imageImp->getImageInfo().rowPitch);

    imagePtr->destroy();
}

HWTEST_F(ImageCreate, givenNoCustomPitchDescWhenImageCreateThenHasCustomPitchReturnsFalse) {
    ze_image_desc_t zeDesc = {};
    zeDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    zeDesc.arraylevels = 1u;
    zeDesc.depth = 1u;
    zeDesc.height = 32u;
    zeDesc.width = 64u;
    zeDesc.miplevels = 1u;
    zeDesc.type = ZE_IMAGE_TYPE_2D;
    zeDesc.flags = ZE_IMAGE_FLAG_KERNEL_WRITE;

    zeDesc.format = {ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8, ZE_IMAGE_FORMAT_TYPE_UINT,
                     ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G,
                     ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_A};

    Image *imagePtr = nullptr;
    auto result = Image::create(device, &zeDesc, &imagePtr);
    ASSERT_EQ(result, ZE_RESULT_SUCCESS);
    ASSERT_NE(imagePtr, nullptr);

    auto imageImp = static_cast<ImageImp *>(imagePtr);
    EXPECT_FALSE(imageImp->hasCustomPitch());
    EXPECT_EQ(0u, imageImp->getCustomRowPitch());
    EXPECT_EQ(0u, imageImp->getCustomSlicePitch());

    imagePtr->destroy();
}
} // namespace ult
} // namespace L0
