/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/helpers/aligned_memory.h"
#include "shared/source/helpers/hw_info.h"
#include "shared/source/helpers/ptr_math.h"
#include "shared/source/memory_manager/unified_memory_manager.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/mocks/mock_device.h"
#include "shared/test/common/mocks/mock_memory_manager.h"
#include "shared/test/common/test_macros/test.h"
#include "shared/test/common/utilities/base_object_utils.h"

#include "level_zero/api/opencl/source/api/leo_api.h"
#include "level_zero/api/opencl/source/context/leo_context.h"
#include "level_zero/api/opencl/source/helpers/leo_cl_memory_properties_helpers.h"
#include "level_zero/api/opencl/source/l0_dispatch/leo_l0_dispatch.h"
#include "level_zero/api/opencl/source/mem_obj/leo_buffer.h"
#include "level_zero/api/opencl/source/mem_obj/leo_image.h"
#include "level_zero/api/opencl/source/mem_obj/leo_mem_obj_helper.h"
#include "level_zero/api/opencl/source/platform/leo_platform.h"
#include "level_zero/api/opencl/test/common/fixtures/capturing_command_list.h"
#include "level_zero/api/opencl/test/common/fixtures/command_list_create_immediate_hook.h"
#include "level_zero/api/opencl/test/common/fixtures/ocl_fixture.h"
#include "level_zero/core/source/context/context.h"
#include "level_zero/core/source/driver/driver_handle.h"
#include "level_zero/core/test/unit_tests/mocks/mock_context.h"

#include "CL/cl.h"
#include "CL/cl_ext.h"

#include <cstring>
#include <vector>

namespace NEO {
namespace LEO {
namespace ult {

struct LeoMemObjApiFixture : public Test<OclFixture> {
    void SetUp() override {
        Test<OclFixture>::SetUp();
        device = platform->getDevices()[0].get();
        cl_device_id clDevice = device;
        context = std::make_unique<Context>(nullptr, nullptr, 1, &clDevice, true);
    }

    void TearDown() override {
        context.reset();
        Test<OclFixture>::TearDown();
    }

    void setSupportsImages(bool supported) {
        neoDevice->getRootDeviceEnvironment().getMutableHardwareInfo()->capabilityTable.supportsImages = supported;
    }

    ClDevice *device = nullptr;
    std::unique_ptr<Context> context;
};

TEST(RetainReleaseMemObjectTests, givenNullMemObjWhenRetainMemObjectThenInvalidMemObjectIsReturned) {
    EXPECT_EQ(CL_INVALID_MEM_OBJECT, clRetainMemObject(nullptr));
}

TEST(RetainReleaseMemObjectTests, givenNullMemObjWhenReleaseMemObjectThenInvalidMemObjectIsReturned) {
    EXPECT_EQ(CL_INVALID_MEM_OBJECT, clReleaseMemObject(nullptr));
}

TEST(CreateBufferTests, givenNullContextWhenCreateBufferThenInvalidContextIsReturnedAndNoBufferIsCreated) {
    const cl_mem_properties properties[] = {CL_MEM_FLAGS, CL_MEM_READ_WRITE, 0};

    cl_int retVal = CL_SUCCESS;
    EXPECT_EQ(nullptr, clCreateBuffer(nullptr, CL_MEM_READ_WRITE, MemoryConstants::pageSize, nullptr, &retVal));
    EXPECT_EQ(CL_INVALID_CONTEXT, retVal);

    retVal = CL_SUCCESS;
    EXPECT_EQ(nullptr, clCreateBufferWithProperties(nullptr, properties, 0, MemoryConstants::pageSize, nullptr, &retVal));
    EXPECT_EQ(CL_INVALID_CONTEXT, retVal);

    EXPECT_EQ(nullptr, clCreateBufferWithProperties(nullptr, nullptr, 0, MemoryConstants::pageSize, nullptr, nullptr));
}

struct CreateBufferWithUnalignedHostPtrTest : public Test<OclFixture> {
    void SetUp() override {
        Test<OclFixture>::SetUp();
        clDevice = platform->getDevices()[0].get();
        cl_device_id clDeviceId = clDevice;
        leoContext = std::make_unique<Context>(nullptr, context->toHandle(), 1, &clDeviceId, true);
        neoDevice->getRootDeviceEnvironment().getMutableHardwareInfo()->capabilityTable.isIntegratedDevice = true;
        debugManager.flags.LeoBufferMemory.set(1);
        svmAllocsManager = driverHandle->getSvmAllocsManager();

        basePtr = alignedMalloc(allocSize + 2 * MemoryConstants::pageSize, MemoryConstants::pageSize);
        ASSERT_NE(nullptr, basePtr);
        unalignedHostPtr = ptrOffset(basePtr, MemoryConstants::cacheLineSize);
    }

    void TearDown() override {
        alignedFree(basePtr);
        leoContext.reset();
        Test<OclFixture>::TearDown();
    }

    static constexpr size_t allocSize = 2 * MemoryConstants::pageSize;

    DebugManagerStateRestore restorer;
    ClDevice *clDevice = nullptr;
    std::unique_ptr<Context> leoContext;
    SVMAllocsManager *svmAllocsManager = nullptr;
    void *basePtr = nullptr;
    void *unalignedHostPtr = nullptr;
};

TEST_F(CreateBufferWithUnalignedHostPtrTest, givenPageUnalignedHostPtrWhenCreateBufferThenApplicationStorageIsWrappedWithoutCopy) {
    cl_int retVal = CL_INVALID_VALUE;
    auto buffer = clUniquePtr(castToObject<Buffer>(clCreateBuffer(leoContext.get(), CL_MEM_READ_WRITE | CL_MEM_USE_HOST_PTR, allocSize, unalignedHostPtr, &retVal)));
    ASSERT_EQ(CL_SUCCESS, retVal);
    ASSERT_NE(nullptr, buffer);
    EXPECT_EQ(unalignedHostPtr, buffer->getCpuPtr());

    auto svmData = svmAllocsManager->getSVMAlloc(buffer->getUsmPtr());
    ASSERT_NE(nullptr, svmData);

    auto allocation = svmData->gpuAllocations.getGraphicsAllocation(clDevice->getRootDeviceIndex());
    ASSERT_NE(nullptr, allocation);
    EXPECT_EQ(unalignedHostPtr, allocation->getUnderlyingBuffer());
    EXPECT_EQ(MemoryConstants::cacheLineSize, allocation->getAllocationOffset());
    EXPECT_TRUE(isAligned<MemoryConstants::pageSize>(allocation->getGpuAddressWithoutOffset()));

    auto usmPtr = buffer->getUsmPtr();
    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(buffer.release()));
    EXPECT_EQ(nullptr, svmAllocsManager->getSVMAlloc(usmPtr));
}

TEST_F(CreateBufferWithUnalignedHostPtrTest, givenCacheLineAlignedHostPtrWhenCreateBufferWithUseHostPtrThenBufferAndItsSubBufferAreZeroCopy) {
    cl_int retVal = CL_INVALID_VALUE;
    auto buffer = clUniquePtr(castToObject<Buffer>(clCreateBuffer(leoContext.get(), CL_MEM_READ_WRITE | CL_MEM_USE_HOST_PTR, allocSize, unalignedHostPtr, &retVal)));
    ASSERT_EQ(CL_SUCCESS, retVal);
    ASSERT_NE(nullptr, buffer);
    EXPECT_TRUE(buffer->isZeroCopy());

    cl_buffer_region region{0, MemoryConstants::cacheLineSize};
    auto subBuffer = clUniquePtr(castToObject<Buffer>(clCreateSubBuffer(buffer.get(), CL_MEM_READ_WRITE, CL_BUFFER_CREATE_TYPE_REGION, &region, &retVal)));
    ASSERT_EQ(CL_SUCCESS, retVal);
    ASSERT_NE(nullptr, subBuffer);
    EXPECT_TRUE(subBuffer->isZeroCopy());
}

TEST_F(CreateBufferWithUnalignedHostPtrTest, givenHostPtrNotAlignedToCacheLineWhenCreateBufferWithUseHostPtrThenBufferIsNotZeroCopy) {
    auto misalignedHostPtr = ptrOffset(basePtr, MemoryConstants::cacheLineSize / 2);

    cl_int retVal = CL_INVALID_VALUE;
    auto clBuffer = clCreateBuffer(leoContext.get(), CL_MEM_READ_WRITE | CL_MEM_USE_HOST_PTR, allocSize, misalignedHostPtr, &retVal);
    ASSERT_EQ(CL_SUCCESS, retVal);
    ASSERT_NE(nullptr, clBuffer);
    EXPECT_FALSE(castToObject<Buffer>(clBuffer)->isZeroCopy());

    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(clBuffer));
}

TEST_F(CreateBufferWithUnalignedHostPtrTest, givenPageAlignedHostPtrWhenCreateBufferThenApplicationStorageIsWrappedWithoutCopy) {
    cl_int retVal = CL_INVALID_VALUE;
    auto buffer = clUniquePtr(castToObject<Buffer>(clCreateBuffer(leoContext.get(), CL_MEM_READ_WRITE | CL_MEM_USE_HOST_PTR, allocSize, basePtr, &retVal)));
    ASSERT_EQ(CL_SUCCESS, retVal);
    ASSERT_NE(nullptr, buffer);
    EXPECT_EQ(basePtr, buffer->getCpuPtr());

    auto svmData = svmAllocsManager->getSVMAlloc(buffer->getUsmPtr());
    ASSERT_NE(nullptr, svmData);

    auto allocation = svmData->gpuAllocations.getGraphicsAllocation(clDevice->getRootDeviceIndex());
    ASSERT_NE(nullptr, allocation);
    EXPECT_EQ(basePtr, allocation->getUnderlyingBuffer());
    EXPECT_EQ(0u, allocation->getAllocationOffset());

    auto usmPtr = buffer->getUsmPtr();
    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(buffer.release()));
    EXPECT_EQ(nullptr, svmAllocsManager->getSVMAlloc(usmPtr));
}

using GetSupportedImageFormatsTest = LeoMemObjApiFixture;

TEST_F(GetSupportedImageFormatsTest, givenImagesNotSupportedWhenGetSupportedImageFormatsThenZeroFormatsReturned) {
    setSupportsImages(false);

    cl_uint numImageFormats = 0xdeadu;
    auto retVal = clGetSupportedImageFormats(context.get(), CL_MEM_WRITE_ONLY, CL_MEM_OBJECT_IMAGE3D,
                                             0, nullptr, &numImageFormats);
    EXPECT_EQ(CL_SUCCESS, retVal);
    EXPECT_EQ(0u, numImageFormats);
}

TEST_F(GetSupportedImageFormatsTest, givenImagesSupportedWhenGetSupportedImageFormatsThenNonZeroFormatsReturned) {
    setSupportsImages(true);

    cl_uint numImageFormats = 0;
    auto retVal = clGetSupportedImageFormats(context.get(), CL_MEM_WRITE_ONLY, CL_MEM_OBJECT_IMAGE3D,
                                             0, nullptr, &numImageFormats);
    EXPECT_EQ(CL_SUCCESS, retVal);
    EXPECT_NE(0u, numImageFormats);
}

struct CreateImageWithoutSupportTest : LeoMemObjApiFixture {
    void SetUp() override {
        LeoMemObjApiFixture::SetUp();
        setSupportsImages(false);
        imageFormat.image_channel_order = CL_RGBA;
        imageFormat.image_channel_data_type = CL_UNORM_INT8;
        imageDesc.image_type = CL_MEM_OBJECT_IMAGE2D;
        imageDesc.image_width = 4;
        imageDesc.image_height = 4;
    }

    cl_image_format imageFormat{};
    cl_image_desc imageDesc{};
};

TEST_F(CreateImageWithoutSupportTest, givenImagesNotSupportedWhenCreateImageThenInvalidOperationReturnedAndNoImageCreated) {
    cl_int retVal = CL_SUCCESS;
    auto image = clCreateImage(context.get(), CL_MEM_READ_WRITE, &imageFormat, &imageDesc, nullptr, &retVal);
    EXPECT_EQ(CL_INVALID_OPERATION, retVal);
    EXPECT_EQ(nullptr, image);
}

TEST_F(CreateImageWithoutSupportTest, givenImagesNotSupportedWhenCreateImageWithPropertiesThenInvalidOperationReturnedAndNoImageCreated) {
    cl_int retVal = CL_SUCCESS;
    auto image = clCreateImageWithProperties(context.get(), nullptr, CL_MEM_READ_WRITE, &imageFormat, &imageDesc, nullptr, &retVal);
    EXPECT_EQ(CL_INVALID_OPERATION, retVal);
    EXPECT_EQ(nullptr, image);
}

TEST_F(CreateImageWithoutSupportTest, givenImagesNotSupportedWhenCreateImageWithPropertiesINTELThenInvalidOperationReturnedAndNoImageCreated) {
    cl_int retVal = CL_SUCCESS;
    auto image = clCreateImageWithPropertiesINTEL(context.get(), nullptr, CL_MEM_READ_WRITE, &imageFormat, &imageDesc, nullptr, &retVal);
    EXPECT_EQ(CL_INVALID_OPERATION, retVal);
    EXPECT_EQ(nullptr, image);
}

TEST_F(CreateImageWithoutSupportTest, givenImagesNotSupportedWhenCreateImage2DThenInvalidOperationReturnedAndNoImageCreated) {
    cl_int retVal = CL_SUCCESS;
    auto image = clCreateImage2D(context.get(), CL_MEM_READ_WRITE, &imageFormat, 4, 4, 0, nullptr, &retVal);
    EXPECT_EQ(CL_INVALID_OPERATION, retVal);
    EXPECT_EQ(nullptr, image);
}

