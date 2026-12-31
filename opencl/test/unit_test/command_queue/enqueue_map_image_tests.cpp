/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/command_stream/command_stream_receiver.h"
#include "shared/source/os_interface/os_context.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/helpers/unit_test_helper.h"
#include "shared/test/common/mocks/mock_allocation_properties.h"
#include "shared/test/common/mocks/mock_device.h"
#include "shared/test/common/test_macros/hw_test.h"
#include "shared/test/common/test_macros/test.h"

#include "opencl/source/event/user_event.h"
#include "opencl/source/helpers/cl_memory_properties_helpers.h"
#include "opencl/source/sharings/sharing.h"
#include "opencl/test/unit_test/command_queue/command_enqueue_fixture.h"
#include "opencl/test/unit_test/command_queue/command_queue_fixture.h"
#include "opencl/test/unit_test/fixtures/cl_device_fixture.h"
#include "opencl/test/unit_test/fixtures/image_fixture.h"
#include "opencl/test/unit_test/mocks/mock_cl_device.h"
#include "opencl/test/unit_test/mocks/mock_context.h"
#include "opencl/test/unit_test/mocks/mock_kernel.h"

namespace NEO {
class GraphicsAllocation;
} // namespace NEO

using namespace NEO;

struct EnqueueMapImageTest : public ClDeviceFixture,
                             public CommandQueueHwFixture,
                             public ::testing::Test {
    typedef CommandQueueHwFixture CommandQueueFixture;

    EnqueueMapImageTest() {
    }

    void SetUp() override {
        REQUIRE_IMAGES_OR_SKIP(defaultHwInfo);

        ClDeviceFixture::setUp();
        CommandQueueFixture::setUp(pClDevice, 0);
        context = new MockContext(pClDevice);
        image = ImageHelperUlt<ImageUseHostPtr<Image2dDefaults>>::create(context);
        initialized = true;
    }

    void TearDown() override {
        if (!initialized) {
            return;
        }
        delete image;
        context->release();
        CommandQueueFixture::tearDown();
        ClDeviceFixture::tearDown();
    }

    MockContext *context;
    cl_int retVal = CL_INVALID_VALUE;
    Image *image = nullptr;
    char srcMemory[128];
    bool initialized = false;
};

struct EnqueueMapImageParamsTest : public EnqueueMapImageTest {
};

TEST_F(EnqueueMapImageTest, GivenTiledImageWhenMappingImageThenPointerIsReused) {
    auto mapFlags = CL_MAP_READ;
    const size_t origin[3] = {0, 0, 0};
    const size_t region[3] = {1, 1, 1};

    auto mapAllocation = image->getMapAllocation(pClDevice->getRootDeviceIndex());
    EXPECT_NE(nullptr, mapAllocation);

    auto ptr1 = pCmdQ->enqueueMapImage(
        image, true, mapFlags, origin,
        region, nullptr, nullptr, 0,
        nullptr, nullptr, retVal);
    EXPECT_EQ(CL_SUCCESS, retVal);
    EXPECT_NE(nullptr, image->getHostPtr());
    mapAllocation = image->getMapAllocation(pClDevice->getRootDeviceIndex());
    EXPECT_NE(nullptr, mapAllocation);

    auto ptr2 = pCmdQ->enqueueMapImage(
        image, true, mapFlags, origin,
        region, nullptr, nullptr, 0,
        nullptr, nullptr, retVal);
    EXPECT_EQ(CL_SUCCESS, retVal);

    EXPECT_EQ(ptr1, ptr2);

    retVal = pCmdQ->enqueueUnmapMemObject(image, ptr1, 0, nullptr, nullptr);
    EXPECT_EQ(CL_SUCCESS, retVal);
}

HWTEST_F(EnqueueMapImageTest, givenAllocatedMapPtrAndMapWithDifferentOriginIsCalledThenReturnDifferentPointers) {
    std::unique_ptr<Image> img(Image2dHelperUlt<Image2dDefaults>::create(context));
    auto mapFlags = CL_MAP_READ;
    const size_t origin1[3] = {0, 0, 0};
    const size_t origin2[3] = {2, 2, 0};
    const size_t region[3] = {1, 1, 1};

    auto ptr1 = pCmdQ->enqueueMapImage(img.get(), true, mapFlags, origin1,
                                       region, nullptr, nullptr, 0,
                                       nullptr, nullptr, retVal);
    EXPECT_EQ(CL_SUCCESS, retVal);

    auto ptr2 = pCmdQ->enqueueMapImage(img.get(), true, mapFlags, origin2,
                                       region, nullptr, nullptr, 0,
                                       nullptr, nullptr, retVal);
    EXPECT_EQ(CL_SUCCESS, retVal);

    EXPECT_NE(ptr1, ptr2);
    EXPECT_NE(nullptr, img->getAllocatedMapPtr());

    size_t mapOffset = img->getSurfaceFormatInfo().surfaceFormat.imageElementSizeInBytes * origin2[0] +
                       img->getHostPtrRowPitch() * origin2[1];
    EXPECT_EQ(ptr2, ptrOffset(ptr1, mapOffset));
}

typedef EnqueueMapImageParamsTest MipMapMapImageParamsTest;

TEST_F(MipMapMapImageParamsTest, givenAllocatedMapPtrWhenMapsWithDifferentMipMapsAreCalledThenReturnDifferentPointers) {
    const cl_mem_object_type imageTypes[] = {CL_MEM_OBJECT_IMAGE1D, CL_MEM_OBJECT_IMAGE1D_ARRAY,
                                             CL_MEM_OBJECT_IMAGE2D, CL_MEM_OBJECT_IMAGE2D_ARRAY,
                                             CL_MEM_OBJECT_IMAGE3D};
    for (auto imageType : imageTypes) {
        cl_int retVal = CL_SUCCESS;
        cl_image_desc imageDesc = {};
        imageDesc.image_type = imageType;
        imageDesc.num_mip_levels = 10;
        imageDesc.image_width = 4;
        imageDesc.image_height = 1;
        imageDesc.image_depth = 1;
        const size_t origin1[4] = {0, 0, 0, 0};
        size_t origin2[4] = {0, 0, 0, 0};
        std::unique_ptr<Image> image;
        size_t mapOffset = 16u;
        switch (imageType) {
        case CL_MEM_OBJECT_IMAGE1D:
            origin2[1] = 1;
            image = std::unique_ptr<Image>(ImageHelperUlt<Image1dDefaults>::create(context, &imageDesc));
            break;
        case CL_MEM_OBJECT_IMAGE1D_ARRAY:
            origin2[2] = 1;
            imageDesc.image_array_size = 2;
            mapOffset *= imageDesc.image_array_size;
            image = std::unique_ptr<Image>(ImageHelperUlt<Image1dArrayDefaults>::create(context, &imageDesc));
            break;
        case CL_MEM_OBJECT_IMAGE2D:
            origin2[2] = 1;
            image = std::unique_ptr<Image>(ImageHelperUlt<Image2dDefaults>::create(context, &imageDesc));
            break;
        case CL_MEM_OBJECT_IMAGE2D_ARRAY:
            origin2[3] = 1;
            imageDesc.image_array_size = 2;
            mapOffset *= imageDesc.image_array_size;
            image = std::unique_ptr<Image>(ImageHelperUlt<Image2dArrayDefaults>::create(context, &imageDesc));
            break;
        case CL_MEM_OBJECT_IMAGE3D:
            origin2[3] = 1;
            image = std::unique_ptr<Image>(ImageHelperUlt<Image3dDefaults>::create(context, &imageDesc));
            break;
        }
        EXPECT_NE(nullptr, image.get());

        auto mapFlags = CL_MAP_READ;
        const size_t region[3] = {1, 1, 1};

        auto ptr1 = pCmdQ->enqueueMapImage(image.get(), true, mapFlags, origin1,
                                           region, nullptr, nullptr, 0,
                                           nullptr, nullptr, retVal);
        EXPECT_EQ(CL_SUCCESS, retVal);

        auto ptr2 = pCmdQ->enqueueMapImage(image.get(), true, mapFlags, origin2,
                                           region, nullptr, nullptr, 0,
                                           nullptr, nullptr, retVal);
        EXPECT_EQ(CL_SUCCESS, retVal);

        EXPECT_NE(ptr1, ptr2);
        if (image->mappingOnCpuAllowed() == false) {
            EXPECT_NE(nullptr, image->getAllocatedMapPtr());
        }

        EXPECT_EQ(ptr2, ptrOffset(ptr1, mapOffset));
    }
}

