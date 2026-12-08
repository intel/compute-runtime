/*
 * Copyright (C) 2023-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/memory_manager/memory_allocation.h"
#include "shared/test/common/mocks/mock_graphics_allocation.h"

#include "opencl/source/cl_device/cl_device.h"
#include "opencl/source/helpers/cl_memory_properties_helpers.h"
#include "opencl/source/sharings/unified/unified_sharing_types.h"
#include "opencl/test/unit_test/api/cl_api_tests.h"
#include "opencl/test/unit_test/mocks/mock_buffer.h"
#include "opencl/test/unit_test/mocks/mock_context.h"

using namespace NEO;

using ClExternalMemoryExtensionTests = ApiTests;

TEST_F(ClExternalMemoryExtensionTests, GivenValidCommandQueueWhenEnqueingAcquireExternalMemObjectsKHRThenSuccessIsReturned) {
    auto retVal = clEnqueueAcquireExternalMemObjectsKHR(
        pCommandQueue,
        0,
        nullptr,
        0,
        nullptr,
        nullptr);
    EXPECT_EQ(CL_SUCCESS, retVal);
}

TEST_F(ClExternalMemoryExtensionTests, GivenValidCommandQueueWhenEnqueingReleaseExternalMemObjectsKHRThenSuccessIsReturned) {
    auto retVal = clEnqueueReleaseExternalMemObjectsKHR(
        pCommandQueue,
        0,
        nullptr,
        0,
        nullptr,
        nullptr);
    EXPECT_EQ(CL_SUCCESS, retVal);
}

TEST_F(ClExternalMemoryExtensionTests, GivenInvalidValueWhenEnqueingExternalMemObjectsKHRThenInvalidValueErrorIsReturned) {
    auto retVal = clEnqueueExternalMemObjectsKHR(
        pCommandQueue,
        1,
        nullptr,
        0,
        nullptr,
        nullptr);
    EXPECT_EQ(CL_INVALID_VALUE, retVal);

    retVal = clEnqueueExternalMemObjectsKHR(
        pCommandQueue,
        0,
        reinterpret_cast<cl_mem *>(pCommandQueue),
        0,
        nullptr,
        nullptr);
    EXPECT_EQ(CL_INVALID_VALUE, retVal);
}

TEST_F(ClExternalMemoryExtensionTests, GivenInvalidMemObjectsWhenEnqueingExternalMemObjectsKHRThenInvalidMemObjectErrorIsReturned) {
    auto retVal = clEnqueueExternalMemObjectsKHR(
        pCommandQueue,
        1,
        reinterpret_cast<cl_mem *>(pCommandQueue),
        0,
        nullptr,
        nullptr);
    EXPECT_EQ(CL_INVALID_MEM_OBJECT, retVal);
}

TEST_F(ClExternalMemoryExtensionTests, GivenValidInputsWhenEnqueingExternalMemObjectsKHRThenSuccessIsReturned) {
    auto retVal = CL_SUCCESS;

    auto buffer = clCreateBuffer(
        pContext,
        CL_MEM_READ_WRITE,
        16,
        nullptr,
        &retVal);
    EXPECT_EQ(CL_SUCCESS, retVal);
    EXPECT_NE(nullptr, buffer);

    auto userEvent = clCreateUserEvent(
        pContext,
        &retVal);

    retVal = clEnqueueExternalMemObjectsKHR(
        pCommandQueue,
        1,
        &buffer,
        1,
        &userEvent,
        nullptr);
    EXPECT_EQ(CL_SUCCESS, retVal);

    retVal = clReleaseMemObject(buffer);
    EXPECT_EQ(CL_SUCCESS, retVal);

    retVal = clReleaseEvent(userEvent);
    EXPECT_EQ(CL_SUCCESS, retVal);
}

TEST_F(ClExternalMemoryExtensionTests, GivenNullCommandQueueWhenEnqueingExternalMemObjectsKHRThenInvalidCommandQueueErrorIsReturned) {
    auto retVal = clEnqueueExternalMemObjectsKHR(
        nullptr,
        0,
        nullptr,
        0,
        nullptr,
        nullptr);
    EXPECT_EQ(CL_INVALID_COMMAND_QUEUE, retVal);
}

TEST_F(ClExternalMemoryExtensionTests, GivenInvalidEventWaitListWhenEnqueingExternalMemObjectsKHRThenInvalidEventWaitListErrorIsReturned) {
    auto retVal = clEnqueueExternalMemObjectsKHR(
        pCommandQueue,
        0,
        nullptr,
        1,
        nullptr,
        nullptr);
    EXPECT_EQ(CL_INVALID_EVENT_WAIT_LIST, retVal);

    retVal = clEnqueueExternalMemObjectsKHR(
        pCommandQueue,
        0,
        nullptr,
        0,
        reinterpret_cast<cl_event *>(pCommandQueue),
        nullptr);
    EXPECT_EQ(CL_INVALID_EVENT_WAIT_LIST, retVal);

    retVal = clEnqueueExternalMemObjectsKHR(
        pCommandQueue,
        0,
        nullptr,
        1,
        reinterpret_cast<cl_event *>(pCommandQueue),
        nullptr);
    EXPECT_EQ(CL_INVALID_EVENT_WAIT_LIST, retVal);
}

TEST_F(ClExternalMemoryExtensionTests, GivenUserEventWithErrorStatusWhenEnqueingExternalMemObjectsKHRThenExecStatusErrorForEventsInWaitListIsReturned) {
    auto userEvent = clCreateUserEvent(
        pContext,
        &retVal);

    retVal = clSetUserEventStatus(userEvent, -1);
    ASSERT_EQ(CL_SUCCESS, retVal);

    retVal = clEnqueueExternalMemObjectsKHR(
        pCommandQueue,
        0,
        nullptr,
        1,
        &userEvent,
        nullptr);
    ASSERT_EQ(CL_EXEC_STATUS_ERROR_FOR_EVENTS_IN_WAIT_LIST, retVal);

    retVal = clReleaseEvent(userEvent);
    EXPECT_EQ(CL_SUCCESS, retVal);
}

struct ClExternalMemoryExportTests : ApiTests {
    void SetUp() override {
        ApiTests::SetUp();
        pDevice->deviceInfo.externalMemoryExportHandleTypes = {CL_EXTERNAL_MEMORY_HANDLE_DMA_BUF_KHR};
    }
};

TEST_F(ClExternalMemoryExportTests, GivenUnsupportedExportHandleTypeWhenCreatingBufferThenInvalidPropertyIsReturned) {
    cl_mem_properties properties[] = {
        CL_MEM_EXTERNAL_MEMORY_EXPORT_HANDLE_TYPE_INTEL,
        static_cast<cl_mem_properties>(0x1234),
        0};

    auto buffer = clCreateBufferWithProperties(pContext, properties, CL_MEM_READ_WRITE, 4096, nullptr, &retVal);
    EXPECT_EQ(CL_INVALID_PROPERTY, retVal);
    EXPECT_EQ(nullptr, buffer);
}

TEST_F(ClExternalMemoryExportTests, GivenZeroExportHandleTypeWhenCreatingBufferThenBufferIsCreatedAndIsNotShareable) {
    cl_mem_properties properties[] = {
        CL_MEM_EXTERNAL_MEMORY_EXPORT_HANDLE_TYPE_INTEL,
        0,
        0};

    auto buffer = clCreateBufferWithProperties(pContext, properties, CL_MEM_READ_WRITE, 4096, nullptr, &retVal);
    ASSERT_EQ(CL_SUCCESS, retVal);
    ASSERT_NE(nullptr, buffer);

    cl_external_memory_handle_type_khr handleType = 0xdeadbeef;
    retVal = clGetMemObjectInfo(buffer, CL_MEM_EXTERNAL_MEMORY_EXPORT_HANDLE_TYPE_INTEL, sizeof(handleType), &handleType, nullptr);
    EXPECT_EQ(CL_SUCCESS, retVal);
    EXPECT_EQ(0u, handleType);

    const auto supportedType = static_cast<cl_mem_info>(pDevice->getDeviceInfo().externalMemoryExportHandleTypes[0]);
    size_t handleSizeRet = 0;
    retVal = clGetMemObjectInfo(buffer, supportedType, 0, nullptr, &handleSizeRet);
    EXPECT_EQ(CL_INVALID_VALUE, retVal);

    cl_mem_properties propertiesRet[3] = {};
    size_t propertiesSizeRet = 0;
    retVal = clGetMemObjectInfo(buffer, CL_MEM_PROPERTIES, sizeof(propertiesRet), propertiesRet, &propertiesSizeRet);
    EXPECT_EQ(CL_SUCCESS, retVal);
    EXPECT_EQ(sizeof(properties), propertiesSizeRet);
    EXPECT_EQ(0, memcmp(properties, propertiesRet, sizeof(properties)));

    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(buffer));
}

TEST_F(ClExternalMemoryExportTests, GivenZeroExportHandleTypeAndImportHandleWhenParsingPropertiesThenImportIsAccepted) {
    cl_mem_properties properties[] = {
        CL_MEM_EXTERNAL_MEMORY_EXPORT_HANDLE_TYPE_INTEL,
        0,
        CL_EXTERNAL_MEMORY_HANDLE_DMA_BUF_KHR,
        static_cast<cl_mem_properties>(1),
        0};
    MemoryProperties memoryProperties;
    cl_mem_flags flags = CL_MEM_READ_WRITE;
    cl_mem_flags_intel flagsIntel = 0;
    cl_mem_alloc_flags_intel allocFlags = 0;

    EXPECT_TRUE(ClMemoryPropertiesHelper::parseMemoryProperties(properties, memoryProperties, flags, flagsIntel, allocFlags,
                                                                ClMemoryPropertiesHelper::ObjType::buffer, *pContext));
    EXPECT_EQ(static_cast<uint64_t>(UnifiedSharingHandleType::linuxFd), memoryProperties.handleType);
    EXPECT_EQ(1u, memoryProperties.handle);
    EXPECT_EQ(0u, memoryProperties.exportHandleType);
    EXPECT_FALSE(memoryProperties.flags.shareable);
}

TEST_F(ClExternalMemoryExportTests, GivenBothImportAndExportHandleTypesWhenCreatingBufferThenInvalidPropertyIsReturned) {
    cl_mem_properties properties[] = {
        CL_MEM_EXTERNAL_MEMORY_EXPORT_HANDLE_TYPE_INTEL,
        static_cast<cl_mem_properties>(pDevice->getDeviceInfo().externalMemoryExportHandleTypes[0]),
        CL_EXTERNAL_MEMORY_HANDLE_DMA_BUF_KHR,
        static_cast<cl_mem_properties>(1),
        0};

    auto buffer = clCreateBufferWithProperties(pContext, properties, CL_MEM_READ_WRITE, 4096, nullptr, &retVal);
    EXPECT_EQ(CL_INVALID_PROPERTY, retVal);
    EXPECT_EQ(nullptr, buffer);
}

TEST_F(ClExternalMemoryExportTests, GivenShareableBufferWhenQueryingExportHandleTypeThenSupportedTypeIsReturned) {
    cl_mem_properties properties[] = {
        CL_MEM_EXTERNAL_MEMORY_EXPORT_HANDLE_TYPE_INTEL,
        static_cast<cl_mem_properties>(pDevice->getDeviceInfo().externalMemoryExportHandleTypes[0]),
        0};

    auto buffer = clCreateBufferWithProperties(pContext, properties, CL_MEM_READ_WRITE, 4096, nullptr, &retVal);
    ASSERT_EQ(CL_SUCCESS, retVal);
    ASSERT_NE(nullptr, buffer);

    cl_external_memory_handle_type_khr handleType = 0;
    size_t paramValueSizeRet = 0;
    retVal = clGetMemObjectInfo(buffer, CL_MEM_EXTERNAL_MEMORY_EXPORT_HANDLE_TYPE_INTEL, sizeof(handleType), &handleType, &paramValueSizeRet);
    EXPECT_EQ(CL_SUCCESS, retVal);
    EXPECT_EQ(sizeof(handleType), paramValueSizeRet);
    EXPECT_EQ(pDevice->getDeviceInfo().externalMemoryExportHandleTypes[0], handleType);

    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(buffer));
}

TEST_F(ClExternalMemoryExportTests, GivenNonShareableBufferWhenQueryingExportHandleTypeThenZeroIsReturned) {
    auto buffer = clCreateBuffer(pContext, CL_MEM_READ_WRITE, 4096, nullptr, &retVal);
    ASSERT_EQ(CL_SUCCESS, retVal);
    ASSERT_NE(nullptr, buffer);

    cl_external_memory_handle_type_khr handleType = 0xdeadbeef;
    retVal = clGetMemObjectInfo(buffer, CL_MEM_EXTERNAL_MEMORY_EXPORT_HANDLE_TYPE_INTEL, sizeof(handleType), &handleType, nullptr);
    EXPECT_EQ(CL_SUCCESS, retVal);
    EXPECT_EQ(0u, handleType);

    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(buffer));
}

struct ClExternalMemoryExportHandleQueryTests : ClExternalMemoryExportTests {
    cl_mem createExportableBuffer() {
        cl_mem_properties properties[] = {CL_MEM_EXTERNAL_MEMORY_EXPORT_HANDLE_TYPE_INTEL, static_cast<cl_mem_properties>(exportType()), 0};
        return clCreateBufferWithProperties(pContext, properties, CL_MEM_READ_WRITE, 4096, nullptr, &retVal);
    }

    cl_external_memory_handle_type_khr exportType() const {
        return pDevice->getDeviceInfo().externalMemoryExportHandleTypes[0];
    }

    cl_external_memory_handle_type_khr otherType() const {
        return (exportType() == CL_EXTERNAL_MEMORY_HANDLE_DMA_BUF_KHR) ? CL_EXTERNAL_MEMORY_HANDLE_OPAQUE_WIN32_KHR : CL_EXTERNAL_MEMORY_HANDLE_DMA_BUF_KHR;
    }
};

TEST_F(ClExternalMemoryExportHandleQueryTests, GivenShareableBufferWhenQueryingHandleOfAnotherTypeThenInvalidValueIsReturned) {
    auto buffer = createExportableBuffer();
    ASSERT_EQ(CL_SUCCESS, retVal);

    uint64_t value = 0x1234u;
    EXPECT_EQ(CL_INVALID_VALUE, clGetMemObjectInfo(buffer, otherType(), sizeof(value), &value, nullptr));
    EXPECT_EQ(0x1234u, value);

    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(buffer));
}

TEST_F(ClExternalMemoryExportHandleQueryTests, GivenNonShareableBufferWhenQueryingExportHandleThenInvalidValueIsReturned) {
    auto buffer = clCreateBuffer(pContext, CL_MEM_READ_WRITE, 4096, nullptr, &retVal);
    ASSERT_EQ(CL_SUCCESS, retVal);

    uint64_t value = 0x1234u;
    EXPECT_EQ(CL_INVALID_VALUE, clGetMemObjectInfo(buffer, exportType(), sizeof(value), &value, nullptr));
    EXPECT_EQ(0x1234u, value);

    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(buffer));
}

TEST_F(ClExternalMemoryExportHandleQueryTests, GivenBufferExportableAsEitherHandleTypeWhenQueryingExportHandleSizeOnlyThenSizeOfThatHandleTypeIsReturned) {
    auto &exportHandleTypes = pDevice->deviceInfo.externalMemoryExportHandleTypes;
    VariableBackup<StackVec<cl_external_memory_handle_type_khr, 1>> exportHandleTypesBackup{&exportHandleTypes};

    for (auto [handleType, expectedSize] : {std::pair<cl_external_memory_handle_type_khr, size_t>{CL_EXTERNAL_MEMORY_HANDLE_DMA_BUF_KHR, sizeof(int)},
                                            std::pair<cl_external_memory_handle_type_khr, size_t>{CL_EXTERNAL_MEMORY_HANDLE_OPAQUE_WIN32_KHR, sizeof(void *)}}) {
        exportHandleTypes = {handleType};
        auto buffer = createExportableBuffer();
        ASSERT_EQ(CL_SUCCESS, retVal);

        size_t sizeRet = 0u;
        EXPECT_EQ(CL_SUCCESS, clGetMemObjectInfo(buffer, handleType, 0u, nullptr, &sizeRet));
        EXPECT_EQ(expectedSize, sizeRet);

        EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(buffer));
    }
}

TEST_F(ClExternalMemoryExportHandleQueryTests, GivenTooSmallValueWhenQueryingExportHandleThenInvalidValueIsReturned) {
    auto buffer = createExportableBuffer();
    ASSERT_EQ(CL_SUCCESS, retVal);

    uint8_t value = 0u;
    EXPECT_EQ(CL_INVALID_VALUE, clGetMemObjectInfo(buffer, exportType(), sizeof(value), &value, nullptr));

    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(buffer));
}

TEST_F(ClExternalMemoryExportHandleQueryTests, GivenAllocationWithoutInternalHandleWhenQueryingExportHandleThenOutOfResourcesIsReturned) {
    auto buffer = createExportableBuffer();
    ASSERT_EQ(CL_SUCCESS, retVal);
    auto allocation = static_cast<MemoryAllocation *>(castToObject<Buffer>(buffer)->getGraphicsAllocation(pDevice->getRootDeviceIndex()));
    ASSERT_NE(nullptr, allocation);
    allocation->internalHandle = std::numeric_limits<uint64_t>::max();

    uint64_t value = 0u;
    EXPECT_EQ(CL_OUT_OF_RESOURCES, clGetMemObjectInfo(buffer, exportType(), sizeof(value), &value, nullptr));

    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(buffer));
}

TEST_F(ClExternalMemoryExportHandleQueryTests, GivenShareableBufferWhenQueryingExportHandleThenBufferIsLockedOnlyWhileInternalHandleIsObtained) {
    struct OwnershipCheckingAllocation : MockGraphicsAllocation {
        using MockGraphicsAllocation::MockGraphicsAllocation;
        int peekInternalHandle(MemoryManager *memoryManager, uint64_t &handle, void *reservedHandleData) override {
            ownedDuringPeek = memObj->hasOwnership();
            handle = 1u;
            return 0;
        }
        MemObj *memObj = nullptr;
        bool ownedDuringPeek = false;
    };

    auto buffer = createExportableBuffer();
    ASSERT_EQ(CL_SUCCESS, retVal);
    auto mockBuffer = static_cast<MockBuffer *>(castToObject<Buffer>(buffer));
    auto originalAllocation = mockBuffer->getGraphicsAllocation(pDevice->getRootDeviceIndex());
    OwnershipCheckingAllocation allocation(pDevice->getRootDeviceIndex(), nullptr, MemoryConstants::pageSize);
    allocation.memObj = mockBuffer;
    mockBuffer->multiGraphicsAllocation.addAllocation(&allocation);

    size_t sizeRet = 0u;
    EXPECT_EQ(CL_SUCCESS, clGetMemObjectInfo(buffer, exportType(), 0u, nullptr, &sizeRet));
    EXPECT_TRUE(allocation.ownedDuringPeek);
    EXPECT_FALSE(mockBuffer->hasOwnership());

    mockBuffer->multiGraphicsAllocation.addAllocation(originalAllocation);
    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(buffer));
}

TEST_F(ClExternalMemoryExportHandleQueryTests, GivenShareableBufferWhenQueryingPropertiesThenExportPropertyIsReturned) {
    auto buffer = createExportableBuffer();
    ASSERT_EQ(CL_SUCCESS, retVal);

    cl_mem_properties properties[3] = {};
    size_t sizeRet = 0u;
    EXPECT_EQ(CL_SUCCESS, clGetMemObjectInfo(buffer, CL_MEM_PROPERTIES, sizeof(properties), properties, &sizeRet));
    EXPECT_EQ(sizeof(properties), sizeRet);
    EXPECT_EQ(static_cast<cl_mem_properties>(CL_MEM_EXTERNAL_MEMORY_EXPORT_HANDLE_TYPE_INTEL), properties[0]);
    EXPECT_EQ(static_cast<cl_mem_properties>(exportType()), properties[1]);
    EXPECT_EQ(0u, properties[2]);

    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(buffer));
}

TEST_F(ClExternalMemoryExportHandleQueryTests, GivenSubBufferOfShareableBufferWhenQueryingExportThenItIsNotExportable) {
    auto buffer = createExportableBuffer();
    ASSERT_EQ(CL_SUCCESS, retVal);
    cl_buffer_region region = {0, MemoryConstants::cacheLineSize};
    auto subBuffer = clCreateSubBuffer(buffer, CL_MEM_READ_WRITE, CL_BUFFER_CREATE_TYPE_REGION, &region, &retVal);
    ASSERT_EQ(CL_SUCCESS, retVal);

    cl_external_memory_handle_type_khr handleType = 0xdead;
    EXPECT_EQ(CL_SUCCESS, clGetMemObjectInfo(subBuffer, CL_MEM_EXTERNAL_MEMORY_EXPORT_HANDLE_TYPE_INTEL, sizeof(handleType), &handleType, nullptr));
    EXPECT_EQ(0u, handleType);
    uint64_t value = 0u;
    EXPECT_EQ(CL_INVALID_VALUE, clGetMemObjectInfo(subBuffer, exportType(), sizeof(value), &value, nullptr));

    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(subBuffer));
    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(buffer));
}

TEST_F(ClExternalMemoryExportTests, GivenExportHandleTypePropertyWhenCreatingImageThenImageIsShareable) {
    if (!pDevice->getSharedDeviceInfo().imageSupport) {
        GTEST_SKIP();
    }

    cl_image_format imageFormat = {CL_RGBA, CL_UNSIGNED_INT8};
    cl_image_desc imageDesc = {};
    imageDesc.image_type = CL_MEM_OBJECT_IMAGE2D;
    imageDesc.image_width = 16;
    imageDesc.image_height = 16;

    cl_mem_properties properties[] = {
        CL_MEM_EXTERNAL_MEMORY_EXPORT_HANDLE_TYPE_INTEL,
        static_cast<cl_mem_properties>(pDevice->getDeviceInfo().externalMemoryExportHandleTypes[0]),
        0};

    auto image = clCreateImageWithProperties(pContext, properties, CL_MEM_READ_WRITE, &imageFormat, &imageDesc, nullptr, &retVal);
    ASSERT_EQ(CL_SUCCESS, retVal);
    ASSERT_NE(nullptr, image);

    cl_external_memory_handle_type_khr handleType = 0;
    retVal = clGetMemObjectInfo(image, CL_MEM_EXTERNAL_MEMORY_EXPORT_HANDLE_TYPE_INTEL, sizeof(handleType), &handleType, nullptr);
    EXPECT_EQ(CL_SUCCESS, retVal);
    EXPECT_EQ(pDevice->getDeviceInfo().externalMemoryExportHandleTypes[0], handleType);

    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(image));
}

TEST_F(ClExternalMemoryExportTests, GivenExportHandleTypePropertyWhenCreatingImageFromAnotherMemoryObjectThenInvalidPropertyIsReturned) {
    if (!pDevice->getSharedDeviceInfo().imageSupport) {
        GTEST_SKIP();
    }

    auto buffer = clCreateBuffer(pContext, CL_MEM_READ_WRITE, MemoryConstants::pageSize, nullptr, &retVal);
    ASSERT_EQ(CL_SUCCESS, retVal);

    cl_image_format imageFormat = {CL_RGBA, CL_UNSIGNED_INT8};
    cl_image_desc imageDesc = {};
    imageDesc.image_type = CL_MEM_OBJECT_IMAGE1D_BUFFER;
    imageDesc.image_width = 16;
    imageDesc.mem_object = buffer;

    cl_mem_properties properties[] = {
        CL_MEM_EXTERNAL_MEMORY_EXPORT_HANDLE_TYPE_INTEL,
        static_cast<cl_mem_properties>(pDevice->getDeviceInfo().externalMemoryExportHandleTypes[0]),
        0};

    auto image = clCreateImageWithProperties(pContext, properties, CL_MEM_READ_WRITE, &imageFormat, &imageDesc, nullptr, &retVal);
    EXPECT_EQ(CL_INVALID_PROPERTY, retVal);
    EXPECT_EQ(nullptr, image);

    image = clCreateImageWithProperties(pContext, nullptr, CL_MEM_READ_WRITE, &imageFormat, &imageDesc, nullptr, &retVal);
    EXPECT_EQ(CL_SUCCESS, retVal);
    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(image));
    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(buffer));
}

TEST_F(ClExternalMemoryExportTests, GivenExportHandleTypePropertyWhenCreatingBufferOverHostPointerThenInvalidPropertyIsReturned) {
    cl_mem_properties properties[] = {
        CL_MEM_EXTERNAL_MEMORY_EXPORT_HANDLE_TYPE_INTEL,
        static_cast<cl_mem_properties>(pDevice->getDeviceInfo().externalMemoryExportHandleTypes[0]),
        0};
    alignas(MemoryConstants::pageSize) static uint8_t hostMemory[MemoryConstants::pageSize];

    auto buffer = clCreateBufferWithProperties(pContext, properties, CL_MEM_READ_WRITE | CL_MEM_USE_HOST_PTR, sizeof(hostMemory), hostMemory, &retVal);
    EXPECT_EQ(CL_INVALID_PROPERTY, retVal);
    EXPECT_EQ(nullptr, buffer);
}

TEST_F(ClExternalMemoryExportTests, GivenExportHandleTypePropertyWhenCreatingBufferWithAllocHostPtrThenBufferIsShareable) {
    cl_mem_properties properties[] = {
        CL_MEM_EXTERNAL_MEMORY_EXPORT_HANDLE_TYPE_INTEL,
        static_cast<cl_mem_properties>(pDevice->getDeviceInfo().externalMemoryExportHandleTypes[0]),
        0};

    auto buffer = clCreateBufferWithProperties(pContext, properties, CL_MEM_READ_WRITE | CL_MEM_ALLOC_HOST_PTR, 4096, nullptr, &retVal);
    ASSERT_EQ(CL_SUCCESS, retVal);
    ASSERT_NE(nullptr, buffer);

    cl_external_memory_handle_type_khr handleType = 0;
    EXPECT_EQ(CL_SUCCESS, clGetMemObjectInfo(buffer, CL_MEM_EXTERNAL_MEMORY_EXPORT_HANDLE_TYPE_INTEL, sizeof(handleType), &handleType, nullptr));
    EXPECT_EQ(pDevice->getDeviceInfo().externalMemoryExportHandleTypes[0], handleType);

    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(buffer));
}

struct ClExternalMemoryExportDeviceSetTests : ::testing::Test {
    void SetUp() override {
        for (auto device : {context.pRootDevice0, context.pRootDevice1, context.pRootDevice2}) {
            device->deviceInfo.externalMemoryExportHandleTypes = {CL_EXTERNAL_MEMORY_HANDLE_DMA_BUF_KHR};
        }
    }

    cl_mem createExportableBuffer(std::initializer_list<cl_device_id> deviceList, cl_int &retVal) {
        std::vector<cl_mem_properties> properties{CL_MEM_EXTERNAL_MEMORY_EXPORT_HANDLE_TYPE_INTEL,
                                                  static_cast<cl_mem_properties>(context.getDevice(0)->getDeviceInfo().externalMemoryExportHandleTypes[0])};
        if (deviceList.size() > 0) {
            properties.push_back(CL_MEM_DEVICE_HANDLE_LIST_KHR);
            for (auto deviceId : deviceList) {
                properties.push_back(reinterpret_cast<cl_mem_properties>(deviceId));
            }
            properties.push_back(CL_MEM_DEVICE_HANDLE_LIST_END_KHR);
        }
        properties.push_back(0);
        return clCreateBufferWithProperties(&context, properties.data(), CL_MEM_READ_WRITE, 4096, nullptr, &retVal);
    }

    MockDefaultContext context;
};

TEST_F(ClExternalMemoryExportDeviceSetTests, GivenDeviceListWithOneDeviceOfMultiDeviceContextWhenCreatingExportableBufferThenBufferIsCreated) {
    cl_int retVal = CL_SUCCESS;
    auto buffer = createExportableBuffer({context.getDevice(1)}, retVal);
    ASSERT_EQ(CL_SUCCESS, retVal);
    ASSERT_NE(nullptr, buffer);
    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(buffer));
}

TEST_F(ClExternalMemoryExportDeviceSetTests, GivenBufferExportableForOneDeviceOfMultiDeviceContextWhenQueryingExportThenThatDeviceAllocationIsExported) {
    cl_int retVal = CL_SUCCESS;
    auto buffer = createExportableBuffer({context.getDevice(1)}, retVal);
    ASSERT_EQ(CL_SUCCESS, retVal);
    auto allocation = castToObject<Buffer>(buffer)->getMultiGraphicsAllocation().getDefaultGraphicsAllocation();
    ASSERT_NE(nullptr, allocation);
    EXPECT_EQ(context.getDevice(1)->getRootDeviceIndex(), allocation->getRootDeviceIndex());
    EXPECT_EQ(nullptr, castToObject<Buffer>(buffer)->getGraphicsAllocation(context.getDevice(0)->getRootDeviceIndex()));

    const auto exportType = context.getDevice(0)->getDeviceInfo().externalMemoryExportHandleTypes[0];
    cl_external_memory_handle_type_khr handleType = 0u;
    EXPECT_EQ(CL_SUCCESS, clGetMemObjectInfo(buffer, CL_MEM_EXTERNAL_MEMORY_EXPORT_HANDLE_TYPE_INTEL, sizeof(handleType), &handleType, nullptr));
    EXPECT_EQ(exportType, handleType);

    auto memoryAllocation = static_cast<MemoryAllocation *>(allocation);
    ASSERT_NE(nullptr, memoryAllocation);
    memoryAllocation->internalHandle = std::numeric_limits<uint64_t>::max();
    size_t sizeRet = 0u;
    EXPECT_EQ(CL_OUT_OF_RESOURCES, clGetMemObjectInfo(buffer, exportType, 0u, nullptr, &sizeRet));
    memoryAllocation->internalHandle = 0u;
    EXPECT_EQ(CL_SUCCESS, clGetMemObjectInfo(buffer, exportType, 0u, nullptr, &sizeRet));

    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(buffer));
}

TEST_F(ClExternalMemoryExportDeviceSetTests, GivenDeviceListWithTwoDevicesWhenCreatingExportableBufferThenInvalidDeviceIsReturned) {
    cl_int retVal = CL_SUCCESS;
    auto buffer = createExportableBuffer({context.getDevice(1), context.getDevice(2)}, retVal);
    EXPECT_EQ(CL_INVALID_DEVICE, retVal);
    EXPECT_EQ(nullptr, buffer);
}

TEST_F(ClExternalMemoryExportDeviceSetTests, GivenDeviceListRepeatingOneDeviceWhenCreatingExportableBufferThenInvalidDeviceIsReturned) {
    cl_int retVal = CL_SUCCESS;
    auto buffer = createExportableBuffer({context.getDevice(1), context.getDevice(1)}, retVal);
    EXPECT_EQ(CL_INVALID_DEVICE, retVal);
    EXPECT_EQ(nullptr, buffer);
}

TEST_F(ClExternalMemoryExportDeviceSetTests, GivenMultiDeviceContextWithoutDeviceListWhenCreatingExportableBufferThenInvalidDeviceIsReturned) {
    cl_int retVal = CL_SUCCESS;
    auto buffer = createExportableBuffer({}, retVal);
    EXPECT_EQ(CL_INVALID_DEVICE, retVal);
    EXPECT_EQ(nullptr, buffer);
}

TEST_F(ClExternalMemoryExportDeviceSetTests, GivenDeviceListWithTwoDevicesWhenCreatingExportableImageThenInvalidDeviceIsReturned) {
    if (!context.getDevice(0)->getSharedDeviceInfo().imageSupport) {
        GTEST_SKIP();
    }

    cl_image_format imageFormat = {CL_RGBA, CL_UNSIGNED_INT8};
    cl_image_desc imageDesc = {};
    imageDesc.image_type = CL_MEM_OBJECT_IMAGE2D;
    imageDesc.image_width = 16;
    imageDesc.image_height = 16;

    cl_mem_properties properties[] = {
        CL_MEM_EXTERNAL_MEMORY_EXPORT_HANDLE_TYPE_INTEL,
        static_cast<cl_mem_properties>(context.getDevice(0)->getDeviceInfo().externalMemoryExportHandleTypes[0]),
        CL_MEM_DEVICE_HANDLE_LIST_KHR,
        reinterpret_cast<cl_mem_properties>(static_cast<cl_device_id>(context.getDevice(1))),
        reinterpret_cast<cl_mem_properties>(static_cast<cl_device_id>(context.getDevice(2))),
        CL_MEM_DEVICE_HANDLE_LIST_END_KHR,
        0};

    cl_int retVal = CL_SUCCESS;
    auto image = clCreateImageWithProperties(&context, properties, CL_MEM_READ_WRITE, &imageFormat, &imageDesc, nullptr, &retVal);
    EXPECT_EQ(CL_INVALID_DEVICE, retVal);
    EXPECT_EQ(nullptr, image);
}