TEST_F(CreateImageWithoutSupportTest, givenImagesNotSupportedWhenCreateImage3DThenInvalidOperationReturnedAndNoImageCreated) {
    cl_int retVal = CL_SUCCESS;
    auto image = clCreateImage3D(context.get(), CL_MEM_READ_WRITE, &imageFormat, 4, 4, 4, 0, 0, nullptr, &retVal);
    EXPECT_EQ(CL_INVALID_OPERATION, retVal);
    EXPECT_EQ(nullptr, image);
}

TEST_F(CreateImageWithoutSupportTest, givenImagesNotSupportedWhenCreateImageWithoutErrcodeRetThenNoImageCreated) {
    auto image = clCreateImage(context.get(), CL_MEM_READ_WRITE, &imageFormat, &imageDesc, nullptr, nullptr);
    EXPECT_EQ(nullptr, image);
}

struct RowPitchForImageFromBufferTest : ::testing::Test {
    cl_image_desc makeImage2dFromBufferDesc(size_t width) {
        cl_image_desc imageDesc{};
        imageDesc.image_type = CL_MEM_OBJECT_IMAGE2D;
        imageDesc.image_width = width;
        imageDesc.image_height = 100;
        imageDesc.image_row_pitch = 0;
        imageDesc.mem_object = reinterpret_cast<cl_mem>(0x1); // non-null; never dereferenced
        return imageDesc;
    }

    cl_image_format imageFormat{CL_R, CL_UNORM_INT8};
};

TEST_F(RowPitchForImageFromBufferTest, givenImage2dFromBufferWithSingleByteElementAndZeroRowPitchThenPitchIsContiguous) {
    auto imageDesc = makeImage2dFromBufferDesc(64);
    imageFormat.image_channel_data_type = CL_UNORM_INT8;
    EXPECT_EQ(64u, Image::getRowPitchForImageFromBuffer(CL_MEM_READ_WRITE, &imageFormat, &imageDesc));
}

TEST_F(RowPitchForImageFromBufferTest, givenImage2dFromBufferWithMultiByteElementAndZeroRowPitchThenPitchIsContiguous) {
    auto imageDesc = makeImage2dFromBufferDesc(64);
    imageFormat.image_channel_data_type = CL_UNORM_INT16;
    EXPECT_EQ(128u, Image::getRowPitchForImageFromBuffer(CL_MEM_READ_WRITE, &imageFormat, &imageDesc));
}

TEST_F(RowPitchForImageFromBufferTest, givenExplicitRowPitchThenItIsHonored) {
    auto imageDesc = makeImage2dFromBufferDesc(64);
    imageDesc.image_row_pitch = 256;
    EXPECT_EQ(256u, Image::getRowPitchForImageFromBuffer(CL_MEM_READ_WRITE, &imageFormat, &imageDesc));
}

TEST_F(RowPitchForImageFromBufferTest, given1dBufferImageWithZeroRowPitchThenPitchIsContiguous) {
    auto imageDesc = makeImage2dFromBufferDesc(64);
    imageDesc.image_type = CL_MEM_OBJECT_IMAGE1D_BUFFER;
    EXPECT_EQ(64u, Image::getRowPitchForImageFromBuffer(CL_MEM_READ_WRITE, &imageFormat, &imageDesc));
}

TEST_F(RowPitchForImageFromBufferTest, givenNoBackingBufferThenRowPitchIsNotComputed) {
    auto imageDesc = makeImage2dFromBufferDesc(64);
    imageDesc.mem_object = nullptr;
    EXPECT_EQ(0u, Image::getRowPitchForImageFromBuffer(CL_MEM_READ_WRITE, &imageFormat, &imageDesc));
}

struct CapturingImageL0Context : public L0::ult::ContextStubMock {
    using L0::Context::devices;

    ze_result_t createImage(ze_device_handle_t hDevice, const ze_image_desc_t *desc, ze_image_handle_t *phImage) override {
        createImageCalled = true;
        capturedWidth = desc->width;
        for (auto *base = reinterpret_cast<const ze_base_desc_t *>(desc->pNext); base != nullptr;
             base = reinterpret_cast<const ze_base_desc_t *>(base->pNext)) {
            if (base->stype == ZE_STRUCTURE_TYPE_CUSTOM_PITCH_EXP_DESC) {
                capturedRowPitch = reinterpret_cast<const ze_custom_pitch_exp_desc_t *>(base)->rowPitch;
            }
        }
        *phImage = nullptr; // null handle -> Image destructor skips zeImageDestroy
        return createImageResult;
    }

    bool createImageCalled = false;
    uint64_t capturedWidth = 0;
    size_t capturedRowPitch = 0;
    ze_result_t createImageResult = ZE_RESULT_SUCCESS;
};

struct CreateImageFromBufferWiringTest : LeoMemObjApiFixture {
    void SetUp() override {
        LeoMemObjApiFixture::SetUp();
        setSupportsImages(true);
    }
};

TEST_F(CreateImageFromBufferWiringTest, givenImage2dFromBufferWithZeroRowPitchWhenCreateImageThenContiguousCustomPitchPassedToLevelZero) {
    CapturingImageL0Context mockL0Context{};
    mockL0Context.devices[device->getRootDeviceIndex()] = device->getL0Handle();

    cl_device_id clDeviceId = device;
    auto leoContext = std::make_unique<Context>(nullptr, mockL0Context.toHandle(), 1, &clDeviceId, true);

    const size_t width = 64;
    const size_t height = 100;
    MemoryProperties bufferProperties{};
    uint64_t dummyBufferStorage = 0;
    Buffer buffer(leoContext.get(), bufferProperties, CL_MEM_READ_WRITE, &dummyBufferStorage, nullptr, width * height, true);

    cl_image_format imageFormat{CL_R, CL_UNORM_INT8};
    cl_image_desc imageDesc{};
    imageDesc.image_type = CL_MEM_OBJECT_IMAGE2D;
    imageDesc.image_width = width;
    imageDesc.image_height = height;
    imageDesc.image_row_pitch = 0;
    imageDesc.mem_object = static_cast<cl_mem>(&buffer);

    cl_int retVal = CL_SUCCESS;
    auto image = clCreateImage(leoContext.get(), CL_MEM_READ_WRITE, &imageFormat, &imageDesc, nullptr, &retVal);
    EXPECT_EQ(CL_SUCCESS, retVal);
    ASSERT_NE(nullptr, image);

    EXPECT_TRUE(mockL0Context.createImageCalled);
    EXPECT_EQ(width * 1u, mockL0Context.capturedRowPitch);

    clReleaseMemObject(image);
}

TEST_F(CreateImageFromBufferWiringTest, givenImage1dBufferFromBufferWhenCreateImageThenParentBufferIsRetainedWithoutChangingItsApiRefCount) {
    CapturingImageL0Context mockL0Context{};
    mockL0Context.devices[device->getRootDeviceIndex()] = device->getL0Handle();

    cl_device_id clDeviceId = device;
    auto leoContext = std::make_unique<Context>(nullptr, mockL0Context.toHandle(), 1, &clDeviceId, true);

    const size_t width = 64;
    const size_t elementSize = 4;
    MemoryProperties bufferProperties{};
    uint64_t dummyBufferStorage = 0;
    Buffer buffer(leoContext.get(), bufferProperties, CL_MEM_READ_WRITE, &dummyBufferStorage, nullptr, width * elementSize, true);
    const auto refCountWithoutImage = buffer.getRefInternalCount();

    cl_image_format imageFormat{CL_RGBA, CL_SIGNED_INT8};
    cl_image_desc imageDesc{};
    imageDesc.image_type = CL_MEM_OBJECT_IMAGE1D_BUFFER;
    imageDesc.image_width = width;
    imageDesc.mem_object = static_cast<cl_mem>(&buffer);

    cl_int retVal = CL_SUCCESS;
    auto image = clCreateImage(leoContext.get(), CL_MEM_READ_WRITE, &imageFormat, &imageDesc, nullptr, &retVal);
    ASSERT_EQ(CL_SUCCESS, retVal);
    ASSERT_NE(nullptr, image);

    EXPECT_EQ(refCountWithoutImage + 1, buffer.getRefInternalCount());

    cl_uint bufferApiRefCount = 0;
    EXPECT_EQ(CL_SUCCESS, clGetMemObjectInfo(static_cast<cl_mem>(&buffer), CL_MEM_REFERENCE_COUNT,
                                             sizeof(bufferApiRefCount), &bufferApiRefCount, nullptr));
    EXPECT_EQ(1u, bufferApiRefCount);

    clReleaseMemObject(image);
    EXPECT_EQ(refCountWithoutImage, buffer.getRefInternalCount());
}

TEST_F(CreateImageFromBufferWiringTest, givenImage1dBufferFromBufferWhenCreateImageThenWidthInBytesPassedToLevelZero) {
    CapturingImageL0Context mockL0Context{};
    mockL0Context.devices[device->getRootDeviceIndex()] = device->getL0Handle();

    cl_device_id clDeviceId = device;
    auto leoContext = std::make_unique<Context>(nullptr, mockL0Context.toHandle(), 1, &clDeviceId, true);

    const size_t width = 64;
    const size_t elementSize = 4;
    MemoryProperties bufferProperties{};
    uint64_t dummyBufferStorage = 0;
    Buffer buffer(leoContext.get(), bufferProperties, CL_MEM_READ_WRITE, &dummyBufferStorage, nullptr, width * elementSize, true);

    cl_image_format imageFormat{CL_RGBA, CL_SIGNED_INT8};
    cl_image_desc imageDesc{};
    imageDesc.image_type = CL_MEM_OBJECT_IMAGE1D_BUFFER;
    imageDesc.image_width = width;
    imageDesc.mem_object = static_cast<cl_mem>(&buffer);

    cl_int retVal = CL_SUCCESS;
    auto image = clCreateImage(leoContext.get(), CL_MEM_READ_WRITE, &imageFormat, &imageDesc, nullptr, &retVal);
    ASSERT_EQ(CL_SUCCESS, retVal);
    ASSERT_NE(nullptr, image);

    EXPECT_TRUE(mockL0Context.createImageCalled);
    EXPECT_EQ(width * elementSize, mockL0Context.capturedWidth);

    clReleaseMemObject(image);
}

TEST_F(CreateImageFromBufferWiringTest, givenImage1dBufferFromBufferWithFormatNotSupportedForFlagsWhenCreateImageThenImageFormatNotSupportedIsReturnedAndLevelZeroImageIsNotCreated) {
    CapturingImageL0Context mockL0Context{};
    mockL0Context.devices[device->getRootDeviceIndex()] = device->getL0Handle();

    cl_device_id clDeviceId = device;
    auto leoContext = std::make_unique<Context>(nullptr, mockL0Context.toHandle(), 1, &clDeviceId, true);

    const size_t width = 64;
    const size_t elementSize = 4;
    MemoryProperties bufferProperties{};
    uint64_t dummyBufferStorage = 0;
    Buffer buffer(leoContext.get(), bufferProperties, CL_MEM_READ_WRITE, &dummyBufferStorage, nullptr, width * elementSize, true);
    const auto refCountWithoutImage = buffer.getRefInternalCount();

    const cl_image_format imageFormat{CL_sRGBA, CL_UNORM_INT8};
    ASSERT_EQ(nullptr, Image::getSurfaceFormatFromTable(CL_MEM_READ_WRITE, &imageFormat));

    cl_image_desc imageDesc{};
    imageDesc.image_type = CL_MEM_OBJECT_IMAGE1D_BUFFER;
    imageDesc.image_width = width;
    imageDesc.mem_object = static_cast<cl_mem>(&buffer);

    cl_int retVal = CL_SUCCESS;
    const auto image = clCreateImage(leoContext.get(), CL_MEM_READ_WRITE, &imageFormat, &imageDesc, nullptr, &retVal);
    EXPECT_EQ(CL_IMAGE_FORMAT_NOT_SUPPORTED, retVal);
    EXPECT_EQ(nullptr, image);
    EXPECT_FALSE(mockL0Context.createImageCalled);
    EXPECT_EQ(refCountWithoutImage, buffer.getRefInternalCount());

    if (image != nullptr) {
        clReleaseMemObject(image);
    }
}

TEST_F(CreateImageFromBufferWiringTest, givenImage1dBufferWithoutAccessFlagsFromReadOnlyBufferWhenCreateImageWithReadOnlyFormatThenImageIsCreatedWithWidthInBytes) {
    CapturingImageL0Context mockL0Context{};
    mockL0Context.devices[device->getRootDeviceIndex()] = device->getL0Handle();

    cl_device_id clDeviceId = device;
    auto leoContext = std::make_unique<Context>(nullptr, mockL0Context.toHandle(), 1, &clDeviceId, true);

    const size_t width = 64;
    const size_t elementSize = 4;
    MemoryProperties bufferProperties{};
    uint64_t dummyBufferStorage = 0;
    Buffer buffer(leoContext.get(), bufferProperties, CL_MEM_READ_ONLY, &dummyBufferStorage, nullptr, width * elementSize, true);

    const cl_image_format imageFormat{CL_sRGBA, CL_UNORM_INT8};
    ASSERT_EQ(nullptr, Image::getSurfaceFormatFromTable(0, &imageFormat));

    cl_image_desc imageDesc{};
    imageDesc.image_type = CL_MEM_OBJECT_IMAGE1D_BUFFER;
    imageDesc.image_width = width;
    imageDesc.mem_object = static_cast<cl_mem>(&buffer);

    cl_int retVal = CL_SUCCESS;
    auto image = clCreateImage(leoContext.get(), 0, &imageFormat, &imageDesc, nullptr, &retVal);
    ASSERT_EQ(CL_SUCCESS, retVal);
    ASSERT_NE(nullptr, image);

    EXPECT_TRUE(mockL0Context.createImageCalled);
    EXPECT_EQ(width * elementSize, mockL0Context.capturedWidth);

    clReleaseMemObject(image);
}