template <typename GfxFamily>
struct MockedImage : public ImageHw<GfxFamily> {
    using ImageHw<GfxFamily>::ImageHw;
    void setAllocatedMapPtr(void *allocatedMapPtr) override {
        ownershipTaken = this->hasOwnership();
        MemObj::setAllocatedMapPtr(allocatedMapPtr);
    }
    bool ownershipTaken = false;
};

HWTEST_F(EnqueueMapImageTest, givenTiledImageWhenMapImageIsCalledThenStorageIsSetWithImageMutexTaken) {
    auto imageFormat = image->getImageFormat();
    auto imageDesc = image->getImageDesc();
    auto graphicsAllocation = image->getGraphicsAllocation(pClDevice->getRootDeviceIndex());
    auto surfaceFormatInfo = image->getSurfaceFormatInfo();

    MockedImage<FamilyType> mockImage(context,
                                      {},
                                      0,
                                      0,
                                      4096u,
                                      nullptr,
                                      nullptr,
                                      imageFormat,
                                      imageDesc,
                                      false,
                                      GraphicsAllocationHelper::toMultiGraphicsAllocation(graphicsAllocation),
                                      true,
                                      0,
                                      0,
                                      surfaceFormatInfo,
                                      nullptr);

    mockImage.createFunction = image->createFunction;

    auto mapAllocation = mockImage.getMapAllocation(pClDevice->getRootDeviceIndex());
    EXPECT_EQ(nullptr, mapAllocation);
    EXPECT_EQ(nullptr, mockImage.getHostPtr());

    auto mapFlags = CL_MAP_READ;
    const size_t origin[3] = {0, 0, 0};
    const size_t region[3] = {1, 1, 1};

    auto apiMapPtr = pCmdQ->enqueueMapImage(
        &mockImage, true, mapFlags, origin,
        region, nullptr, nullptr, 0,
        nullptr, nullptr, retVal);
    EXPECT_TRUE(mockImage.ownershipTaken);

    auto mapPtr = mockImage.getAllocatedMapPtr();
    EXPECT_EQ(apiMapPtr, mapPtr);
    mapAllocation = mockImage.getMapAllocation(pClDevice->getRootDeviceIndex());
    EXPECT_NE(nullptr, mapAllocation);
    EXPECT_EQ(apiMapPtr, mapAllocation->getUnderlyingBuffer());

    auto osContextId = pCmdQ->getGpgpuCommandStreamReceiver().getOsContext().getContextId();
    auto expectedTaskCount = pCmdQ->getGpgpuCommandStreamReceiver().peekTaskCount();
    auto actualMapAllocationTaskCount = mapAllocation->getTaskCount(osContextId);
    EXPECT_EQ(expectedTaskCount, actualMapAllocationTaskCount);

    pDevice->getMemoryManager()->freeGraphicsMemory(mockImage.getMapAllocation(pClDevice->getRootDeviceIndex()));
    mockImage.releaseAllocatedMapPtr();
}

TEST_F(EnqueueMapImageTest, WhenMappingImageThenCpuAndGpuAddressAreEqualWhenZeroCopyIsUsed) {
    auto mapFlags = CL_MAP_READ;
    const size_t origin[3] = {0, 0, 0};
    const size_t region[3] = {1, 1, 1};
    size_t imageRowPitch = 0;
    size_t imageSlicePitch = 0;
    auto ptr = pCmdQ->enqueueMapImage(
        image,
        true,
        mapFlags,
        origin,
        region,
        &imageRowPitch,
        &imageSlicePitch,
        0,
        nullptr,
        nullptr,
        retVal);
    if (image->isMemObjZeroCopy()) {
        EXPECT_EQ(image->getCpuAddress(), ptr);
    } else {
        EXPECT_NE(image->getCpuAddress(), ptr);
    }
    size_t imageRowPitchRef = 0;
    image->getImageInfo(CL_IMAGE_ROW_PITCH, sizeof(imageRowPitchRef), &imageRowPitchRef, nullptr);
    EXPECT_EQ(imageRowPitch, imageRowPitchRef);

    size_t imageSlicePitchRef = 0;
    image->getImageInfo(CL_IMAGE_SLICE_PITCH, sizeof(imageSlicePitchRef), &imageSlicePitchRef, nullptr);
    EXPECT_EQ(imageSlicePitch, imageSlicePitchRef);
}

TEST_F(EnqueueMapImageTest, GivenCmdqAndValidArgsWhenMappingImageThenSuccessIsReturned) {
    auto mapFlags = CL_MAP_READ;
    const size_t origin[3] = {0, 0, 0};
    const size_t region[3] = {1, 1, 1};
    size_t imageRowPitch = 0;
    size_t imageSlicePitch = 0;
    auto ptr = pCmdQ->enqueueMapImage(
        image,
        true,
        mapFlags,
        origin,
        region,
        &imageRowPitch,
        &imageSlicePitch,
        0,
        nullptr,
        nullptr,
        retVal);
    EXPECT_NE(nullptr, ptr);
    EXPECT_EQ(CL_SUCCESS, retVal);

    size_t imageRowPitchRef = 0;
    image->getImageInfo(CL_IMAGE_ROW_PITCH, sizeof(imageRowPitchRef), &imageRowPitchRef, nullptr);
    EXPECT_EQ(imageRowPitch, imageRowPitchRef);

    size_t imageSlicePitchRef = 0;
    image->getImageInfo(CL_IMAGE_SLICE_PITCH, sizeof(imageSlicePitchRef), &imageSlicePitchRef, nullptr);
    EXPECT_EQ(imageSlicePitch, imageSlicePitchRef);
}