TEST_F(CreateImageFromBufferWiringTest, givenImage1dBufferWithoutMemObjectWhenCreateImageThenInvalidImageDescriptorIsReturnedAndLevelZeroImageIsNotCreated) {
    CapturingImageL0Context mockL0Context{};
    mockL0Context.devices[device->getRootDeviceIndex()] = device->getL0Handle();

    cl_device_id clDeviceId = device;
    auto leoContext = std::make_unique<Context>(nullptr, mockL0Context.toHandle(), 1, &clDeviceId, true);

    const cl_image_format imageFormat{CL_RGBA, CL_UNORM_INT8};
    cl_image_desc imageDesc{};
    imageDesc.image_type = CL_MEM_OBJECT_IMAGE1D_BUFFER;
    imageDesc.image_width = 64;

    cl_int retVal = CL_SUCCESS;
    const auto image = clCreateImage(leoContext.get(), CL_MEM_READ_WRITE, &imageFormat, &imageDesc, nullptr, &retVal);
    EXPECT_EQ(CL_INVALID_IMAGE_DESCRIPTOR, retVal);
    EXPECT_EQ(nullptr, image);
    EXPECT_FALSE(mockL0Context.createImageCalled);

    if (image != nullptr) {
        clReleaseMemObject(image);
    }
}

TEST_F(CreateImageFromBufferWiringTest, givenImage1dBufferWithMemObjectThatIsNotMemoryObjectWhenCreateImageThenInvalidImageDescriptorIsReturnedAndLevelZeroImageIsNotCreated) {
    CapturingImageL0Context mockL0Context{};
    mockL0Context.devices[device->getRootDeviceIndex()] = device->getL0Handle();

    cl_device_id clDeviceId = device;
    auto leoContext = std::make_unique<Context>(nullptr, mockL0Context.toHandle(), 1, &clDeviceId, true);

    const cl_image_format imageFormat{CL_RGBA, CL_UNORM_INT8};
    cl_image_desc imageDesc{};
    imageDesc.image_type = CL_MEM_OBJECT_IMAGE1D_BUFFER;
    imageDesc.image_width = 64;
    imageDesc.mem_object = reinterpret_cast<cl_mem>(static_cast<cl_context>(leoContext.get()));

    cl_int retVal = CL_SUCCESS;
    const auto image = clCreateImage(leoContext.get(), CL_MEM_READ_WRITE, &imageFormat, &imageDesc, nullptr, &retVal);
    EXPECT_EQ(CL_INVALID_IMAGE_DESCRIPTOR, retVal);
    EXPECT_EQ(nullptr, image);
    EXPECT_FALSE(mockL0Context.createImageCalled);

    if (image != nullptr) {
        clReleaseMemObject(image);
    }
}

TEST_F(CreateImageFromBufferWiringTest, givenImage2dFromBufferWhenCreateImageThenParentBufferIsRetained) {
    CapturingImageL0Context mockL0Context{};
    mockL0Context.devices[device->getRootDeviceIndex()] = device->getL0Handle();

    cl_device_id clDeviceId = device;
    auto leoContext = std::make_unique<Context>(nullptr, mockL0Context.toHandle(), 1, &clDeviceId, true);

    const size_t width = 64;
    const size_t height = 100;
    MemoryProperties bufferProperties{};
    uint64_t dummyBufferStorage = 0;
    Buffer buffer(leoContext.get(), bufferProperties, CL_MEM_READ_WRITE, &dummyBufferStorage, nullptr, width * height, true);
    const auto refCountWithoutImage = buffer.getRefInternalCount();

    cl_image_format imageFormat{CL_R, CL_UNORM_INT8};
    cl_image_desc imageDesc{};
    imageDesc.image_type = CL_MEM_OBJECT_IMAGE2D;
    imageDesc.image_width = width;
    imageDesc.image_height = height;
    imageDesc.mem_object = static_cast<cl_mem>(&buffer);

    cl_int retVal = CL_SUCCESS;
    auto image = clCreateImage(leoContext.get(), CL_MEM_READ_WRITE, &imageFormat, &imageDesc, nullptr, &retVal);
    ASSERT_EQ(CL_SUCCESS, retVal);
    ASSERT_NE(nullptr, image);

    EXPECT_EQ(refCountWithoutImage + 1, buffer.getRefInternalCount());

    clReleaseMemObject(image);
    EXPECT_EQ(refCountWithoutImage, buffer.getRefInternalCount());
}

struct CreateImageValidationTest : LeoMemObjApiFixture {
    void SetUp() override {
        LeoMemObjApiFixture::SetUp();
        setSupportsImages(true);
        mockL0Context.devices[device->getRootDeviceIndex()] = device->getL0Handle();
        cl_device_id clDeviceId = device;
        leoContext = std::make_unique<Context>(nullptr, mockL0Context.toHandle(), 1, &clDeviceId, true);
        imageDesc.image_type = CL_MEM_OBJECT_IMAGE2D;
        imageDesc.image_width = 4;
        imageDesc.image_height = 4;
    }

    void TearDown() override {
        leoContext.reset();
        LeoMemObjApiFixture::TearDown();
    }

    cl_mem createImage(cl_mem_flags flags, void *hostPtr = nullptr) {
        return clCreateImage(leoContext.get(), flags, &imageFormat, &imageDesc, hostPtr, &retVal);
    }

    CapturingImageL0Context mockL0Context{};
    std::unique_ptr<Context> leoContext;
    cl_image_format imageFormat{CL_RGBA, CL_UNORM_INT8};
    cl_image_desc imageDesc{};
    cl_int retVal = CL_SUCCESS;
};

TEST_F(CreateImageValidationTest, givenPackedYuvFormatWithUnsupportedChannelTypeWhenCreateImageThenInvalidImageFormatDescriptorReturned) {
    imageFormat = {CL_YUYV_INTEL, CL_UNSIGNED_INT16};
    EXPECT_EQ(nullptr, createImage(CL_MEM_READ_ONLY));
    EXPECT_EQ(CL_INVALID_IMAGE_FORMAT_DESCRIPTOR, retVal);
}

TEST_F(CreateImageValidationTest, givenZeroWidthWhenCreateImageThenInvalidImageDescriptorReturnedAndLevelZeroNotReached) {
    imageDesc.image_width = 0;
    EXPECT_EQ(nullptr, createImage(CL_MEM_READ_ONLY));
    EXPECT_EQ(CL_INVALID_IMAGE_DESCRIPTOR, retVal);
    EXPECT_FALSE(mockL0Context.createImageCalled);
}

TEST_F(CreateImageValidationTest, givenZeroHeightWhenCreateImageThenInvalidImageDescriptorReturned) {
    imageDesc.image_height = 0;
    EXPECT_EQ(nullptr, createImage(CL_MEM_READ_ONLY));
    EXPECT_EQ(CL_INVALID_IMAGE_DESCRIPTOR, retVal);
}

TEST_F(CreateImageValidationTest, givenWidthExceedingDeviceLimitWhenCreateImageThenInvalidImageSizeReturned) {
    imageDesc.image_width = device->getSharedDeviceInfo().image2DMaxWidth + 1;
    EXPECT_EQ(nullptr, createImage(CL_MEM_READ_ONLY));
    EXPECT_EQ(CL_INVALID_IMAGE_SIZE, retVal);
}

TEST_F(CreateImageValidationTest, givenHeightExceedingDeviceLimitWhenCreateImageThenInvalidImageSizeReturned) {
    imageDesc.image_height = device->getSharedDeviceInfo().image2DMaxHeight + 1;
    EXPECT_EQ(nullptr, createImage(CL_MEM_READ_ONLY));
    EXPECT_EQ(CL_INVALID_IMAGE_SIZE, retVal);
}

TEST_F(CreateImageValidationTest, givenPackedYuvFormatWithOddWidthWhenCreateImageThenInvalidImageDescriptorReturned) {
    imageFormat = {CL_YUYV_INTEL, CL_UNORM_INT8};
    imageDesc.image_width = 7;
    EXPECT_EQ(nullptr, createImage(CL_MEM_READ_ONLY));
    EXPECT_EQ(CL_INVALID_IMAGE_DESCRIPTOR, retVal);
}

TEST_F(CreateImageValidationTest, givenPackedYuvFormatWithoutReadOnlyFlagWhenCreateImageThenInvalidValueReturned) {
    imageFormat = {CL_YUYV_INTEL, CL_UNORM_INT8};
    EXPECT_EQ(nullptr, createImage(CL_MEM_READ_WRITE));
    EXPECT_EQ(CL_INVALID_VALUE, retVal);
}

TEST_F(CreateImageValidationTest, givenRowPitchWithoutHostPtrWhenCreateImageThenInvalidImageDescriptorReturned) {
    imageDesc.image_row_pitch = 64;
    EXPECT_EQ(nullptr, createImage(CL_MEM_READ_ONLY));
    EXPECT_EQ(CL_INVALID_IMAGE_DESCRIPTOR, retVal);
}

TEST_F(CreateImageValidationTest, givenRowPitchNotMultipleOfElementSizeWhenCreateImageThenInvalidImageDescriptorReturned) {
    imageFormat = {CL_YUYV_INTEL, CL_UNORM_INT8};
    std::vector<uint8_t> hostMemory(1024, 0);
    imageDesc.image_row_pitch = 9;
    EXPECT_EQ(nullptr, createImage(CL_MEM_READ_ONLY | CL_MEM_COPY_HOST_PTR, hostMemory.data()));
    EXPECT_EQ(CL_INVALID_IMAGE_DESCRIPTOR, retVal);
}

TEST_F(CreateImageValidationTest, givenRowPitchSmallerThanRowSizeWhenCreateImageThenInvalidImageDescriptorReturned) {
    std::vector<uint8_t> hostMemory(1024, 0);
    imageDesc.image_row_pitch = 4;
    EXPECT_EQ(nullptr, createImage(CL_MEM_READ_ONLY | CL_MEM_COPY_HOST_PTR, hostMemory.data()));
    EXPECT_EQ(CL_INVALID_IMAGE_DESCRIPTOR, retVal);
}

TEST_F(CreateImageValidationTest, givenPlanarYuvFormatWithoutHostNoAccessFlagWhenCreateImageThenInvalidValueReturned) {
    imageFormat = {CL_NV12_INTEL, CL_UNORM_INT8};
    EXPECT_EQ(nullptr, createImage(CL_MEM_READ_ONLY));
    EXPECT_EQ(CL_INVALID_VALUE, retVal);
}

TEST_F(CreateImageValidationTest, givenPlanarYuvFormatWithWidthNotMultipleOfFourWhenCreateImageThenInvalidImageDescriptorReturned) {
    imageFormat = {CL_NV12_INTEL, CL_UNORM_INT8};
    imageDesc.image_width = 7;
    imageDesc.image_height = 8;
    EXPECT_EQ(nullptr, createImage(CL_MEM_READ_ONLY | CL_MEM_HOST_NO_ACCESS));
    EXPECT_EQ(CL_INVALID_IMAGE_DESCRIPTOR, retVal);
}

TEST_F(CreateImageValidationTest, givenPlanarYuvFormatWithHeightNotMultipleOfFourWhenCreateImageThenInvalidImageDescriptorReturned) {
    imageFormat = {CL_NV12_INTEL, CL_UNORM_INT8};
    imageDesc.image_width = 16;
    imageDesc.image_height = 17;
    EXPECT_EQ(nullptr, createImage(CL_MEM_READ_ONLY | CL_MEM_HOST_NO_ACCESS));
    EXPECT_EQ(CL_INVALID_IMAGE_DESCRIPTOR, retVal);
}

TEST_F(CreateImageValidationTest, givenPlanarYuvFormatExceedingPlanarYuvLimitWhenCreateImageThenInvalidImageSizeReturned) {
    imageFormat = {CL_NV12_INTEL, CL_UNORM_INT8};
    imageDesc.image_width = 4;
    imageDesc.image_height = static_cast<size_t>(device->getDeviceInfo().planarYuvMaxHeight) + 4;
    EXPECT_EQ(nullptr, createImage(CL_MEM_READ_ONLY | CL_MEM_HOST_NO_ACCESS));
    EXPECT_EQ(CL_INVALID_IMAGE_SIZE, retVal);
}

TEST_F(CreateImageValidationTest, givenPlaneImageWithAccessFlagsConflictingWithParentWhenCreateImageThenInvalidValueReturned) {
    imageFormat = {CL_NV12_INTEL, CL_UNORM_INT8};
    imageDesc.image_width = 8;
    imageDesc.image_height = 8;
    auto parent = createImage(CL_MEM_READ_ONLY | CL_MEM_HOST_NO_ACCESS);
    ASSERT_EQ(CL_SUCCESS, retVal);
    ASSERT_NE(nullptr, parent);

    // A plane of a read only parent cannot be made writable.
    imageFormat = {CL_R, CL_UNORM_INT8};
    imageDesc = {};
    imageDesc.image_type = CL_MEM_OBJECT_IMAGE2D;
    imageDesc.mem_object = parent;

    EXPECT_EQ(nullptr, createImage(CL_MEM_WRITE_ONLY));
    EXPECT_EQ(CL_INVALID_VALUE, retVal);

    EXPECT_EQ(nullptr, createImage(CL_MEM_READ_WRITE));
    EXPECT_EQ(CL_INVALID_VALUE, retVal);

    // Host pointer flags are never allowed on an image created from another mem object.
    EXPECT_EQ(nullptr, createImage(CL_MEM_READ_ONLY | CL_MEM_ALLOC_HOST_PTR));
    EXPECT_EQ(CL_INVALID_VALUE, retVal);

    // A plane of a host-no-access parent cannot widen host access.
    EXPECT_EQ(nullptr, createImage(CL_MEM_HOST_READ_ONLY));
    EXPECT_EQ(CL_INVALID_VALUE, retVal);

    clReleaseMemObject(parent);
}