HWTEST_F(EnqueueMapImageTest, givenNonReadOnlyMapWithOutEventWhenMappedThenSetEventAndIncraseTaskCountFromWriteImage) {
    DebugManagerStateRestore dbgRestore;
    debugManager.flags.EnableAsyncEventsHandler.set(false);
    cl_event mapEventReturned = nullptr;
    cl_event unmapEventReturned = nullptr;
    uint32_t tagHW = 0;
    auto mapFlags = CL_MAP_WRITE;
    const size_t origin[3] = {0, 0, 0};
    const size_t region[3] = {1, 1, 1};
    size_t imageRowPitch = 0;
    size_t imageSlicePitch = 0;
    size_t gws = 1;

    MockKernelWithInternals kernel(*context);
    MockCommandQueueHw<FamilyType> mockCmdQueue(context, pClDevice, nullptr);
    auto &commandStreamReceiver = mockCmdQueue.getGpgpuCommandStreamReceiver();
    auto tagAddress = commandStreamReceiver.getTagAddress();
    *tagAddress = tagHW;

    struct E2Clb {
        static void CL_CALLBACK signalEv2(cl_event e, cl_int status, void *data) {
            uint32_t *pTagMem = static_cast<uint32_t *>(data);
            *pTagMem = 5;
        }
    };

    TaskCountType expectedTaskCount = commandStreamReceiver.peekTaskCount();

    TaskCountType taskCount = commandStreamReceiver.peekTaskCount();
    EXPECT_EQ(expectedTaskCount, taskCount);

    // enqueue something that can be finished...
    retVal = clEnqueueNDRangeKernel(&mockCmdQueue, kernel.mockMultiDeviceKernel, 1, 0, &gws, nullptr, 0, nullptr, nullptr);
    EXPECT_EQ(retVal, CL_SUCCESS);

    expectedTaskCount += 2;
    *tagAddress = tagHW += static_cast<uint32_t>(expectedTaskCount);
    void *ptr = nullptr;
    ptr = clEnqueueMapImage(
        &mockCmdQueue,
        image,
        CL_FALSE,
        mapFlags,
        origin,
        region,
        &imageRowPitch,
        &imageSlicePitch,
        0,
        nullptr,
        &mapEventReturned,
        &retVal);

    EXPECT_NE(nullptr, ptr);
    EXPECT_EQ(CL_SUCCESS, retVal);
    auto mapEvent = castToObject<Event>(mapEventReturned);
    EXPECT_TRUE(CL_COMMAND_MAP_IMAGE == mapEvent->getCommandType());

    taskCount = commandStreamReceiver.peekTaskCount();
    EXPECT_EQ(expectedTaskCount, taskCount);

    clSetEventCallback(mapEventReturned, CL_COMPLETE, E2Clb::signalEv2, (void *)tagAddress);

    retVal = clWaitForEvents(1, &mapEventReturned);
    EXPECT_EQ(CL_SUCCESS, retVal);
    EXPECT_EQ(5u, *tagAddress);
    taskCount = commandStreamReceiver.peekTaskCount();
    EXPECT_EQ(expectedTaskCount, taskCount);

    expectedTaskCount++;
    auto newTag = *tagAddress + 1;
    *tagAddress = newTag;
    retVal = clEnqueueUnmapMemObject(
        &mockCmdQueue,
        image,
        ptr,
        0,
        nullptr,
        &unmapEventReturned);
    EXPECT_EQ(CL_SUCCESS, retVal);
    auto unmapEvent = castToObject<Event>(unmapEventReturned);
    EXPECT_TRUE(CL_COMMAND_UNMAP_MEM_OBJECT == unmapEvent->getCommandType());

    retVal = clWaitForEvents(1, &unmapEventReturned);

    taskCount = commandStreamReceiver.peekTaskCount();
    if (commandStreamReceiver.isUpdateTagFromWaitEnabled()) {
        EXPECT_EQ(expectedTaskCount + 1, taskCount);
    } else {
        EXPECT_EQ(expectedTaskCount, taskCount);
    }

    clReleaseEvent(mapEventReturned);
    clReleaseEvent(unmapEventReturned);
}

HWTEST_F(EnqueueMapImageTest, givenReadOnlyMapWithOutEventWhenMappedThenSetEventAndDontIncraseTaskCountFromWriteImage) {
    DebugManagerStateRestore dbgRestore;
    debugManager.flags.EnableAsyncEventsHandler.set(false);
    cl_event mapEventReturned = nullptr;
    cl_event unmapEventReturned = nullptr;
    auto mapFlags = CL_MAP_READ;
    const size_t origin[3] = {0, 0, 0};
    const size_t region[3] = {1, 1, 1};
    *pTagMemory = 5;

    MockCommandQueueHw<FamilyType> mockCmdQueue(context, pClDevice, nullptr);
    auto &commandStreamReceiver = mockCmdQueue.getGpgpuCommandStreamReceiver();
    auto commandStreamReceiverTaskCountBefore = commandStreamReceiver.peekTaskCount();

    auto ptr = clEnqueueMapImage(&mockCmdQueue, image, CL_FALSE, mapFlags, origin, region, nullptr, nullptr, 0,
                                 nullptr, &mapEventReturned, &retVal);

    EXPECT_NE(nullptr, ptr);
    EXPECT_EQ(CL_SUCCESS, retVal);
    EXPECT_EQ(commandStreamReceiverTaskCountBefore + 1, commandStreamReceiver.peekTaskCount());

    auto mapEvent = castToObject<Event>(mapEventReturned);
    EXPECT_TRUE(CL_COMMAND_MAP_IMAGE == mapEvent->getCommandType());

    retVal = clWaitForEvents(1, &mapEventReturned);
    EXPECT_EQ(CL_SUCCESS, retVal);

    retVal = clEnqueueUnmapMemObject(&mockCmdQueue, image, ptr, 0, nullptr, &unmapEventReturned);
    EXPECT_EQ(CL_SUCCESS, retVal);

    if (commandStreamReceiver.peekTimestampPacketWriteEnabled()) {
        commandStreamReceiverTaskCountBefore++;
    }

    EXPECT_EQ(commandStreamReceiverTaskCountBefore + 1, commandStreamReceiver.peekTaskCount());

    auto unmapEvent = castToObject<Event>(unmapEventReturned);
    EXPECT_TRUE(CL_COMMAND_UNMAP_MEM_OBJECT == unmapEvent->getCommandType());

    retVal = clWaitForEvents(1, &unmapEventReturned);
    EXPECT_EQ(CL_SUCCESS, retVal);

    clReleaseEvent(mapEventReturned);
    clReleaseEvent(unmapEventReturned);
}

HWTEST_F(EnqueueMapImageTest, GivenPtrToReturnEventWhenMappingImageThenEventIsNotNull) {
    cl_event eventReturned = nullptr;
    auto mapFlags = CL_MAP_READ;
    const size_t origin[3] = {0, 0, 0};
    const size_t region[3] = {1, 1, 1};
    size_t imageRowPitch = 0;
    size_t imageSlicePitch = 0;
    uint32_t forceTaskCount = 100;

    MockCommandQueueHw<FamilyType> mockCmdQueue(context, pClDevice, nullptr);
    auto &queueCsrBase = mockCmdQueue.getGpgpuCommandStreamReceiver();
    auto &queueUltCsr = static_cast<UltCommandStreamReceiver<FamilyType> &>(queueCsrBase);
    queueUltCsr.taskCount = forceTaskCount;

    auto ptr = clEnqueueMapImage(
        &mockCmdQueue,
        image,
        CL_FALSE,
        mapFlags,
        origin,
        region,
        &imageRowPitch,
        &imageSlicePitch,
        0,
        nullptr,
        &eventReturned,
        &retVal);

    EXPECT_NE(nullptr, ptr);
    EXPECT_EQ(CL_SUCCESS, retVal);
    EXPECT_NE(nullptr, eventReturned);

    auto eventObject = castToObject<Event>(eventReturned);
    EXPECT_EQ(forceTaskCount + 1, eventObject->peekTaskCount());
    EXPECT_TRUE(eventObject->updateStatusAndCheckCompletion());

    retVal = clEnqueueUnmapMemObject(
        pCmdQ,
        image,
        ptr,
        0,
        nullptr,
        nullptr);
    EXPECT_EQ(CL_SUCCESS, retVal);

    clReleaseEvent(eventReturned);
}