TEST_F(CreateImageValidationTest, givenValidPlanarYuvDescriptorWhenCreateImageThenImageIsCreated) {
    imageFormat = {CL_NV12_INTEL, CL_UNORM_INT8};
    imageDesc.image_width = 64;
    imageDesc.image_height = 32;

    auto image = createImage(CL_MEM_READ_ONLY | CL_MEM_HOST_NO_ACCESS);
    EXPECT_EQ(CL_SUCCESS, retVal);
    ASSERT_NE(nullptr, image);
    EXPECT_TRUE(mockL0Context.createImageCalled);

    clReleaseMemObject(image);
}

TEST_F(CreateImageValidationTest, givenValidPackedYuvDescriptorWhenCreateImageThenImageIsCreated) {
    imageFormat = {CL_YUYV_INTEL, CL_UNORM_INT8};
    imageDesc.image_width = 64;
    imageDesc.image_height = 32;

    auto image = createImage(CL_MEM_READ_ONLY);
    EXPECT_EQ(CL_SUCCESS, retVal);
    ASSERT_NE(nullptr, image);
    EXPECT_TRUE(mockL0Context.createImageCalled);

    clReleaseMemObject(image);
}

TEST_F(CreateImageValidationTest, givenLegalAndHardwareBackedFormatsWhenCreateImageThenImageIsCreated) {
    const cl_image_format formats[] = {
        {CL_R, CL_FLOAT},
        {CL_INTENSITY, CL_UNORM_INT8},
        {CL_BGRA, CL_UNORM_INT8},
        {CL_sRGBA, CL_UNORM_INT8}};

    for (const auto &format : formats) {
        imageFormat = format;
        auto image = createImage(CL_MEM_READ_ONLY);
        EXPECT_EQ(CL_SUCCESS, retVal) << "channel order " << format.image_channel_order;
        ASSERT_NE(nullptr, image) << "channel order " << format.image_channel_order;
        clReleaseMemObject(image);
    }
}

TEST_F(CreateImageValidationTest, givenLegalFormatWithoutHardwareSupportWhenCreateImageThenFormatNotSupportedReturned) {
    const cl_image_format formats[] = {
        {CL_RGB, CL_UNORM_SHORT_565},
        {CL_Rx, CL_UNORM_INT8}};

    for (const auto &format : formats) {
        imageFormat = format;
        EXPECT_EQ(nullptr, createImage(CL_MEM_READ_ONLY));
        EXPECT_EQ(CL_IMAGE_FORMAT_NOT_SUPPORTED, retVal) << "channel order " << format.image_channel_order;
    }
}

TEST_F(CreateImageValidationTest, givenLevelZeroImageCreationFailureWhenCreateImageThenNoImageIsReturnedAndErrorIsPropagated) {
    mockL0Context.createImageResult = ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY;
    EXPECT_EQ(nullptr, createImage(CL_MEM_READ_ONLY));
    EXPECT_EQ(CL_OUT_OF_RESOURCES, retVal);
    EXPECT_TRUE(mockL0Context.createImageCalled);
}

TEST_F(CreateImageValidationTest, givenIllegalChannelOrderAndDataTypeCombinationWhenCreateImageThenInvalidImageFormatDescriptorReturned) {
    const cl_image_format formats[] = {
        {CL_INTENSITY, CL_SIGNED_INT8},
        {CL_LUMINANCE, CL_UNSIGNED_INT32},
        {CL_RGB, CL_FLOAT},
        {CL_BGRA, CL_UNORM_INT16},
        {CL_sRGB, CL_UNORM_INT16},
        {CL_DEPTH, CL_UNORM_INT8},
        {CL_DEPTH_STENCIL, CL_UNORM_INT16},
        {CL_NV12_INTEL, CL_HALF_FLOAT},
        {0, CL_UNORM_INT8}};

    for (const auto &format : formats) {
        imageFormat = format;
        EXPECT_EQ(nullptr, createImage(CL_MEM_READ_ONLY));
        EXPECT_EQ(CL_INVALID_IMAGE_FORMAT_DESCRIPTOR, retVal)
            << "channel order " << format.image_channel_order
            << ", data type " << format.image_channel_data_type;
    }
}

TEST_F(CreateImageValidationTest, givenNullImageFormatWhenCreateImageThenInvalidImageFormatDescriptorReturned) {
    retVal = CL_SUCCESS;
    EXPECT_EQ(nullptr, clCreateImage(leoContext.get(), CL_MEM_READ_ONLY, nullptr, &imageDesc, nullptr, &retVal));
    EXPECT_EQ(CL_INVALID_IMAGE_FORMAT_DESCRIPTOR, retVal);
    EXPECT_FALSE(mockL0Context.createImageCalled);
}

TEST_F(CreateImageValidationTest, givenNullImageDescriptorWhenCreateImageThenInvalidImageDescriptorReturned) {
    retVal = CL_SUCCESS;
    EXPECT_EQ(nullptr, clCreateImage(leoContext.get(), CL_MEM_READ_ONLY, &imageFormat, nullptr, nullptr, &retVal));
    EXPECT_EQ(CL_INVALID_IMAGE_DESCRIPTOR, retVal);
    EXPECT_FALSE(mockL0Context.createImageCalled);
}

TEST_F(CreateImageValidationTest, givenHostPtrFlagWithoutHostPtrWhenCreateImageThenInvalidHostPtrReturned) {
    EXPECT_EQ(nullptr, createImage(CL_MEM_READ_ONLY | CL_MEM_COPY_HOST_PTR, nullptr));
    EXPECT_EQ(CL_INVALID_HOST_PTR, retVal);
    EXPECT_FALSE(mockL0Context.createImageCalled);

    EXPECT_EQ(nullptr, createImage(CL_MEM_READ_ONLY | CL_MEM_USE_HOST_PTR, nullptr));
    EXPECT_EQ(CL_INVALID_HOST_PTR, retVal);
    EXPECT_FALSE(mockL0Context.createImageCalled);
}

TEST_F(CreateImageValidationTest, givenPlanarYuvFormatWithCopyHostPtrFlagAndNoHostPtrWhenCreateImageThenInvalidHostPtrReturnedBeforeAnyPlaneIsWritten) {
    // Without this check the UV plane write offsets a null host pointer and hands the result to
    // Level Zero, which cannot reject it as null.
    imageFormat = {CL_NV12_INTEL, CL_UNORM_INT8};
    imageDesc.image_width = 64;
    imageDesc.image_height = 32;

    EXPECT_EQ(nullptr, createImage(CL_MEM_READ_ONLY | CL_MEM_HOST_NO_ACCESS | CL_MEM_COPY_HOST_PTR, nullptr));
    EXPECT_EQ(CL_INVALID_HOST_PTR, retVal);
    EXPECT_FALSE(mockL0Context.createImageCalled);
}

TEST_F(CreateImageValidationTest, givenHostPtrWithoutHostPtrFlagWhenCreateImageThenInvalidHostPtrReturned) {
    std::vector<uint8_t> hostMemory(1024, 0);
    EXPECT_EQ(nullptr, createImage(CL_MEM_READ_ONLY, hostMemory.data()));
    EXPECT_EQ(CL_INVALID_HOST_PTR, retVal);
    EXPECT_FALSE(mockL0Context.createImageCalled);
}

TEST_F(CreateImageValidationTest, givenUnsupportedPropertyWhenCreateImageWithPropertiesThenInvalidPropertyReturned) {
    const cl_mem_properties properties[] = {CL_MEM_FLAGS, CL_MEM_READ_ONLY | CL_MEM_WRITE_ONLY, 0};
    retVal = CL_SUCCESS;
    EXPECT_EQ(nullptr, clCreateImageWithProperties(leoContext.get(), properties, CL_MEM_READ_ONLY,
                                                   &imageFormat, &imageDesc, nullptr, &retVal));
    EXPECT_EQ(CL_INVALID_PROPERTY, retVal);
    EXPECT_FALSE(mockL0Context.createImageCalled);
}

TEST_F(CreateImageValidationTest, givenExternalMemoryHandleWhenCreateImageWithPropertiesThenInvalidPropertyReturned) {
    const cl_mem_properties properties[] = {CL_EXTERNAL_MEMORY_HANDLE_DMA_BUF_KHR, 0x10, 0};
    retVal = CL_SUCCESS;
    EXPECT_EQ(nullptr, clCreateImageWithProperties(leoContext.get(), properties, CL_MEM_READ_ONLY,
                                                   &imageFormat, &imageDesc, nullptr, &retVal));
    EXPECT_EQ(CL_INVALID_PROPERTY, retVal);
    EXPECT_FALSE(mockL0Context.createImageCalled);
}

struct CreateImageFromBufferValidationTest : CreateImageValidationTest {
    void SetUp() override {
        CreateImageValidationTest::SetUp();
        parentBuffer = std::make_unique<Buffer>(leoContext.get(), bufferProperties, CL_MEM_READ_WRITE,
                                                &dummyBufferStorage, nullptr, sizeof(dummyBufferStorage), true);
        imageDesc.mem_object = static_cast<cl_mem>(parentBuffer.get());
    }

    void TearDown() override {
        parentBuffer.reset();
        CreateImageValidationTest::TearDown();
    }

    MemoryProperties bufferProperties{};
    uint64_t dummyBufferStorage[64] = {};
    std::unique_ptr<Buffer> parentBuffer;
};

TEST_F(CreateImageFromBufferValidationTest, givenIllegalChannelDataTypeWhenCreateImageFromBufferThenInvalidImageFormatDescriptorReturnedAndLevelZeroNotReached) {
    // An unrecognised pair maps onto no Level Zero layout, so it must be rejected here rather than
    // reaching zeImageCreate with ZE_IMAGE_FORMAT_LAYOUT_FORCE_UINT32.
    const cl_image_format formats[] = {
        {CL_RGBA, 0xdeadbeef},
        {0xdeadbeef, CL_UNORM_INT8},
        {CL_INTENSITY, CL_SIGNED_INT8}};

    for (const auto &format : formats) {
        imageFormat = format;
        EXPECT_EQ(nullptr, createImage(CL_MEM_READ_WRITE))
            << "channel order " << format.image_channel_order
            << ", data type " << format.image_channel_data_type;
        EXPECT_EQ(CL_INVALID_IMAGE_FORMAT_DESCRIPTOR, retVal)
            << "channel order " << format.image_channel_order
            << ", data type " << format.image_channel_data_type;
        EXPECT_FALSE(mockL0Context.createImageCalled);
    }
}

TEST_F(CreateImageFromBufferValidationTest, givenLegalFormatWhenCreateImageFromBufferThenDescriptorChecksAreNotApplied) {
    // The extents come from the parent buffer, so the standalone descriptor rules must not fire.
    imageDesc.image_width = 8;
    imageDesc.image_height = 8;

    auto image = createImage(CL_MEM_READ_WRITE);
    EXPECT_EQ(CL_SUCCESS, retVal);
    ASSERT_NE(nullptr, image);
    EXPECT_TRUE(mockL0Context.createImageCalled);

    clReleaseMemObject(image);
}

using MemObjHelperTest = LeoMemObjApiFixture;

TEST_F(MemObjHelperTest, givenContextDeviceWhenValidateMemoryPropertiesForBufferThenDeviceIsAssociated) {
    auto &neoDeviceRef = context->getClDevice()->getDevice();
    auto memoryProperties = ClMemoryPropertiesHelper::createMemoryProperties(CL_MEM_READ_WRITE, 0, 0, &neoDeviceRef);

    bool valid = MemObjHelper::validateMemoryPropertiesForBuffer(memoryProperties, CL_MEM_READ_WRITE, 0, *context);
    EXPECT_TRUE(valid);
}

struct LeoNv12ImageTest : LeoMemObjApiFixture {
    void SetUp() override {
        LeoMemObjApiFixture::SetUp();
        if (!device->getHardwareInfo().capabilityTable.supportsImages) {
            GTEST_SKIP() << "Product does not support images";
        }
        cl_device_id clDevice = device;
        context = std::make_unique<Context>(nullptr, this->L0::ult::DeviceFixture::context->toHandle(), 1, &clDevice, true);
        ASSERT_EQ(CL_SUCCESS, context->initialize());
        nv12Format.image_channel_order = CL_NV12_INTEL;
        nv12Format.image_channel_data_type = CL_UNORM_INT8;
        nv12Desc.image_type = CL_MEM_OBJECT_IMAGE2D;
        nv12Desc.image_width = width;
        nv12Desc.image_height = height;
    }

    ReleaseableObjectPtr<Image> createParent() {
        cl_int err = CL_INVALID_VALUE;
        auto parent = clUniquePtr(castToObject<Image>(clCreateImage(context.get(),
                                                                    CL_MEM_READ_ONLY | CL_MEM_HOST_NO_ACCESS | CL_MEM_ACCESS_FLAGS_UNRESTRICTED_INTEL,
                                                                    &nv12Format, &nv12Desc, nullptr, &err)));
        EXPECT_EQ(CL_SUCCESS, err);
        return parent;
    }

    ReleaseableObjectPtr<Image> createPlane(cl_mem parent, cl_channel_order order, size_t planeIndex, cl_int *err) {
        cl_image_format planeFormat{};
        planeFormat.image_channel_order = order;
        planeFormat.image_channel_data_type = CL_UNORM_INT8;
        cl_image_desc planeDesc{};
        planeDesc.image_type = CL_MEM_OBJECT_IMAGE2D;
        planeDesc.mem_object = parent;
        planeDesc.image_depth = planeIndex;
        return clUniquePtr(castToObject<Image>(clCreateImage(context.get(), CL_MEM_READ_WRITE, &planeFormat, &planeDesc, nullptr, err)));
    }

    static constexpr size_t width = 16;
    static constexpr size_t height = 16;
    cl_image_format nv12Format{};
    cl_image_desc nv12Desc{};
};

TEST_F(LeoNv12ImageTest, givenNV12FormatWhenCreatingParentImageThenImageIsCreated) {
    auto parent = createParent();
    ASSERT_NE(nullptr, parent);
}

TEST_F(LeoNv12ImageTest, givenNV12ParentWhenExtractingYPlaneThenDimensionsMatchParentAndParentIsAssociated) {
    auto parent = createParent();
    ASSERT_NE(nullptr, parent);

    cl_int err = CL_INVALID_VALUE;
    auto yPlane = createPlane(parent.get(), CL_R, 0, &err);
    ASSERT_EQ(CL_SUCCESS, err);
    ASSERT_NE(nullptr, yPlane);

    size_t planeWidth = 0;
    size_t planeHeight = 0;
    EXPECT_EQ(CL_SUCCESS, clGetImageInfo(yPlane.get(), CL_IMAGE_WIDTH, sizeof(planeWidth), &planeWidth, nullptr));
    EXPECT_EQ(CL_SUCCESS, clGetImageInfo(yPlane.get(), CL_IMAGE_HEIGHT, sizeof(planeHeight), &planeHeight, nullptr));
    EXPECT_EQ(width, planeWidth);
    EXPECT_EQ(height, planeHeight);

    cl_mem associated = nullptr;
    EXPECT_EQ(CL_SUCCESS, clGetMemObjectInfo(yPlane.get(), CL_MEM_ASSOCIATED_MEMOBJECT, sizeof(associated), &associated, nullptr));
    EXPECT_EQ(static_cast<cl_mem>(parent.get()), associated);
}

TEST_F(LeoNv12ImageTest, givenImageAsMemObjectWhenCreatingImage1dBufferThenInvalidImageDescriptorIsReturnedAndParentIsNotRetained) {
    auto parent = createParent();
    ASSERT_NE(nullptr, parent);
    const auto parentRefCount = parent->getRefInternalCount();

    const cl_image_format imageFormat{CL_R, CL_UNORM_INT8};
    cl_image_desc imageDesc{};
    imageDesc.image_type = CL_MEM_OBJECT_IMAGE1D_BUFFER;
    imageDesc.image_width = width;
    imageDesc.mem_object = parent.get();

    cl_int err = CL_SUCCESS;
    const auto image = clUniquePtr(castToObject<Image>(clCreateImage(context.get(), CL_MEM_READ_WRITE, &imageFormat, &imageDesc, nullptr, &err)));
    EXPECT_EQ(CL_INVALID_IMAGE_DESCRIPTOR, err);
    EXPECT_EQ(nullptr, image);
    EXPECT_EQ(parentRefCount, parent->getRefInternalCount());
}

TEST_F(LeoNv12ImageTest, givenNV12ParentWhenExtractingUVPlaneThenDimensionsAreHalved) {
    auto parent = createParent();
    ASSERT_NE(nullptr, parent);

    cl_int err = CL_INVALID_VALUE;
    auto uvPlane = createPlane(parent.get(), CL_RG, 1, &err);
    ASSERT_EQ(CL_SUCCESS, err);
    ASSERT_NE(nullptr, uvPlane);

    size_t planeWidth = 0;
    size_t planeHeight = 0;
    EXPECT_EQ(CL_SUCCESS, clGetImageInfo(uvPlane.get(), CL_IMAGE_WIDTH, sizeof(planeWidth), &planeWidth, nullptr));
    EXPECT_EQ(CL_SUCCESS, clGetImageInfo(uvPlane.get(), CL_IMAGE_HEIGHT, sizeof(planeHeight), &planeHeight, nullptr));
    EXPECT_EQ(width / 2, planeWidth);
    EXPECT_EQ(height / 2, planeHeight);
}

TEST_F(LeoNv12ImageTest, givenInvalidPlaneIndexWhenExtractingPlaneThenInvalidImageDescriptorReturned) {
    auto parent = createParent();
    ASSERT_NE(nullptr, parent);

    cl_int err = CL_SUCCESS;
    auto badPlane = createPlane(parent.get(), CL_R, 2, &err);
    EXPECT_EQ(CL_INVALID_IMAGE_DESCRIPTOR, err);
    EXPECT_EQ(nullptr, badPlane);
}

TEST_F(LeoNv12ImageTest, givenParentReleasedBeforePlaneThenPlaneKeepsParentAlive) {
    auto parent = createParent();
    ASSERT_NE(nullptr, parent);

    cl_int err = CL_INVALID_VALUE;
    auto yPlane = createPlane(parent.get(), CL_R, 0, &err);
    ASSERT_EQ(CL_SUCCESS, err);
    ASSERT_NE(nullptr, yPlane);

    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(parent.release()));

    size_t planeWidth = 0;
    EXPECT_EQ(CL_SUCCESS, clGetImageInfo(yPlane.get(), CL_IMAGE_WIDTH, sizeof(planeWidth), &planeWidth, nullptr));
    EXPECT_EQ(width, planeWidth);
}

struct WhiteBoxNv12Context : public Context {
    using Context::Context;
    using Context::getInternalCmdListHandles;
    using Context::InternalCmdListType;
};

using InternalCmdListType = WhiteBoxNv12Context::InternalCmdListType;

struct LeoNv12HostPtrImageTest : LeoNv12ImageTest {
    void SetUp() override {
        LeoNv12ImageTest::SetUp();
        if (IsSkipped()) {
            return;
        }
        cl_device_id clDevice = device;
        hostPtrContext = std::make_unique<WhiteBoxNv12Context>(nullptr, this->L0::ult::DeviceFixture::context->toHandle(), 1, &clDevice, true);
        hostPtrContext->getInternalCmdListHandles(InternalCmdListType::copy)[device->getRootDeviceIndex()] = capturingCmdList.toHandle();
    }

    void TearDown() override {
        if (hostPtrContext) {
            hostPtrContext->getInternalCmdListHandles(InternalCmdListType::copy).clear();
            hostPtrContext.reset();
        }
        LeoNv12ImageTest::TearDown();
    }

    CapturingCommandList capturingCmdList{};
    std::unique_ptr<WhiteBoxNv12Context> hostPtrContext;
};

TEST_F(LeoNv12HostPtrImageTest, givenNV12ImageCreatedWithHostPtrThenYAndUVPlanesAreWritten) {
    std::vector<uint8_t> hostData((width * height * 3) / 2, 0x80);

    cl_int err = CL_INVALID_VALUE;
    auto parent = clUniquePtr(castToObject<Image>(clCreateImage(hostPtrContext.get(),
                                                                CL_MEM_READ_ONLY | CL_MEM_HOST_NO_ACCESS | CL_MEM_ACCESS_FLAGS_UNRESTRICTED_INTEL | CL_MEM_COPY_HOST_PTR,
                                                                &nv12Format, &nv12Desc, hostData.data(), &err)));
    EXPECT_EQ(CL_SUCCESS, err);
    ASSERT_NE(nullptr, parent);

    ASSERT_EQ(2u, capturingCmdList.appendImageCopyFromMemoryExtArgs.count());

    const auto &yWrite = capturingCmdList.appendImageCopyFromMemoryExtArgs[0];
    ASSERT_TRUE(yWrite.dstRegion.has_value());
    EXPECT_EQ(width, yWrite.dstRegion->width);
    EXPECT_EQ(height, yWrite.dstRegion->height);
    EXPECT_EQ(width, yWrite.srcRowPitch);
    EXPECT_EQ(static_cast<const void *>(hostData.data()), yWrite.srcptr);

    const auto &uvWrite = capturingCmdList.appendImageCopyFromMemoryExtArgs[1];
    ASSERT_TRUE(uvWrite.dstRegion.has_value());
    EXPECT_EQ(width / 2, uvWrite.dstRegion->width);
    EXPECT_EQ(height / 2, uvWrite.dstRegion->height);
    EXPECT_EQ(width, uvWrite.srcRowPitch);
    EXPECT_EQ(static_cast<const void *>(hostData.data() + width * height), uvWrite.srcptr);
}

TEST_F(LeoNv12HostPtrImageTest, givenNV12ImageCreatedWithHostPtrAndRowPitchThenUVPlaneOffsetUsesRowPitch) {
    const size_t rowPitch = width + 32;
    nv12Desc.image_row_pitch = rowPitch;
    std::vector<uint8_t> hostData(rowPitch * height * 3 / 2, 0x40);

    cl_int err = CL_INVALID_VALUE;
    auto parent = clUniquePtr(castToObject<Image>(clCreateImage(hostPtrContext.get(),
                                                                CL_MEM_READ_ONLY | CL_MEM_HOST_NO_ACCESS | CL_MEM_ACCESS_FLAGS_UNRESTRICTED_INTEL | CL_MEM_COPY_HOST_PTR,
                                                                &nv12Format, &nv12Desc, hostData.data(), &err)));
    EXPECT_EQ(CL_SUCCESS, err);
    ASSERT_NE(nullptr, parent);

    ASSERT_EQ(2u, capturingCmdList.appendImageCopyFromMemoryExtArgs.count());
    EXPECT_EQ(static_cast<uint32_t>(rowPitch), capturingCmdList.appendImageCopyFromMemoryExtArgs[0].srcRowPitch);
    EXPECT_EQ(static_cast<uint32_t>(rowPitch), capturingCmdList.appendImageCopyFromMemoryExtArgs[1].srcRowPitch);
    EXPECT_EQ(static_cast<const void *>(hostData.data() + rowPitch * height), capturingCmdList.appendImageCopyFromMemoryExtArgs[1].srcptr);
}

TEST_F(LeoNv12HostPtrImageTest, givenHostPtrCopyFailureWhenCreateImageThenNoImageIsReturnedAndErrorIsPropagated) {
    // A half written image must not escape to the caller alongside an error code.
    capturingCmdList.appendImageCopyFromMemoryExtResult = ZE_RESULT_ERROR_DEVICE_LOST;
    std::vector<uint8_t> hostData((width * height * 3) / 2, 0x80);

    cl_int err = CL_SUCCESS;
    auto parent = clCreateImage(hostPtrContext.get(),
                                CL_MEM_READ_ONLY | CL_MEM_HOST_NO_ACCESS | CL_MEM_ACCESS_FLAGS_UNRESTRICTED_INTEL | CL_MEM_COPY_HOST_PTR,
                                &nv12Format, &nv12Desc, hostData.data(), &err);

    EXPECT_EQ(nullptr, parent);
    EXPECT_EQ(CL_DEVICE_NOT_AVAILABLE, err);
    EXPECT_TRUE(capturingCmdList.appendImageCopyFromMemoryExtArgs.wasCalled());
}

TEST_F(LeoNv12HostPtrImageTest, givenInternalCopyCmdListCreationFailureWhenCreateImageWithHostPtrThenNoImageIsReturnedAndErrorIsPropagated) {
    hostPtrContext->getInternalCmdListHandles(InternalCmdListType::copy).clear();
    CommandListCreateImmediateHook createImmediateHook;
    createImmediateHook.resultToReturn = ZE_RESULT_ERROR_OUT_OF_HOST_MEMORY;
    std::vector<uint8_t> hostData((width * height * 3) / 2, 0x80);

    cl_int err = CL_SUCCESS;
    auto parent = clCreateImage(hostPtrContext.get(),
                                CL_MEM_READ_ONLY | CL_MEM_HOST_NO_ACCESS | CL_MEM_ACCESS_FLAGS_UNRESTRICTED_INTEL | CL_MEM_COPY_HOST_PTR,
                                &nv12Format, &nv12Desc, hostData.data(), &err);

    EXPECT_EQ(nullptr, parent);
    EXPECT_EQ(CL_OUT_OF_HOST_MEMORY, err);
    EXPECT_EQ(1u, createImmediateHook.requestedFlags.size());
    EXPECT_TRUE(hostPtrContext->getInternalCmdListHandles(InternalCmdListType::copy).empty());
    EXPECT_FALSE(capturingCmdList.appendImageCopyFromMemoryExtArgs.wasCalled());
}

TEST_F(LeoNv12ImageTest, givenImageWithoutHostPtrWhenCreateImageThenInternalCopyCmdListIsNotCreated) {
    CommandListCreateImmediateHook createImmediateHook;

    auto parent = createParent();
    ASSERT_NE(nullptr, parent);

    EXPECT_TRUE(createImmediateHook.requestedFlags.empty());
}

struct WhiteBoxHostPtrContext : public Context {
    using Context::Context;
    using Context::getInternalCmdListHandles;
    using Context::InternalCmdListType;
};

struct MemFreeHook {
    MemFreeHook() : memFreeBackup(&NEO::LEO::zeMemFree, &hookedMemFree) {
        activeHook = this;
    }

    ~MemFreeHook() {
        activeHook = nullptr;
    }

    static ze_result_t ZE_APICALL hookedMemFree(ze_context_handle_t hContext, void *ptr) {
        activeHook->freedPtrs.push_back(ptr);
        return ::zeMemFree(hContext, ptr);
    }