HWTEST_F(EnqueueMapImageTest, givenZeroCopyImageWhenItIsMappedAndReturnsEventThenEventHasCorrectProperties) {
    cl_event eventReturned = nullptr;
    auto mapFlags = CL_MAP_READ;
    const size_t origin[3] = {0, 0, 0};
    const size_t region[3] = {1, 1, 1};
    size_t imageRowPitch = 0;
    size_t imageSlicePitch = 0;
    uint32_t forceTaskCount = 100;

    auto &commandStreamReceiver = pDevice->getUltCommandStreamReceiver<FamilyType>();
    commandStreamReceiver.taskCount = forceTaskCount;

    std::unique_ptr<Image> zeroCopyImage(ImageHelperUlt<ImageWriteOnly<Image1dDefaults>>::create(context));

    ASSERT_TRUE(zeroCopyImage->isMemObjZeroCopy());
    pCmdQ->taskCount = 40u;

    auto ptr = clEnqueueMapImage(
        pCmdQ,
        zeroCopyImage.get(),
        CL_FALSE,
        mapFlags,
        origin,
        region,
        &imageRowPitch,
        &imageSlicePitch,
        0,
        nullptr,
        &eventReturned,
        &retVal);

    EXPECT_NE(nullptr, ptr);
    EXPECT_EQ(CL_SUCCESS, retVal);
    EXPECT_NE(nullptr, eventReturned);

    EXPECT_EQ(ptr, zeroCopyImage->getCpuAddressForMemoryTransfer());

    auto eventObject = castToObject<Event>(eventReturned);
    EXPECT_EQ(pCmdQ->taskCount, eventObject->peekTaskCount());
    EXPECT_TRUE(eventObject->updateStatusAndCheckCompletion());

    retVal = clEnqueueUnmapMemObject(
        pCmdQ,
        zeroCopyImage.get(),
        ptr,
        0,
        nullptr,
        nullptr);
    EXPECT_EQ(CL_SUCCESS, retVal);

    clReleaseEvent(eventReturned);
}

TEST_F(EnqueueMapImageTest, GivenNonZeroCopyImageWhenMappedWithOffsetThenCorrectPointerIsReturned) {
    auto mapFlags = CL_MAP_WRITE;
    const size_t origin[3] = {1, 0, 0};
    const size_t region[3] = {1, 1, 1};
    size_t imageRowPitch = 0;
    size_t imageSlicePitch = 0;

    Image *nonZeroCopyImage = ImageHelperUlt<ImageUseHostPtr<Image1dDefaults>>::create(context);

    EXPECT_FALSE(nonZeroCopyImage->isMemObjZeroCopy());

    auto ptr = clEnqueueMapImage(
        pCmdQ,
        nonZeroCopyImage,
        CL_TRUE,
        mapFlags,
        origin,
        region,
        &imageRowPitch,
        &imageSlicePitch,
        0,
        nullptr,
        nullptr,
        &retVal);

    float *hostPtrOffset = (float *)Image1dDefaults::hostPtr + 1; //

    EXPECT_NE(nullptr, ptr);

    if (!image->isTiledAllocation()) {
        EXPECT_EQ(hostPtrOffset, ptr); // Returned pointer should be offset
    }

    EXPECT_EQ(CL_SUCCESS, retVal);

    retVal = clEnqueueUnmapMemObject(
        pCmdQ,
        nonZeroCopyImage,
        ptr,
        0,
        nullptr,
        nullptr);

    EXPECT_EQ(CL_SUCCESS, retVal);

    delete nonZeroCopyImage;
}

HWTEST_F(EnqueueMapImageTest, givenSharingHandlerWhenNonReadOnlyMapAndUnmapOnNonTiledImageIsCalledThenMakeGpuCopy) {
    std::unique_ptr<Image> image(ImageHelperUlt<ImageUseHostPtr<Image1dDefaults>>::create(context));
    ASSERT_NE(nullptr, image);
    image->setSharingHandler(new SharingHandler());
    EXPECT_FALSE(image->isTiledAllocation());

    auto &csr = pDevice->getUltCommandStreamReceiver<FamilyType>();
    csr.taskCount = 1;
    csr.taskLevel = 1;

    MockCommandQueueHw<FamilyType> mockCmdQueue(context, pClDevice, nullptr);
    auto &queueCsrBase = mockCmdQueue.getGpgpuCommandStreamReceiver();
    auto &queueUltCsr = static_cast<UltCommandStreamReceiver<FamilyType> &>(queueCsrBase);
    queueUltCsr.taskCount = 1;
    queueUltCsr.taskLevel = 1;
    mockCmdQueue.taskCount = 1;
    mockCmdQueue.taskLevel = 1;

    size_t origin[] = {0, 0, 0};
    size_t region[] = {1, 1, 1};
    void *data = clEnqueueMapImage(&mockCmdQueue, image.get(), CL_TRUE, CL_MAP_WRITE, origin, region, nullptr, nullptr, 0, NULL, NULL, &retVal);
    EXPECT_NE(nullptr, data);
    EXPECT_EQ(CL_SUCCESS, retVal);
    EXPECT_EQ(2u, mockCmdQueue.taskCount);
    EXPECT_EQ(2u, mockCmdQueue.taskLevel);

    retVal = clEnqueueUnmapMemObject(&mockCmdQueue, image.get(), data, 0, NULL, NULL);
    EXPECT_EQ(3u, mockCmdQueue.taskCount);
    EXPECT_EQ(3u, mockCmdQueue.taskLevel);
}

HWTEST_F(EnqueueMapImageTest, givenSharingHandlerWhenReadOnlyMapAndUnmapOnNonTiledImageIsCalledThenMakeGpuCopy) {
    std::unique_ptr<Image> image(ImageHelperUlt<ImageUseHostPtr<Image1dDefaults>>::create(context));
    ASSERT_NE(nullptr, image);
    image->setSharingHandler(new SharingHandler());
    EXPECT_FALSE(image->isTiledAllocation());

    auto &csr = pDevice->getUltCommandStreamReceiver<FamilyType>();
    csr.taskCount = 1;
    csr.taskLevel = 1;

    MockCommandQueueHw<FamilyType> mockCmdQueue(context, pClDevice, nullptr);
    auto &queueCsrBase = mockCmdQueue.getGpgpuCommandStreamReceiver();
    auto &queueUltCsr = static_cast<UltCommandStreamReceiver<FamilyType> &>(queueCsrBase);
    queueUltCsr.taskCount = 1;
    queueUltCsr.taskLevel = 1;
    mockCmdQueue.taskCount = 1;
    mockCmdQueue.taskLevel = 1;

    size_t origin[] = {0, 0, 0};
    size_t region[] = {1, 1, 1};
    void *data = clEnqueueMapImage(&mockCmdQueue, image.get(), CL_TRUE, CL_MAP_READ, origin, region, nullptr, nullptr, 0, NULL, NULL, &retVal);
    EXPECT_NE(nullptr, data);
    EXPECT_EQ(CL_SUCCESS, retVal);
    EXPECT_EQ(2u, mockCmdQueue.taskCount);
    EXPECT_EQ(2u, mockCmdQueue.taskLevel);

    retVal = clEnqueueUnmapMemObject(&mockCmdQueue, image.get(), data, 0, NULL, NULL);
    EXPECT_EQ(2u, mockCmdQueue.taskCount);
    EXPECT_EQ(2u, mockCmdQueue.taskLevel);
}

HWTEST_F(EnqueueMapImageTest, givenImageWithouUsetHostPtrFlagWhenMappedOnCpuThenSetAllMapProperties) {
    std::unique_ptr<Image> image(ImageHelperUlt<Image1dDefaults>::create(context));
    ASSERT_NE(nullptr, image);
    EXPECT_TRUE(image->mappingOnCpuAllowed());

    size_t origin[] = {2, 0, 0};
    size_t region[] = {2, 1, 1};
    void *mappedPtr = clEnqueueMapImage(pCmdQ, image.get(), CL_TRUE, CL_MAP_READ, origin, region, nullptr, nullptr, 0, NULL, NULL, &retVal);
    EXPECT_NE(nullptr, mappedPtr);

    MapInfo mappedInfo;
    auto success = image->findMappedPtr(mappedPtr, mappedInfo);
    EXPECT_TRUE(success);
    EXPECT_NE(nullptr, mappedInfo.ptr);

    EXPECT_EQ(origin[0], mappedInfo.offset[0]);
    EXPECT_EQ(origin[1], mappedInfo.offset[1]);
    EXPECT_EQ(origin[2], mappedInfo.offset[2]);

    EXPECT_EQ(region[0], mappedInfo.size[0]);
    EXPECT_EQ(region[1], mappedInfo.size[1]);
    EXPECT_EQ(region[2], mappedInfo.size[2]);

    auto expectedPtr = ptrOffset(image->getCpuAddressForMapping(), image->calculateOffsetForMapping(mappedInfo.offset, 0u));

    EXPECT_EQ(mappedPtr, expectedPtr);
}