    inline static MemFreeHook *activeHook = nullptr;

    VariableBackup<decltype(NEO::LEO::zeMemFree)> memFreeBackup;
    std::vector<void *> freedPtrs;
};

struct CreateBufferWithCopyHostPtrTest : public Test<OclFixture> {
    void SetUp() override {
        Test<OclFixture>::SetUp();
        clDevice = platform->getDevices()[0].get();
        cl_device_id clDeviceId = clDevice;
        leoContext = std::make_unique<WhiteBoxHostPtrContext>(nullptr, context->toHandle(), 1, &clDeviceId, true);
        svmAllocsManager = driverHandle->getSvmAllocsManager();
    }

    void TearDown() override {
        leoContext->getInternalCmdListHandles(InternalCmdListType::copy).clear();
        leoContext.reset();
        Test<OclFixture>::TearDown();
    }

    static constexpr size_t bufferSize = 4 * MemoryConstants::megaByte;

    ClDevice *clDevice = nullptr;
    std::unique_ptr<WhiteBoxHostPtrContext> leoContext;
    SVMAllocsManager *svmAllocsManager = nullptr;
    std::vector<uint8_t> hostData = std::vector<uint8_t>(bufferSize, 0x5a);
};

TEST_F(CreateBufferWithCopyHostPtrTest, givenCopyHostPtrWhenCreatingBufferThenInternalCopyCmdListIsCreatedOnDemandAndHostDataIsCopiedWithIt) {
    CapturingCommandList capturingCmdList{};
    CommandListCreateImmediateHook createImmediateHook;
    createImmediateHook.cmdListToReturn = capturingCmdList.toHandle();
    EXPECT_TRUE(leoContext->getInternalCmdListHandles(InternalCmdListType::copy).empty());

    cl_int err = CL_INVALID_VALUE;
    auto buffer = clCreateBuffer(leoContext.get(), CL_MEM_READ_WRITE | CL_MEM_COPY_HOST_PTR, bufferSize, hostData.data(), &err);
    EXPECT_EQ(CL_SUCCESS, err);
    ASSERT_NE(nullptr, buffer);

    EXPECT_EQ(capturingCmdList.toHandle(), leoContext->getInternalCmdListHandles(InternalCmdListType::copy)[clDevice->getRootDeviceIndex()]);
    ASSERT_EQ(1u, createImmediateHook.requestedFlags.size());
    EXPECT_EQ(static_cast<ze_command_queue_flags_t>(ZE_COMMAND_QUEUE_FLAG_COPY_OFFLOAD_HINT | ZE_COMMAND_QUEUE_FLAG_IN_ORDER), createImmediateHook.requestedFlags[0]);
    ASSERT_EQ(1u, capturingCmdList.appendMemoryCopyArgs.count());
    EXPECT_EQ(castToObject<Buffer>(buffer)->getUsmPtr(), capturingCmdList.appendMemoryCopyArgs[0].dstptr);
    EXPECT_EQ(static_cast<const void *>(hostData.data()), capturingCmdList.appendMemoryCopyArgs[0].srcptr);
    EXPECT_EQ(bufferSize, capturingCmdList.appendMemoryCopyArgs[0].size);

    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(buffer));
}

TEST_F(CreateBufferWithCopyHostPtrTest, givenInternalCopyCmdListCreationFailureWhenCreatingBufferWithCopyHostPtrThenErrorIsReturnedAndAllocationIsFreed) {
    CommandListCreateImmediateHook createImmediateHook;
    createImmediateHook.resultToReturn = ZE_RESULT_ERROR_OUT_OF_HOST_MEMORY;
    MemFreeHook memFreeHook;

    cl_int err = CL_SUCCESS;
    auto buffer = clCreateBuffer(leoContext.get(), CL_MEM_READ_WRITE | CL_MEM_COPY_HOST_PTR, bufferSize, hostData.data(), &err);

    EXPECT_EQ(nullptr, buffer);
    EXPECT_EQ(CL_OUT_OF_HOST_MEMORY, err);
    ASSERT_EQ(1u, memFreeHook.freedPtrs.size());
    EXPECT_NE(nullptr, memFreeHook.freedPtrs[0]);
    EXPECT_TRUE(leoContext->getInternalCmdListHandles(InternalCmdListType::copy).empty());
}

TEST_F(CreateBufferWithCopyHostPtrTest, givenUsmHostPtrSmallerThanBufferWhenCreatingBufferWithUseHostPtrThenInvalidBufferSizeIsReturnedAndInternalCopyCmdListIsNotCreated) {
    void *usmHostPtr = nullptr;
    ze_host_mem_alloc_desc_t hostAllocDesc{ZE_STRUCTURE_TYPE_HOST_MEM_ALLOC_DESC};
    ASSERT_EQ(ZE_RESULT_SUCCESS, zeMemAllocHost(context->toHandle(), &hostAllocDesc, bufferSize, 0, &usmHostPtr));

    CommandListCreateImmediateHook createImmediateHook;
    cl_int err = CL_SUCCESS;
    auto buffer = clCreateBuffer(leoContext.get(), CL_MEM_READ_WRITE | CL_MEM_USE_HOST_PTR, 2 * bufferSize, usmHostPtr, &err);

    EXPECT_EQ(nullptr, buffer);
    EXPECT_EQ(CL_INVALID_BUFFER_SIZE, err);
    EXPECT_TRUE(createImmediateHook.requestedFlags.empty());
    EXPECT_TRUE(leoContext->getInternalCmdListHandles(InternalCmdListType::copy).empty());

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeMemFree(context->toHandle(), usmHostPtr));
}

TEST_F(CreateBufferWithCopyHostPtrTest, givenInputMemObjHandleAndInternalCopyCmdListCreationFailureWhenCreatingBufferWithCopyHostPtrThenErrorIsReturnedAndInputAllocationIsKept) {
    void *inputAllocation = nullptr;
    ze_device_mem_alloc_desc_t deviceAllocDesc{ZE_STRUCTURE_TYPE_DEVICE_MEM_ALLOC_DESC};
    ASSERT_EQ(ZE_RESULT_SUCCESS, zeMemAllocDevice(context->toHandle(), &deviceAllocDesc, bufferSize, 0, device->toHandle(), &inputAllocation));

    cl_mem_properties properties[] = {CL_MEM_L0_HANDLE_INTEL, reinterpret_cast<cl_mem_properties>(inputAllocation), 0};
    {
        CommandListCreateImmediateHook createImmediateHook;
        createImmediateHook.resultToReturn = ZE_RESULT_ERROR_OUT_OF_HOST_MEMORY;
        MemFreeHook memFreeHook;

        cl_int err = CL_SUCCESS;
        auto buffer = clCreateBufferWithProperties(leoContext.get(), properties, CL_MEM_READ_WRITE | CL_MEM_COPY_HOST_PTR, bufferSize, hostData.data(), &err);

        EXPECT_EQ(nullptr, buffer);
        EXPECT_EQ(CL_OUT_OF_HOST_MEMORY, err);
        EXPECT_TRUE(memFreeHook.freedPtrs.empty());
        EXPECT_NE(nullptr, svmAllocsManager->getSVMAlloc(inputAllocation));
    }

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeMemFree(context->toHandle(), inputAllocation));
}

struct LeoZeroCopyUseHostPtrTest : public Test<OclFixture> {
    void SetUp() override {
        Test<OclFixture>::SetUp();
        clDevice = platform->getDevices()[0].get();
        cl_device_id clDeviceId = clDevice;
        leoContext = std::make_unique<WhiteBoxHostPtrContext>(nullptr, this->L0::ult::DeviceFixture::context->toHandle(), 1, &clDeviceId, true);
        leoContext->getInternalCmdListHandles(InternalCmdListType::copy)[clDevice->getRootDeviceIndex()] = capturingCmdList.toHandle();
        svmManager = leoContext->getL0Object()->getDriverHandle()->getSvmAllocsManager();

        hostPtr = alignedMalloc(bufferSize, MemoryConstants::pageSize);
        ASSERT_NE(nullptr, hostPtr);
        setIntegratedDevice(true);
    }

    void TearDown() override {
        for (auto usmPtr : usmAllocations) {
            EXPECT_EQ(ZE_RESULT_SUCCESS, zeMemFree(this->L0::ult::DeviceFixture::context->toHandle(), usmPtr));
        }
        alignedFree(hostPtr);
        leoContext->getInternalCmdListHandles(InternalCmdListType::copy).clear();
        leoContext.reset();
        Test<OclFixture>::TearDown();
    }

    void *allocateUsm(InternalMemoryType memoryType) {
        void *usmPtr = nullptr;
        auto hContext = this->L0::ult::DeviceFixture::context->toHandle();
        ze_host_mem_alloc_desc_t hostAllocDesc{ZE_STRUCTURE_TYPE_HOST_MEM_ALLOC_DESC};
        ze_device_mem_alloc_desc_t deviceAllocDesc{ZE_STRUCTURE_TYPE_DEVICE_MEM_ALLOC_DESC};
        ze_result_t result = ZE_RESULT_ERROR_INVALID_ARGUMENT;
        if (memoryType == InternalMemoryType::hostUnifiedMemory) {
            result = zeMemAllocHost(hContext, &hostAllocDesc, bufferSize, 0, &usmPtr);
        } else if (memoryType == InternalMemoryType::deviceUnifiedMemory) {
            result = zeMemAllocDevice(hContext, &deviceAllocDesc, bufferSize, 0, device->toHandle(), &usmPtr);
        } else if (memoryType == InternalMemoryType::sharedUnifiedMemory) {
            result = zeMemAllocShared(hContext, &deviceAllocDesc, &hostAllocDesc, bufferSize, 0, device->toHandle(), &usmPtr);
        }
        EXPECT_EQ(ZE_RESULT_SUCCESS, result);
        if (usmPtr) {
            usmAllocations.push_back(usmPtr);
        }
        return usmPtr;
    }

    void setIntegratedDevice(bool integrated) {
        neoDevice->getRootDeviceEnvironment().getMutableHardwareInfo()->capabilityTable.isIntegratedDevice = integrated;
        static_cast<NEO::MockMemoryManager *>(neoDevice->getMemoryManager())->localMemorySupported[neoDevice->getRootDeviceIndex()] = !integrated;
    }

    InternalMemoryType getMemoryType(Buffer *buffer) {
        auto allocData = svmManager->getSVMAlloc(buffer->getUsmPtr());
        return allocData ? allocData->memoryType : InternalMemoryType::notSpecified;
    }

    Buffer *createBufferFromHostPtr(void *ptr, size_t size, cl_mem_flags extraFlags = 0) {
        cl_int errcode = CL_INVALID_VALUE;
        auto buffer = clCreateBuffer(leoContext.get(), CL_MEM_READ_WRITE | CL_MEM_USE_HOST_PTR | extraFlags, size, ptr, &errcode);
        EXPECT_EQ(CL_SUCCESS, errcode);
        return castToObject<Buffer>(buffer);
    }

    static constexpr size_t bufferSize = 2 * MemoryConstants::pageSize;

    ClDevice *clDevice = nullptr;
    CapturingCommandList capturingCmdList{};
    std::unique_ptr<WhiteBoxHostPtrContext> leoContext;
    SVMAllocsManager *svmManager = nullptr;
    void *hostPtr = nullptr;
    std::vector<void *> usmAllocations;
};

TEST_F(LeoZeroCopyUseHostPtrTest, givenHostBufferMemoryAndAlignedHostPtrWhenCreatingBufferWithUseHostPtrThenHostStorageIsImportedAndNoCopyIsAppended) {
    DebugManagerStateRestore restorer;
    debugManager.flags.LeoBufferMemory.set(1);

    auto buffer = createBufferFromHostPtr(hostPtr, bufferSize);
    ASSERT_NE(nullptr, buffer);

    EXPECT_EQ(hostPtr, svmManager->getSVMAlloc(buffer->getUsmPtr())->gpuAllocations.getDefaultGraphicsAllocation()->getUnderlyingBuffer());
    EXPECT_EQ(hostPtr, buffer->getCpuPtr());
    EXPECT_FALSE(buffer->getUsesSvm());
    EXPECT_FALSE(capturingCmdList.appendMemoryCopyArgs.wasCalled());

    auto allocData = svmManager->getSVMAlloc(buffer->getUsmPtr());
    ASSERT_NE(nullptr, allocData);
    EXPECT_EQ(reinterpret_cast<uintptr_t>(hostPtr), allocData->allocationFlagsProperty.hostptr);

    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(buffer));
}

TEST_F(LeoZeroCopyUseHostPtrTest, givenForceHostMemoryOnDiscreteDeviceWhenCreatingBufferWithUseHostPtrThenHostStorageIsImported) {
    setIntegratedDevice(false);

    auto buffer = createBufferFromHostPtr(hostPtr, bufferSize, CL_MEM_FORCE_HOST_MEMORY_INTEL);
    ASSERT_NE(nullptr, buffer);

    EXPECT_EQ(hostPtr, svmManager->getSVMAlloc(buffer->getUsmPtr())->gpuAllocations.getDefaultGraphicsAllocation()->getUnderlyingBuffer());
    EXPECT_FALSE(capturingCmdList.appendMemoryCopyArgs.wasCalled());

    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(buffer));
}

TEST_F(LeoZeroCopyUseHostPtrTest, givenHostBufferMemoryAndHostPtrNotAlignedToCacheLineWhenCreatingBufferWithUseHostPtrThenHostStorageIsAllocatedAndCopiedOnCpu) {
    DebugManagerStateRestore restorer;
    debugManager.flags.LeoBufferMemory.set(1);

    memset(hostPtr, 0x5a, bufferSize);
    auto misalignedPtr = ptrOffset(hostPtr, 1u);

    auto buffer = createBufferFromHostPtr(misalignedPtr, MemoryConstants::cacheLineSize);
    ASSERT_NE(nullptr, buffer);

    EXPECT_NE(misalignedPtr, buffer->getUsmPtr());
    EXPECT_EQ(misalignedPtr, buffer->getCpuPtr());
    EXPECT_EQ(InternalMemoryType::hostUnifiedMemory, getMemoryType(buffer));
    EXPECT_EQ(0, memcmp(buffer->getUsmPtr(), misalignedPtr, MemoryConstants::cacheLineSize));
    EXPECT_FALSE(capturingCmdList.appendMemoryCopyArgs.wasCalled());

    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(buffer));
}

TEST_F(LeoZeroCopyUseHostPtrTest, givenHostBufferMemoryAndSizeNotAlignedToCacheLineWhenCreatingBufferWithUseHostPtrThenHostStorageIsAllocatedAndCopiedOnCpu) {
    DebugManagerStateRestore restorer;
    debugManager.flags.LeoBufferMemory.set(1);

    memset(hostPtr, 0x5a, bufferSize);
    auto unalignedSize = MemoryConstants::cacheLineSize - 1u;

    auto buffer = createBufferFromHostPtr(hostPtr, unalignedSize);
    ASSERT_NE(nullptr, buffer);

    EXPECT_NE(hostPtr, buffer->getUsmPtr());
    EXPECT_EQ(hostPtr, buffer->getCpuPtr());
    EXPECT_EQ(InternalMemoryType::hostUnifiedMemory, getMemoryType(buffer));
    EXPECT_EQ(0, memcmp(buffer->getUsmPtr(), hostPtr, unalignedSize));
    EXPECT_FALSE(capturingCmdList.appendMemoryCopyArgs.wasCalled());

    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(buffer));
}

TEST_F(LeoZeroCopyUseHostPtrTest, givenDiscreteDeviceWhenCreatingBufferWithUseHostPtrThenDeviceStorageIsAllocatedAndCopiedWithCopyCmdList) {
    setIntegratedDevice(false);

    auto buffer = createBufferFromHostPtr(hostPtr, bufferSize);
    ASSERT_NE(nullptr, buffer);

    EXPECT_NE(hostPtr, buffer->getUsmPtr());
    EXPECT_EQ(hostPtr, buffer->getCpuPtr());
    EXPECT_EQ(InternalMemoryType::deviceUnifiedMemory, getMemoryType(buffer));
    ASSERT_EQ(1u, capturingCmdList.appendMemoryCopyArgs.count());
    EXPECT_EQ(static_cast<const void *>(hostPtr), capturingCmdList.appendMemoryCopyArgs[0].srcptr);
    EXPECT_EQ(buffer->getUsmPtr(), capturingCmdList.appendMemoryCopyArgs[0].dstptr);
    EXPECT_EQ(nullptr, svmManager->getSVMAlloc(hostPtr));

    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(buffer));
}

TEST_F(LeoZeroCopyUseHostPtrTest, givenDiscreteDeviceAndUsmHostPtrWhenCreatingBufferWithUseHostPtrThenDeviceStorageIsAllocatedAndCopiedFromUsmHostPtrWithCopyCmdList) {
    setIntegratedDevice(false);
    auto usmHostPtr = allocateUsm(InternalMemoryType::hostUnifiedMemory);
    ASSERT_NE(nullptr, usmHostPtr);

    auto buffer = createBufferFromHostPtr(usmHostPtr, bufferSize);
    ASSERT_NE(nullptr, buffer);

    EXPECT_NE(usmHostPtr, buffer->getUsmPtr());
    EXPECT_EQ(usmHostPtr, buffer->getCpuPtr());
    EXPECT_FALSE(buffer->getUsesSvm());
    EXPECT_FALSE(buffer->isZeroCopy());
    EXPECT_EQ(InternalMemoryType::deviceUnifiedMemory, getMemoryType(buffer));
    ASSERT_EQ(1u, capturingCmdList.appendMemoryCopyArgs.count());
    EXPECT_EQ(static_cast<const void *>(usmHostPtr), capturingCmdList.appendMemoryCopyArgs[0].srcptr);
    EXPECT_EQ(buffer->getUsmPtr(), capturingCmdList.appendMemoryCopyArgs[0].dstptr);
    EXPECT_EQ(bufferSize, capturingCmdList.appendMemoryCopyArgs[0].size);

    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(buffer));
    EXPECT_NE(nullptr, svmManager->getSVMAlloc(usmHostPtr));
}

TEST_F(LeoZeroCopyUseHostPtrTest, givenDiscreteDeviceAndForceHostMemoryAndUsmHostPtrWhenCreatingBufferWithUseHostPtrThenUsmHostPtrIsNotImportedAndHostStorageIsAllocatedAndCopiedOnCpu) {
    setIntegratedDevice(false);
    auto usmHostPtr = allocateUsm(InternalMemoryType::hostUnifiedMemory);
    ASSERT_NE(nullptr, usmHostPtr);
    memset(usmHostPtr, 0x5a, bufferSize);

    auto buffer = createBufferFromHostPtr(usmHostPtr, bufferSize, CL_MEM_FORCE_HOST_MEMORY_INTEL);
    ASSERT_NE(nullptr, buffer);

    EXPECT_NE(usmHostPtr, buffer->getUsmPtr());
    EXPECT_EQ(usmHostPtr, buffer->getCpuPtr());
    EXPECT_FALSE(buffer->getUsesSvm());
    EXPECT_FALSE(buffer->isZeroCopy());
    EXPECT_EQ(InternalMemoryType::hostUnifiedMemory, getMemoryType(buffer));
    EXPECT_EQ(0u, svmManager->getSVMAlloc(buffer->getUsmPtr())->allocationFlagsProperty.hostptr);
    EXPECT_EQ(0, memcmp(buffer->getUsmPtr(), usmHostPtr, bufferSize));
    EXPECT_FALSE(capturingCmdList.appendMemoryCopyArgs.wasCalled());

    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(buffer));
}

TEST_F(LeoZeroCopyUseHostPtrTest, givenIntegratedDeviceAndUsmHostPtrWhenCreatingBufferWithUseHostPtrThenUsmHostPtrIsUsedWithoutCopy) {
    auto usmHostPtr = allocateUsm(InternalMemoryType::hostUnifiedMemory);
    ASSERT_NE(nullptr, usmHostPtr);

    auto buffer = createBufferFromHostPtr(usmHostPtr, bufferSize);
    ASSERT_NE(nullptr, buffer);

    EXPECT_EQ(usmHostPtr, buffer->getUsmPtr());
    EXPECT_EQ(usmHostPtr, buffer->getCpuPtr());
    EXPECT_TRUE(buffer->getUsesSvm());
    EXPECT_FALSE(capturingCmdList.appendMemoryCopyArgs.wasCalled());

    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(buffer));
}

TEST_F(LeoZeroCopyUseHostPtrTest, givenDiscreteDeviceAndUsmDeviceOrSharedPtrWhenCreatingBufferWithUseHostPtrThenUsmPtrIsUsedWithoutCopy) {
    setIntegratedDevice(false);
    for (auto memoryType : {InternalMemoryType::deviceUnifiedMemory, InternalMemoryType::sharedUnifiedMemory}) {
        auto usmPtr = allocateUsm(memoryType);
        ASSERT_NE(nullptr, usmPtr);

        auto buffer = createBufferFromHostPtr(usmPtr, bufferSize);
        ASSERT_NE(nullptr, buffer);

        EXPECT_EQ(usmPtr, buffer->getUsmPtr());
        EXPECT_TRUE(buffer->getUsesSvm());
        EXPECT_FALSE(capturingCmdList.appendMemoryCopyArgs.wasCalled());

        EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(buffer));
    }
}

TEST_F(LeoZeroCopyUseHostPtrTest, givenZeroCopyForUseHostPtrDisabledWhenCreatingBufferWithUseHostPtrThenHostStorageIsAllocatedAndCopiedOnCpu) {
    DebugManagerStateRestore restorer;
    debugManager.flags.LeoBufferMemory.set(1);
    debugManager.flags.DisableZeroCopyForUseHostPtr.set(true);

    memset(hostPtr, 0x5a, bufferSize);

    auto buffer = createBufferFromHostPtr(hostPtr, bufferSize);
    ASSERT_NE(nullptr, buffer);

    EXPECT_NE(hostPtr, buffer->getUsmPtr());
    EXPECT_EQ(hostPtr, buffer->getCpuPtr());
    EXPECT_EQ(InternalMemoryType::hostUnifiedMemory, getMemoryType(buffer));
    EXPECT_EQ(0, memcmp(buffer->getUsmPtr(), hostPtr, bufferSize));
    EXPECT_FALSE(capturingCmdList.appendMemoryCopyArgs.wasCalled());

    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(buffer));
}

TEST_F(LeoZeroCopyUseHostPtrTest, givenDiscreteDeviceAndHostBufferMemoryAndHostPtrNotAlignedToCacheLineWhenCreatingBufferWithUseHostPtrThenHostStorageIsAllocatedAndCopiedOnCpu) {
    setIntegratedDevice(false);
    DebugManagerStateRestore restorer;
    debugManager.flags.LeoBufferMemory.set(1);

    memset(hostPtr, 0x5a, bufferSize);
    auto misalignedPtr = ptrOffset(hostPtr, 1u);

    auto buffer = createBufferFromHostPtr(misalignedPtr, MemoryConstants::cacheLineSize);
    ASSERT_NE(nullptr, buffer);

    EXPECT_EQ(InternalMemoryType::hostUnifiedMemory, getMemoryType(buffer));
    EXPECT_EQ(0, memcmp(buffer->getUsmPtr(), misalignedPtr, MemoryConstants::cacheLineSize));
    EXPECT_FALSE(capturingCmdList.appendMemoryCopyArgs.wasCalled());

    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(buffer));
}

struct LeoBufferMemoryTest : public LeoZeroCopyUseHostPtrTest {
    Buffer *createBuffer(cl_mem_flags extraFlags = 0, void *ptr = nullptr) {
        cl_int errcode = CL_INVALID_VALUE;
        auto buffer = clCreateBuffer(leoContext.get(), CL_MEM_READ_WRITE | extraFlags, bufferSize, ptr, &errcode);
        EXPECT_EQ(CL_SUCCESS, errcode);
        return castToObject<Buffer>(buffer);
    }

    Buffer *createBufferWithFlagsIntel(cl_mem_flags_intel flagsIntel, cl_mem_flags extraFlags, void *ptr) {
        const cl_mem_properties properties[] = {CL_MEM_FLAGS, CL_MEM_READ_WRITE | extraFlags,
                                                CL_MEM_FLAGS_INTEL, flagsIntel,
                                                0};
        cl_int errcode = CL_INVALID_VALUE;
        auto buffer = clCreateBufferWithProperties(leoContext.get(), properties, 0, bufferSize, ptr, &errcode);
        EXPECT_EQ(CL_SUCCESS, errcode);
        return castToObject<Buffer>(buffer);
    }

    bool isLocallyUncached(Buffer *buffer) {
        auto allocData = svmManager->getSVMAlloc(buffer->getUsmPtr());
        return allocData && allocData->allocationFlagsProperty.flags.locallyUncachedResource;
    }

    DebugManagerStateRestore restorer;
};

TEST_F(LeoBufferMemoryTest, givenIntegratedDeviceAndDefaultLeoBufferMemoryWhenCreatingBufferThenDeviceUsmIsAllocated) {
    auto buffer = createBuffer();
    ASSERT_NE(nullptr, buffer);

    EXPECT_EQ(InternalMemoryType::deviceUnifiedMemory, getMemoryType(buffer));
    EXPECT_EQ(nullptr, buffer->getCpuPtr());

    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(buffer));
}

TEST_F(LeoBufferMemoryTest, givenLeoBufferMemorySetToDeviceWhenCreatingBufferThenDeviceUsmIsAllocated) {
    debugManager.flags.LeoBufferMemory.set(0);

    auto buffer = createBuffer();
    ASSERT_NE(nullptr, buffer);

    EXPECT_EQ(InternalMemoryType::deviceUnifiedMemory, getMemoryType(buffer));
    EXPECT_EQ(nullptr, buffer->getCpuPtr());

    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(buffer));
}

TEST_F(LeoBufferMemoryTest, givenLeoBufferMemorySetToHostWhenCreatingBufferThenHostUsmIsAllocated) {
    debugManager.flags.LeoBufferMemory.set(1);

    auto buffer = createBuffer();
    ASSERT_NE(nullptr, buffer);

    EXPECT_EQ(InternalMemoryType::hostUnifiedMemory, getMemoryType(buffer));
    EXPECT_EQ(buffer->getUsmPtr(), buffer->getCpuPtr());

    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(buffer));
}

TEST_F(LeoBufferMemoryTest, givenDiscreteDeviceAndLeoBufferMemorySetToHostWhenCreatingBufferThenHostUsmIsAllocated) {
    setIntegratedDevice(false);
    debugManager.flags.LeoBufferMemory.set(1);

    auto buffer = createBuffer();
    ASSERT_NE(nullptr, buffer);

    EXPECT_EQ(InternalMemoryType::hostUnifiedMemory, getMemoryType(buffer));

    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(buffer));
}