HWTEST_F(EnqueueMapImageTest, givenImageWithUseHostPtrFlagWhenMappedOnCpuThenSetAllMapProperties) {
    std::unique_ptr<Image> image(ImageHelperUlt<ImageUseHostPtr<Image1dDefaults>>::create(context));
    ASSERT_NE(nullptr, image);
    EXPECT_TRUE(image->mappingOnCpuAllowed());

    size_t origin[] = {2, 0, 0};
    size_t region[] = {2, 1, 1};
    void *mappedPtr = clEnqueueMapImage(pCmdQ, image.get(), CL_TRUE, CL_MAP_READ, origin, region, nullptr, nullptr, 0, NULL, NULL, &retVal);
    EXPECT_NE(nullptr, mappedPtr);

    MapInfo mappedInfo;
    auto success = image->findMappedPtr(mappedPtr, mappedInfo);
    EXPECT_TRUE(success);
    EXPECT_NE(nullptr, mappedInfo.ptr);

    EXPECT_EQ(origin[0], mappedInfo.offset[0]);
    EXPECT_EQ(origin[1], mappedInfo.offset[1]);
    EXPECT_EQ(origin[2], mappedInfo.offset[2]);

    EXPECT_EQ(region[0], mappedInfo.size[0]);
    EXPECT_EQ(region[1], mappedInfo.size[1]);
    EXPECT_EQ(region[2], mappedInfo.size[2]);

    auto expectedPtr = ptrOffset(image->getCpuAddressForMapping(), image->calculateOffsetForMapping(mappedInfo.offset, 0u));

    EXPECT_EQ(mappedPtr, expectedPtr);
}

TEST_F(EnqueueMapImageTest, givenBlockedCommandQueueWhenBlockingMapWith2DImageIsEnqueuedAndEventAsynchrounouslyCompletedThenEnqueueFinishesWithoutStall) {
    auto mapFlags = CL_MAP_READ;
    const size_t origin[3] = {0, 0, 0};
    const size_t region[3] = {1, 1, 1};
    size_t imageRowPitch = 0;
    size_t imageSlicePitch = 0;

    class MockEventWithSetCompleteOnUpdate : public Event {
      public:
        MockEventWithSetCompleteOnUpdate(CommandQueue *cmdQueue, cl_command_type cmdType,
                                         TaskCountType taskLevel, TaskCountType taskCount) : Event(cmdQueue, cmdType, taskLevel, taskCount) {
        }
        void updateExecutionStatus() override {
            setStatus(CL_COMPLETE);
        }
    };
    MockEventWithSetCompleteOnUpdate blockingEvent(pCmdQ, CL_COMMAND_NDRANGE_KERNEL, 0, 1);

    cl_event blockingClEvent = &blockingEvent;

    int32_t initialRefCountCmdQ = pCmdQ->getRefInternalCount();

    auto ptr = pCmdQ->enqueueMapImage(
        image,
        true,
        mapFlags,
        origin,
        region,
        &imageRowPitch,
        &imageSlicePitch,
        1,
        &blockingClEvent,
        nullptr,
        retVal);
    EXPECT_NE(nullptr, ptr);
    EXPECT_EQ(CL_SUCCESS, retVal);
    EXPECT_EQ(initialRefCountCmdQ, pCmdQ->getRefInternalCount());
}

TEST_F(EnqueueMapImageTest, givenBlockedCommandQueueWhenBlockingMapWith1DImageIsEnqueuedAndEventAsynchrounouslyCompletedThenEnqueueFinishesWithoutStall) {
    auto mapFlags = CL_MAP_READ;
    const size_t origin[3] = {0, 0, 0};
    const size_t region[3] = {1, 1, 1};
    size_t imageRowPitch = 0;
    size_t imageSlicePitch = 0;

    Image *image1D = ImageHelperUlt<ImageUseHostPtr<Image1dDefaults>>::create(context);

    ASSERT_NE(nullptr, image1D);
    class MockEventWithSetCompleteOnUpdate : public Event {
      public:
        MockEventWithSetCompleteOnUpdate(CommandQueue *cmdQueue, cl_command_type cmdType,
                                         TaskCountType taskLevel, TaskCountType taskCount) : Event(cmdQueue, cmdType, taskLevel, taskCount) {
        }
        void updateExecutionStatus() override {
            setStatus(CL_COMPLETE);
        }
    };
    MockEventWithSetCompleteOnUpdate blockingEvent(pCmdQ, CL_COMMAND_NDRANGE_KERNEL, 0, 1);

    cl_event blockingClEvent = &blockingEvent;

    int32_t initialRefCountCmdQ = pCmdQ->getRefInternalCount();

    auto ptr = pCmdQ->enqueueMapImage(
        image1D,
        true,
        mapFlags,
        origin,
        region,
        &imageRowPitch,
        &imageSlicePitch,
        1,
        &blockingClEvent,
        nullptr,
        retVal);
    EXPECT_NE(nullptr, ptr);
    EXPECT_EQ(CL_SUCCESS, retVal);

    EXPECT_EQ(initialRefCountCmdQ, pCmdQ->getRefInternalCount());
    delete image1D;
}

TEST_F(EnqueueMapImageTest, givenBlockedCommandQueueWhenBlockingCpuMapIsCalledThenReturnRowPitchAndSlicePitch) {
    const size_t origin[3] = {0, 0, 0};
    const size_t region[3] = {1, 1, 1};
    size_t retImageRowPitch = 0;
    size_t retImageSlicePitch = 0;

    struct MyMockUserEvent : public UserEvent {
        MyMockUserEvent() : UserEvent(nullptr) {}
        void updateExecutionStatus() override {
            setStatus(CL_COMPLETE);
        }
    };

    std::unique_ptr<Image> image(ImageHelperUlt<Image1dArrayDefaults>::create(context));
    EXPECT_TRUE(image->mappingOnCpuAllowed());

    MyMockUserEvent blockingEvent;
    cl_event blockingClEvent = &blockingEvent;

    pCmdQ->enqueueMapImage(image.get(), true, CL_MAP_READ, origin, region,
                           &retImageRowPitch, &retImageSlicePitch,
                           1, &blockingClEvent, nullptr, retVal);
    EXPECT_EQ(CL_SUCCESS, retVal);

    EXPECT_NE(0u, retImageRowPitch);
    EXPECT_NE(0u, retImageSlicePitch);

    image.reset(ImageHelperUlt<Image1dDefaults>::create(context));
    pCmdQ->enqueueMapImage(image.get(), true, CL_MAP_READ, origin, region,
                           &retImageRowPitch, &retImageSlicePitch,
                           1, &blockingClEvent, nullptr, retVal);
    EXPECT_EQ(CL_SUCCESS, retVal);

    EXPECT_NE(0u, retImageRowPitch);
    EXPECT_EQ(0u, retImageSlicePitch);
}

TEST_F(EnqueueMapImageTest, givenZeroCopyImageWhenMappedOnCpuThenReturnImageRowAndSlicePitch) {
    const size_t origin[3] = {0, 0, 0};
    const size_t region[3] = {1, 1, 1};
    size_t retImageRowPitch = 0;
    size_t retImageSlicePitch = 0;

    std::unique_ptr<Image> image(ImageHelperUlt<Image1dArrayDefaults>::create(context));
    EXPECT_TRUE(image->mappingOnCpuAllowed());
    EXPECT_TRUE(image->isMemObjZeroCopy());

    pCmdQ->enqueueMapImage(image.get(), true, CL_MAP_READ, origin, region,
                           &retImageRowPitch, &retImageSlicePitch,
                           0, nullptr, nullptr, retVal);
    EXPECT_EQ(CL_SUCCESS, retVal);

    EXPECT_EQ(image->getImageDesc().image_row_pitch, retImageRowPitch);
    EXPECT_EQ(image->getImageDesc().image_slice_pitch, retImageSlicePitch);
}

TEST_F(EnqueueMapImageTest, givenNonZeroCopyImageWhenMappedOnCpuThenReturnHostRowAndSlicePitch) {
    const size_t origin[3] = {0, 0, 0};
    const size_t region[3] = {1, 1, 1};
    size_t retImageRowPitch = 0;
    size_t retImageSlicePitch = 0;

    std::unique_ptr<Image> image(ImageHelperUlt<ImageUseHostPtr<Image1dArrayDefaults>>::create(context));
    EXPECT_TRUE(image->mappingOnCpuAllowed());
    EXPECT_FALSE(image->isMemObjZeroCopy());

    pCmdQ->enqueueMapImage(image.get(), true, CL_MAP_READ, origin, region,
                           &retImageRowPitch, &retImageSlicePitch,
                           0, nullptr, nullptr, retVal);
    EXPECT_EQ(CL_SUCCESS, retVal);

    EXPECT_EQ(image->getHostPtrRowPitch(), retImageRowPitch);
    EXPECT_EQ(image->getHostPtrSlicePitch(), retImageSlicePitch);
}

TEST_F(EnqueueMapImageTest, givenZeroCopyImageWhenMappedOnGpuThenReturnHostRowAndSlicePitch) {
    const size_t origin[3] = {0, 0, 0};
    const size_t region[3] = {1, 1, 1};
    size_t retImageRowPitch = 0;
    size_t retImageSlicePitch = 0;

    std::unique_ptr<Image> image(ImageHelperUlt<Image1dArrayDefaults>::create(context));
    image->setSharingHandler(new SharingHandler());
    EXPECT_FALSE(image->mappingOnCpuAllowed());
    EXPECT_TRUE(image->isMemObjZeroCopy());

    pCmdQ->enqueueMapImage(image.get(), true, CL_MAP_READ, origin, region,
                           &retImageRowPitch, &retImageSlicePitch,
                           0, nullptr, nullptr, retVal);
    EXPECT_EQ(CL_SUCCESS, retVal);

    EXPECT_EQ(image->getHostPtrRowPitch(), retImageRowPitch);
    EXPECT_EQ(image->getHostPtrSlicePitch(), retImageSlicePitch);
}

TEST_F(EnqueueMapImageTest, givenNonZeroCopyImageWhenMappedOnGpuThenReturnHostRowAndSlicePitch) {
    const size_t origin[3] = {0, 0, 0};
    const size_t region[3] = {1, 1, 1};
    size_t retImageRowPitch = 0;
    size_t retImageSlicePitch = 0;

    std::unique_ptr<Image> image(ImageHelperUlt<ImageUseHostPtr<Image1dArrayDefaults>>::create(context));
    image->setSharingHandler(new SharingHandler());
    EXPECT_FALSE(image->mappingOnCpuAllowed());
    EXPECT_FALSE(image->isMemObjZeroCopy());

    pCmdQ->enqueueMapImage(image.get(), true, CL_MAP_READ, origin, region,
                           &retImageRowPitch, &retImageSlicePitch,
                           0, nullptr, nullptr, retVal);
    EXPECT_EQ(CL_SUCCESS, retVal);

    EXPECT_EQ(image->getHostPtrRowPitch(), retImageRowPitch);
    EXPECT_EQ(image->getHostPtrSlicePitch(), retImageSlicePitch);
}

TEST_F(EnqueueMapImageTest, givenMipMapImageWhenMappedThenReturnMipLevelHostRowAndSlicePitch) {
    const size_t origin[4] = {0, 0, 0, 1};
    const size_t region[3] = {1, 1, 1};
    size_t retImageRowPitch = 0;
    size_t retImageSlicePitch = 0;

    cl_image_desc imageDesc = {};
    imageDesc.image_type = CL_MEM_OBJECT_IMAGE3D;
    imageDesc.num_mip_levels = 10;
    imageDesc.image_width = 4;
    imageDesc.image_height = 4;
    imageDesc.image_depth = 4;

    std::unique_ptr<Image> image(ImageHelperUlt<Image3dDefaults>::create(context, &imageDesc));
    image->setSharingHandler(new SharingHandler());
    EXPECT_FALSE(image->mappingOnCpuAllowed());

    pCmdQ->enqueueMapImage(image.get(), true, CL_MAP_READ, origin, region,
                           &retImageRowPitch, &retImageSlicePitch,
                           0, nullptr, nullptr, retVal);
    EXPECT_EQ(CL_SUCCESS, retVal);

    const size_t mipLevelRowPitch = 2 * image->getSurfaceFormatInfo().surfaceFormat.imageElementSizeInBytes;
    EXPECT_EQ(mipLevelRowPitch, retImageRowPitch);
    EXPECT_EQ(2 * mipLevelRowPitch, retImageSlicePitch);
}

TEST_F(EnqueueMapImageTest, givenMipMapImage2dWhenAllMipLevelsAreMappedThenLevelsArePackedInHostMemoryAndMipLevelPitchesAreReturned) {
    cl_image_desc imageDesc = {};
    imageDesc.image_type = CL_MEM_OBJECT_IMAGE2D;
    imageDesc.num_mip_levels = 4;
    imageDesc.image_width = 8;
    imageDesc.image_height = 8;

    std::unique_ptr<Image> image(ImageHelperUlt<Image2dDefaults>::create(context, &imageDesc));
    ASSERT_NE(nullptr, image);
    ASSERT_EQ(4u, image->getSurfaceFormatInfo().surfaceFormat.imageElementSizeInBytes);

    const size_t expectedOffsets[] = {0, 256, 320, 336};
    const size_t expectedRowPitches[] = {32, 16, 8, 4};
    void *mappedPtrs[4] = {};
    for (size_t mipLevel = 0; mipLevel < 4; mipLevel++) {
        const size_t origin[3] = {0, 0, mipLevel};
        const size_t region[3] = {std::max<size_t>(8u >> mipLevel, 1u), std::max<size_t>(8u >> mipLevel, 1u), 1};
        size_t retImageRowPitch = 0;
        size_t retImageSlicePitch = 1;
        mappedPtrs[mipLevel] = pCmdQ->enqueueMapImage(image.get(), true, CL_MAP_READ, origin, region,
                                                      &retImageRowPitch, &retImageSlicePitch,
                                                      0, nullptr, nullptr, retVal);
        EXPECT_EQ(CL_SUCCESS, retVal);
        EXPECT_EQ(expectedRowPitches[mipLevel], retImageRowPitch);
        EXPECT_EQ(0u, retImageSlicePitch);
    }

    for (size_t mipLevel = 0; mipLevel < 4; mipLevel++) {
        EXPECT_EQ(ptrOffset(mappedPtrs[0], expectedOffsets[mipLevel]), mappedPtrs[mipLevel]);
    }
    EXPECT_LE(expectedOffsets[3] + expectedRowPitches[3], image->getMapAllocation(pClDevice->getRootDeviceIndex())->getUnderlyingBufferSize());

    for (auto mappedPtr : mappedPtrs) {
        EXPECT_EQ(CL_SUCCESS, pCmdQ->enqueueUnmapMemObject(image.get(), mappedPtr, 0, nullptr, nullptr));
    }
}