TEST_F(LeoBufferMemoryTest, givenForceHostMemoryWhenCreatingBufferThenHostUsmIsAllocatedRegardlessOfDefault) {
    auto buffer = createBuffer(CL_MEM_FORCE_HOST_MEMORY_INTEL);
    ASSERT_NE(nullptr, buffer);

    EXPECT_EQ(InternalMemoryType::hostUnifiedMemory, getMemoryType(buffer));
    EXPECT_EQ(buffer->getUsmPtr(), buffer->getCpuPtr());

    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(buffer));
}

TEST_F(LeoBufferMemoryTest, givenIntegratedDeviceAndDefaultLeoBufferMemoryAndAlignedHostPtrWhenCreatingBufferWithUseHostPtrThenHostStorageIsImportedAndNoCopyIsDone) {
    auto buffer = createBufferFromHostPtr(hostPtr, bufferSize);
    ASSERT_NE(nullptr, buffer);

    EXPECT_EQ(hostPtr, svmManager->getSVMAlloc(buffer->getUsmPtr())->gpuAllocations.getDefaultGraphicsAllocation()->getUnderlyingBuffer());
    EXPECT_EQ(hostPtr, buffer->getCpuPtr());
    EXPECT_FALSE(buffer->getUsesSvm());
    EXPECT_FALSE(capturingCmdList.appendMemoryCopyArgs.wasCalled());

    auto allocData = svmManager->getSVMAlloc(buffer->getUsmPtr());
    ASSERT_NE(nullptr, allocData);
    EXPECT_EQ(InternalMemoryType::hostUnifiedMemory, allocData->memoryType);
    EXPECT_EQ(reinterpret_cast<uintptr_t>(hostPtr), allocData->allocationFlagsProperty.hostptr);

    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(buffer));
}

TEST_F(LeoBufferMemoryTest, givenIntegratedDeviceAndDefaultLeoBufferMemoryAndHostPtrNotAlignedToCacheLineWhenCreatingBufferWithUseHostPtrThenHostStorageIsAllocatedAndCopiedOnCpu) {
    memset(hostPtr, 0x5a, bufferSize);
    auto misalignedPtr = ptrOffset(hostPtr, 1u);

    auto buffer = createBufferFromHostPtr(misalignedPtr, MemoryConstants::cacheLineSize);
    ASSERT_NE(nullptr, buffer);

    EXPECT_NE(misalignedPtr, buffer->getUsmPtr());
    EXPECT_EQ(misalignedPtr, buffer->getCpuPtr());
    EXPECT_EQ(InternalMemoryType::hostUnifiedMemory, getMemoryType(buffer));
    EXPECT_EQ(0, memcmp(buffer->getUsmPtr(), misalignedPtr, MemoryConstants::cacheLineSize));
    EXPECT_FALSE(capturingCmdList.appendMemoryCopyArgs.wasCalled());

    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(buffer));
}

TEST_F(LeoBufferMemoryTest, givenIntegratedDeviceAndDefaultLeoBufferMemoryAndZeroCopyDisabledWhenCreatingBufferWithUseHostPtrThenHostStorageIsAllocatedAndCopiedOnCpu) {
    debugManager.flags.DisableZeroCopyForUseHostPtr.set(true);
    memset(hostPtr, 0x5a, bufferSize);

    auto buffer = createBufferFromHostPtr(hostPtr, bufferSize);
    ASSERT_NE(nullptr, buffer);

    EXPECT_NE(hostPtr, buffer->getUsmPtr());
    EXPECT_EQ(hostPtr, buffer->getCpuPtr());
    EXPECT_EQ(InternalMemoryType::hostUnifiedMemory, getMemoryType(buffer));
    EXPECT_EQ(0, memcmp(buffer->getUsmPtr(), hostPtr, bufferSize));
    EXPECT_FALSE(capturingCmdList.appendMemoryCopyArgs.wasCalled());
    EXPECT_EQ(nullptr, svmManager->getSVMAlloc(hostPtr));

    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(buffer));
}

TEST_F(LeoBufferMemoryTest, givenIntegratedDeviceAndLeoBufferMemorySetToDeviceAndAlignedHostPtrWhenCreatingBufferWithUseHostPtrThenDeviceStorageIsAllocatedAndCopiedWithCopyCmdList) {
    debugManager.flags.LeoBufferMemory.set(0);

    auto buffer = createBufferFromHostPtr(hostPtr, bufferSize);
    ASSERT_NE(nullptr, buffer);

    EXPECT_NE(hostPtr, buffer->getUsmPtr());
    EXPECT_EQ(hostPtr, buffer->getCpuPtr());
    EXPECT_EQ(InternalMemoryType::deviceUnifiedMemory, getMemoryType(buffer));
    ASSERT_EQ(1u, capturingCmdList.appendMemoryCopyArgs.count());
    EXPECT_EQ(static_cast<const void *>(hostPtr), capturingCmdList.appendMemoryCopyArgs[0].srcptr);
    EXPECT_EQ(buffer->getUsmPtr(), capturingCmdList.appendMemoryCopyArgs[0].dstptr);
    EXPECT_EQ(nullptr, svmManager->getSVMAlloc(hostPtr));

    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(buffer));
}

TEST_F(LeoBufferMemoryTest, givenIntegratedDeviceAndLeoBufferMemorySetToDeviceAndHostPtrNotAlignedToCacheLineWhenCreatingBufferWithUseHostPtrThenDeviceStorageIsAllocatedAndCopiedWithCopyCmdList) {
    debugManager.flags.LeoBufferMemory.set(0);
    auto misalignedPtr = ptrOffset(hostPtr, 1u);

    auto buffer = createBufferFromHostPtr(misalignedPtr, MemoryConstants::cacheLineSize);
    ASSERT_NE(nullptr, buffer);

    EXPECT_EQ(InternalMemoryType::deviceUnifiedMemory, getMemoryType(buffer));
    EXPECT_EQ(1u, capturingCmdList.appendMemoryCopyArgs.count());

    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(buffer));
}

TEST_F(LeoBufferMemoryTest, givenDiscreteDeviceAndDefaultLeoBufferMemoryWhenCreatingBufferWithUseHostPtrThenDeviceStorageIsAllocatedAndCopiedWithCopyCmdList) {
    setIntegratedDevice(false);

    auto buffer = createBufferFromHostPtr(hostPtr, bufferSize);
    ASSERT_NE(nullptr, buffer);

    EXPECT_EQ(InternalMemoryType::deviceUnifiedMemory, getMemoryType(buffer));
    EXPECT_EQ(1u, capturingCmdList.appendMemoryCopyArgs.count());

    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(buffer));
}

TEST_F(LeoBufferMemoryTest, givenForceHostMemoryOnDiscreteDeviceWhenCreatingBufferWithCopyHostPtrThenHostStorageIsAllocatedAndCopiedOnCpu) {
    setIntegratedDevice(false);
    memset(hostPtr, 0x5a, bufferSize);

    auto buffer = createBuffer(CL_MEM_FORCE_HOST_MEMORY_INTEL | CL_MEM_COPY_HOST_PTR, hostPtr);
    ASSERT_NE(nullptr, buffer);

    EXPECT_EQ(InternalMemoryType::hostUnifiedMemory, getMemoryType(buffer));
    EXPECT_EQ(buffer->getUsmPtr(), buffer->getCpuPtr());
    EXPECT_EQ(0, memcmp(buffer->getUsmPtr(), hostPtr, bufferSize));
    EXPECT_FALSE(capturingCmdList.appendMemoryCopyArgs.wasCalled());

    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(buffer));
}

TEST_F(LeoBufferMemoryTest, givenDiscreteDeviceAndDefaultLeoBufferMemoryWhenCreatingBufferWithCopyHostPtrThenDeviceStorageIsAllocatedAndCopiedWithCopyCmdList) {
    setIntegratedDevice(false);

    auto buffer = createBuffer(CL_MEM_COPY_HOST_PTR, hostPtr);
    ASSERT_NE(nullptr, buffer);

    EXPECT_EQ(InternalMemoryType::deviceUnifiedMemory, getMemoryType(buffer));
    ASSERT_EQ(1u, capturingCmdList.appendMemoryCopyArgs.count());
    EXPECT_EQ(static_cast<const void *>(hostPtr), capturingCmdList.appendMemoryCopyArgs[0].srcptr);
    EXPECT_EQ(buffer->getUsmPtr(), capturingCmdList.appendMemoryCopyArgs[0].dstptr);

    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(buffer));
}

TEST_F(LeoBufferMemoryTest, givenLocallyUncachedResourceFlagWhenCreatingDeviceBufferThenDeviceUsmIsUncached) {
    auto buffer = createBufferWithFlagsIntel(CL_MEM_LOCALLY_UNCACHED_RESOURCE, 0, nullptr);
    ASSERT_NE(nullptr, buffer);

    EXPECT_EQ(InternalMemoryType::deviceUnifiedMemory, getMemoryType(buffer));
    EXPECT_TRUE(isLocallyUncached(buffer));

    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(buffer));
}

TEST_F(LeoBufferMemoryTest, givenLocallyUncachedResourceFlagWhenCreatingHostBufferThenHostUsmIsUncached) {
    auto buffer = createBufferWithFlagsIntel(CL_MEM_LOCALLY_UNCACHED_RESOURCE, CL_MEM_FORCE_HOST_MEMORY_INTEL, nullptr);
    ASSERT_NE(nullptr, buffer);

    EXPECT_EQ(InternalMemoryType::hostUnifiedMemory, getMemoryType(buffer));
    EXPECT_TRUE(isLocallyUncached(buffer));

    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(buffer));
}

TEST_F(LeoBufferMemoryTest, givenLocallyUncachedResourceFlagWhenImportingHostPtrForUseHostPtrBufferThenImportedAllocationIsUncached) {
    auto buffer = createBufferWithFlagsIntel(CL_MEM_LOCALLY_UNCACHED_RESOURCE, CL_MEM_USE_HOST_PTR, hostPtr);
    ASSERT_NE(nullptr, buffer);

    EXPECT_EQ(hostPtr, svmManager->getSVMAlloc(buffer->getUsmPtr())->gpuAllocations.getDefaultGraphicsAllocation()->getUnderlyingBuffer());
    EXPECT_TRUE(isLocallyUncached(buffer));

    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(buffer));
}

TEST_F(LeoBufferMemoryTest, givenLocallyUncachedSurfaceStateResourceFlagWhenCreatingDeviceBufferThenDeviceUsmIsUncached) {
    auto buffer = createBufferWithFlagsIntel(CL_MEM_LOCALLY_UNCACHED_SURFACE_STATE_RESOURCE, 0, nullptr);
    ASSERT_NE(nullptr, buffer);

    EXPECT_EQ(InternalMemoryType::deviceUnifiedMemory, getMemoryType(buffer));
    EXPECT_TRUE(isLocallyUncached(buffer));

    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(buffer));
}

TEST_F(LeoBufferMemoryTest, givenLocallyUncachedSurfaceStateResourceFlagWhenImportingHostPtrForUseHostPtrBufferThenImportedAllocationIsUncached) {
    auto buffer = createBufferWithFlagsIntel(CL_MEM_LOCALLY_UNCACHED_SURFACE_STATE_RESOURCE, CL_MEM_USE_HOST_PTR, hostPtr);
    ASSERT_NE(nullptr, buffer);

    EXPECT_EQ(hostPtr, svmManager->getSVMAlloc(buffer->getUsmPtr())->gpuAllocations.getDefaultGraphicsAllocation()->getUnderlyingBuffer());
    EXPECT_TRUE(isLocallyUncached(buffer));

    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(buffer));
}

TEST_F(LeoBufferMemoryTest, givenNoLocallyUncachedResourceFlagWhenCreatingBufferThenUsmIsNotUncached) {
    auto buffer = createBuffer();
    ASSERT_NE(nullptr, buffer);

    EXPECT_FALSE(isLocallyUncached(buffer));

    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(buffer));
}

struct LeoPooledBufferMemoryTest : public LeoBufferMemoryTest {
    void SetUp() override {
        debugManager.flags.EnableDeviceUsmAllocationPool.set(1);
        debugManager.flags.EnableUsmAllocationPoolManager.set(0);
        debugManager.flags.EnableHostUsmAllocationPool.set(1);
        LeoBufferMemoryTest::SetUp();
    }

    static constexpr size_t pooledBufferSize = MemoryConstants::pageSize;
};

TEST_F(LeoPooledBufferMemoryTest, givenBufferInDeviceUsmPoolWhenCreatingMapAllocationThenItIsHostUsmPoolChunkOfBufferSizeFreedOnRelease) {
    cl_int errcode = CL_INVALID_VALUE;
    auto buffer = clUniquePtr(castToObject<Buffer>(clCreateBuffer(leoContext.get(), CL_MEM_READ_WRITE, pooledBufferSize, nullptr, &errcode)));
    ASSERT_EQ(CL_SUCCESS, errcode);
    ASSERT_TRUE(driverHandle->getUsmPoolOwningPtr(buffer->getUsmPtr(), svmManager->getSVMAlloc(buffer->getUsmPtr())).isAllocatedInPool());

    EXPECT_EQ(CL_SUCCESS, buffer->createMapAllocation());
    auto cpuPtr = buffer->getCpuPtr();
    auto hostPoolLookup = driverHandle->getHostUsmPoolOwningPtr(cpuPtr);
    ASSERT_TRUE(hostPoolLookup.isAllocatedInPool());
    EXPECT_EQ(cpuPtr, hostPoolLookup.pooledAllocationBasePtr);
    EXPECT_EQ(pooledBufferSize, hostPoolLookup.pooledAllocationSize);

    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(buffer.release()));
    EXPECT_FALSE(driverHandle->getHostUsmPoolOwningPtr(cpuPtr).isAllocatedInPool());
}

} // namespace ult
} // namespace LEO
} // namespace NEO