TEST_F(EnqueueMapImageTest, givenMipMapImage2dWhenAdjacentMipLevelsAreMappedForWriteInReverseOrderThenBothMapsSucceed) {
    cl_image_desc imageDesc = {};
    imageDesc.image_type = CL_MEM_OBJECT_IMAGE2D;
    imageDesc.num_mip_levels = 2;
    imageDesc.image_width = 8;
    imageDesc.image_height = 8;

    std::unique_ptr<Image> image(ImageHelperUlt<Image2dDefaults>::create(context, &imageDesc));
    ASSERT_NE(nullptr, image);

    void *mappedPtrs[2] = {};
    for (size_t mipLevel = 2; mipLevel-- > 0;) {
        const size_t origin[3] = {0, 0, mipLevel};
        const size_t region[3] = {8u >> mipLevel, 8u >> mipLevel, 1};
        mappedPtrs[mipLevel] = pCmdQ->enqueueMapImage(image.get(), true, CL_MAP_WRITE, origin, region,
                                                      nullptr, nullptr, 0, nullptr, nullptr, retVal);
        EXPECT_EQ(CL_SUCCESS, retVal);
        EXPECT_NE(nullptr, mappedPtrs[mipLevel]);
    }

    for (auto mappedPtr : mappedPtrs) {
        EXPECT_EQ(CL_SUCCESS, pCmdQ->enqueueUnmapMemObject(image.get(), mappedPtr, 0, nullptr, nullptr));
    }
}

TEST_F(EnqueueMapImageTest, givenMipMapImage2dWhenAdjacentMipLevelsAreMappedForWriteThenBothMapsSucceed) {
    cl_image_desc imageDesc = {};
    imageDesc.image_type = CL_MEM_OBJECT_IMAGE2D;
    imageDesc.num_mip_levels = 2;
    imageDesc.image_width = 8;
    imageDesc.image_height = 8;

    std::unique_ptr<Image> image(ImageHelperUlt<Image2dDefaults>::create(context, &imageDesc));
    ASSERT_NE(nullptr, image);

    void *mappedPtrs[2] = {};
    for (size_t mipLevel = 0; mipLevel < 2; mipLevel++) {
        const size_t origin[3] = {0, 0, mipLevel};
        const size_t region[3] = {8u >> mipLevel, 8u >> mipLevel, 1};
        mappedPtrs[mipLevel] = pCmdQ->enqueueMapImage(image.get(), true, CL_MAP_WRITE, origin, region,
                                                      nullptr, nullptr, 0, nullptr, nullptr, retVal);
        EXPECT_EQ(CL_SUCCESS, retVal);
        EXPECT_NE(nullptr, mappedPtrs[mipLevel]);
    }

    for (auto mappedPtr : mappedPtrs) {
        EXPECT_EQ(CL_SUCCESS, pCmdQ->enqueueUnmapMemObject(image.get(), mappedPtr, 0, nullptr, nullptr));
    }
}

template <typename GfxFamily>
struct MipLevelPitchesRecordingCmdQ : public CommandQueueHw<GfxFamily> {
    MipLevelPitchesRecordingCmdQ(Context *context, ClDevice *device) : CommandQueueHw<GfxFamily>(context, device, nullptr, false) {}

    cl_int enqueueReadImage(Image *srcImage, cl_bool blockingRead, const size_t *origin, const size_t *region, size_t rowPitch, size_t slicePitch, void *ptr,
                            GraphicsAllocation *mapAllocation, cl_uint numEventsInWaitList, const cl_event *eventWaitList, cl_event *event) override {
        readRowPitch = rowPitch;
        readSlicePitch = slicePitch;
        return CL_SUCCESS;
    }

    cl_int enqueueWriteImage(Image *dstImage, cl_bool blockingWrite, const size_t *origin, const size_t *region, size_t inputRowPitch,
                             size_t inputSlicePitch, const void *ptr, GraphicsAllocation *mapAllocation, cl_uint numEventsInWaitList, const cl_event *eventWaitList,
                             cl_event *event) override {
        writeRowPitch = inputRowPitch;
        writeSlicePitch = inputSlicePitch;
        return CL_SUCCESS;
    }

    size_t readRowPitch = 0;
    size_t readSlicePitch = 0;
    size_t writeRowPitch = 0;
    size_t writeSlicePitch = 0;
};

HWTEST_F(EnqueueMapImageTest, givenMipMapImageWhenMipLevelIsMappedAndUnmappedThenReadAndWriteUseMipLevelHostPitches) {
    cl_image_desc imageDesc = {};
    imageDesc.image_type = CL_MEM_OBJECT_IMAGE2D_ARRAY;
    imageDesc.num_mip_levels = 4;
    imageDesc.image_width = 8;
    imageDesc.image_height = 8;
    imageDesc.image_array_size = 3;

    std::unique_ptr<Image> image(ImageHelperUlt<Image2dArrayDefaults>::create(context, &imageDesc));
    ASSERT_NE(nullptr, image);
    MipLevelPitchesRecordingCmdQ<FamilyType> cmdQ(context, pClDevice);

    const size_t origin[4] = {0, 0, 1, 2};
    const size_t region[3] = {2, 2, 2};
    auto mappedPtr = cmdQ.enqueueMapImage(image.get(), true, CL_MAP_WRITE, origin, region,
                                          nullptr, nullptr, 0, nullptr, nullptr, retVal);
    EXPECT_EQ(CL_SUCCESS, retVal);
    ASSERT_NE(nullptr, mappedPtr);
    EXPECT_EQ(CL_SUCCESS, cmdQ.enqueueUnmapMemObject(image.get(), mappedPtr, 0, nullptr, nullptr));

    const size_t mipLevelRowPitch = 2 * image->getSurfaceFormatInfo().surfaceFormat.imageElementSizeInBytes;
    const size_t mipLevelSlicePitch = 2 * mipLevelRowPitch;
    EXPECT_EQ(mipLevelRowPitch, cmdQ.readRowPitch);
    EXPECT_EQ(mipLevelSlicePitch, cmdQ.readSlicePitch);
    EXPECT_EQ(mipLevelRowPitch, cmdQ.writeRowPitch);
    EXPECT_EQ(mipLevelSlicePitch, cmdQ.writeSlicePitch);
}

template <typename GfxFamily>
struct OriginRecordingCmdQ : public CommandQueueHw<GfxFamily> {
    OriginRecordingCmdQ(Context *context, ClDevice *device) : CommandQueueHw<GfxFamily>(context, device, nullptr, false) {}

    cl_int enqueueReadImage(Image *srcImage, cl_bool blockingRead, const size_t *origin, const size_t *region, size_t rowPitch, size_t slicePitch, void *ptr,
                            GraphicsAllocation *mapAllocation, cl_uint numEventsInWaitList, const cl_event *eventWaitList, cl_event *event) override {
        std::copy(origin, origin + 3, readOrigin);
        readImageCalled++;
        return CL_SUCCESS;
    }

    cl_int enqueueWriteImage(Image *dstImage, cl_bool blockingWrite, const size_t *origin, const size_t *region, size_t inputRowPitch,
                             size_t inputSlicePitch, const void *ptr, GraphicsAllocation *mapAllocation, cl_uint numEventsInWaitList, const cl_event *eventWaitList,
                             cl_event *event) override {
        std::copy(origin, origin + 3, writeOrigin);
        writeImageCalled++;
        return CL_SUCCESS;
    }

    size_t readOrigin[3] = {};
    size_t writeOrigin[3] = {};
    uint32_t readImageCalled = 0;
    uint32_t writeImageCalled = 0;
};

HWTEST_F(EnqueueMapImageTest, givenImage1dBufferWhenMappedAndUnmappedOnGpuAtNonZeroOriginThenReadAndWriteUseThatOrigin) {
    std::unique_ptr<Image> image(Image1dBufferHelperUlt<>::create(context));
    ASSERT_NE(nullptr, image);
    image->setSharingHandler(new SharingHandler());
    EXPECT_FALSE(image->mappingOnCpuAllowed());
    OriginRecordingCmdQ<FamilyType> cmdQ(context, pClDevice);

    const size_t origin[3] = {3, 0, 0};
    const size_t region[3] = {2, 1, 1};
    auto mappedPtr = cmdQ.enqueueMapImage(image.get(), true, CL_MAP_READ | CL_MAP_WRITE, origin, region,
                                          nullptr, nullptr, 0, nullptr, nullptr, retVal);
    EXPECT_EQ(CL_SUCCESS, retVal);
    ASSERT_NE(nullptr, mappedPtr);
    EXPECT_EQ(CL_SUCCESS, cmdQ.enqueueUnmapMemObject(image.get(), mappedPtr, 0, nullptr, nullptr));

    EXPECT_EQ(1u, cmdQ.readImageCalled);
    EXPECT_EQ(1u, cmdQ.writeImageCalled);
    for (int i = 0; i < 3; i++) {
        EXPECT_EQ(origin[i], cmdQ.readOrigin[i]);
        EXPECT_EQ(origin[i], cmdQ.writeOrigin[i]);
    }
}

TEST_F(EnqueueMapImageTest, givenImage1DArrayWhenEnqueueMapImageIsCalledThenReturnRowAndSlicePitchAreEqual) {
    class MockImage : public Image {
      public:
        MockImage(Context *context, cl_mem_flags flags, GraphicsAllocation *allocation, const ClSurfaceFormatInfo &surfaceFormat,
                  const cl_image_format &imageFormat, const cl_image_desc &imageDesc)
            : Image(context, ClMemoryPropertiesHelper::createMemoryProperties(flags, 0, 0, &context->getDevice(0)->getDevice()), flags, 0,
                    0, nullptr, nullptr,
                    imageFormat, imageDesc,
                    true,
                    GraphicsAllocationHelper::toMultiGraphicsAllocation(allocation),
                    false, 0, 0,
                    surfaceFormat, nullptr) {
        }

        void setImageArg(void *memory, bool isMediaBlockImage, uint32_t mipLevel, uint32_t rootDeviceIndex) override {}
    };

    const size_t origin[3] = {0, 0, 0};
    const size_t region[3] = {1, 1, 1};
    size_t retImageRowPitch = 0;
    size_t retImageSlicePitch = 0;

    cl_mem_flags flags = CL_MEM_READ_ONLY;

    cl_image_desc imageDesc = {};
    imageDesc.image_type = CL_MEM_OBJECT_IMAGE1D_ARRAY;
    imageDesc.image_width = 329;
    imageDesc.image_array_size = 48;
    imageDesc.image_row_pitch = 2688;
    imageDesc.image_slice_pitch = 10752;
    imageDesc.num_mip_levels = 0;

    size_t imgSize = imageDesc.image_slice_pitch * imageDesc.image_array_size;

    cl_image_format imageFormat = {};
    imageFormat.image_channel_order = CL_RGBA;
    imageFormat.image_channel_data_type = CL_UNSIGNED_INT16;

    const ClSurfaceFormatInfo *surfaceFormat = Image::getSurfaceFormatFromTable(flags, &imageFormat);
    auto allocation = context->getMemoryManager()->allocateGraphicsMemoryWithProperties(MockAllocationProperties{context->getDevice(0)->getRootDeviceIndex(), imgSize});
    ASSERT_NE(allocation, nullptr);

    MockImage image(context, flags, allocation, *surfaceFormat, imageFormat, imageDesc);

    EXPECT_TRUE(image.mappingOnCpuAllowed());
    EXPECT_TRUE(image.isMemObjZeroCopy());

    pCmdQ->enqueueMapImage(&image, true, CL_MAP_READ, origin, region,
                           &retImageRowPitch, &retImageSlicePitch,
                           0, nullptr, nullptr, retVal);
    EXPECT_EQ(CL_SUCCESS, retVal);

    EXPECT_EQ(retImageRowPitch, retImageSlicePitch);
}

struct EnqueueMapImageTypeTest : public CommandEnqueueFixture,
                                 public ::testing::Test {

    typedef CommandQueueHwFixture CommandQueueFixture;
    using CommandQueueHwFixture::pCmdQ;

    EnqueueMapImageTypeTest(void) {
    }

    void SetUp() override {
        CommandEnqueueFixture::setUp();
        image = ImageHelperUlt<ImageUseHostPtr<Image2dDefaults>>::create(&context);
    }

    void TearDown() override {
        delete image;
        CommandEnqueueFixture::tearDown();
    }

  protected:
    template <typename FamilyType>
    void enqueueMapImage(cl_bool blocking = CL_TRUE) {
        typedef ImageUseHostPtr<Image2dDefaults> Traits;

        size_t imageRowPitch;
        size_t imageSlicePitch;
        size_t origin[3] = {0, 0, 0};
        size_t region[3] = {Traits::imageDesc.image_width, Traits::imageDesc.image_height, Traits::imageDesc.image_depth};

        cl_int retVal = 0;
        auto mappedPtr = pCmdQ->enqueueMapImage(
            image,
            blocking,
            Traits::flags,
            origin,
            region,
            &imageRowPitch,
            &imageSlicePitch,
            0,
            nullptr,
            nullptr,
            retVal);
        EXPECT_NE(nullptr, mappedPtr);
        EXPECT_EQ(CL_SUCCESS, retVal);

        parseCommands<FamilyType>(*pCmdQ);
    }
    MockContext context;
    Image *image = nullptr;
};

HWTEST2_F(EnqueueMapImageTypeTest, GiveRequirementForPipeControlWorkaroundWhenMappingImageThenAdditionalPipeControlIsProgrammed, IsGen12LP) {
    typedef typename FamilyType::PIPE_CONTROL PIPE_CONTROL;

    // Set taskCount to 1 to call finish on map operation
    pCmdQ->taskCount = 1;
    bool blocking = true;
    enqueueMapImage<FamilyType>(blocking);

    auto itorWalker = find<typename FamilyType::GPGPU_WALKER *>(cmdList.begin(), cmdList.end());

    auto itorStateCacheInvalidation = find<PIPE_CONTROL *>(itorWalker, cmdList.end());
    ASSERT_NE(cmdList.end(), itorStateCacheInvalidation);
    EXPECT_TRUE(genCmdCast<PIPE_CONTROL *>(*itorStateCacheInvalidation)->getStateCacheInvalidationEnable());

    auto itorCmd = find<PIPE_CONTROL *>(++itorStateCacheInvalidation, cmdList.end());
    auto *cmd = (PIPE_CONTROL *)*itorCmd;
    EXPECT_NE(cmdList.end(), itorCmd);

    if (UnitTestHelper<FamilyType>::isPipeControlWArequired(pDevice->getHardwareInfo())) {
        // SKL: two PIPE_CONTROLs following GPGPU_WALKER: first has DcFlush and second has Write HwTag
        EXPECT_FALSE(cmd->getDcFlushEnable());
        // Move to next PPC
        auto itorCmdP = ++((GenCmdList::iterator)itorCmd);
        EXPECT_NE(cmdList.end(), itorCmdP);
        auto itorCmd2 = find<PIPE_CONTROL *>(itorCmdP, cmdList.end());
        cmd = (PIPE_CONTROL *)*itorCmd2;
        EXPECT_TRUE(cmd->getDcFlushEnable());
    } else {
        // single PIPE_CONTROL following GPGPU_WALKER has DcFlush and Write HwTag
        EXPECT_TRUE(cmd->getDcFlushEnable());
    }
}
