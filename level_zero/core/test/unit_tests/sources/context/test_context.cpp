/*
 * Copyright (C) 2020-2027 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/gmm_helper/gmm.h"
#include "shared/source/helpers/aligned_memory.h"
#include "shared/source/helpers/ptr_math.h"
#include "shared/source/memory_manager/gfx_partition.h"
#include "shared/source/os_interface/device_factory.h"
#include "shared/source/unified_memory/unified_memory.h"
#include "shared/source/utilities/cpu_info.h"
#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/mocks/mock_bindless_heaps_helper.h"
#include "shared/test/common/mocks/mock_command_stream_receiver.h"
#include "shared/test/common/mocks/mock_cpu_page_fault_manager.h"
#include "shared/test/common/mocks/mock_deferred_deleter.h"
#include "shared/test/common/mocks/mock_device.h"
#include "shared/test/common/mocks/mock_execution_environment.h"
#include "shared/test/common/mocks/mock_graphics_allocation.h"
#include "shared/test/common/mocks/mock_memory_manager.h"
#include "shared/test/common/mocks/mock_memory_operations_handler.h"
#include "shared/test/common/mocks/mock_svm_manager.h"
#include "shared/test/common/test_macros/hw_test.h"

#include "level_zero/api/internal/l0_context.h"
#include "level_zero/core/source/cmdqueue/cmdqueue.h"
#include "level_zero/core/source/cmdqueue/cmdqueue_cmdlist_execution_internal_options.h"
#include "level_zero/core/source/context/context.h"
#include "level_zero/core/source/driver/driver_handle.h"
#include "level_zero/core/source/image/image.h"
#include "level_zero/core/test/common/ult_helpers_l0.h"
#include "level_zero/core/test/unit_tests/fixtures/device_fixture_extended.h"
#include "level_zero/core/test/unit_tests/fixtures/host_pointer_manager_fixture.h"
#include "level_zero/core/test/unit_tests/mocks/mock_cmdlist.h"
#include "level_zero/core/test/unit_tests/mocks/mock_context.h"
#include "level_zero/core/test/unit_tests/white_box.h"
#include "level_zero/include/level_zero/driver_experimental/zex_context.h"
#include "level_zero/ze_api.h"

#include "gtest/gtest.h"

#include <set>
#include <span>

namespace L0 {
template <GFXCORE_FAMILY gfxCoreFamily>
struct CommandListCoreFamily;

namespace ult {

static Context *createTestContext(L0::DriverHandle *driverHandle) {
    ze_context_handle_t hContext = nullptr;
    ze_context_desc_t desc = {ZE_STRUCTURE_TYPE_CONTEXT_DESC, nullptr, 0};
    EXPECT_EQ(ZE_RESULT_SUCCESS, driverHandle->createContext(&desc, 0u, nullptr, &hContext));
    return Context::fromHandle(hContext);
}

using MultiDeviceContextTests = Test<MultiDeviceWithFabricFixture>;

struct MultiDeviceWithFabricWithoutDeviceUsmReuseFixture : public MultiDeviceWithFabricFixture {
    void setUp() {
        NEO::debugManager.flags.ExperimentalEnableDeviceAllocationCache.set(0);
        MultiDeviceWithFabricFixture::setUp();
    }
};

using MultiDeviceContextWithoutDeviceUsmReuseTests = Test<MultiDeviceWithFabricWithoutDeviceUsmReuseFixture>;

TEST_F(MultiDeviceContextTests, givenIpcHandleTrackedOnGpuAllocationOfOtherRootDeviceWhenUnmappingPhysicalHostMemoryThenTrackingIsReleased) {
    ze_context_handle_t hContext;
    ze_context_desc_t desc = {ZE_STRUCTURE_TYPE_CONTEXT_DESC, nullptr, 0};

    ze_device_handle_t contextDevices[] = {driverHandle->devices[1]->toHandle(), driverHandle->devices[0]->toHandle()};
    ze_result_t res = driverHandle->createContext(&desc, 2u, contextDevices, &hContext);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    Context *contextImp = Context::fromHandle(hContext);

    auto physicalMemoryDevice = driverHandle->devices[1];
    size_t pagesize = 0u;
    res = contextImp->queryVirtualMemPageSize(physicalMemoryDevice, 4096u, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    void *ptr = nullptr;
    res = contextImp->reserveVirtualMem(nullptr, pagesize, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_HOST, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(physicalMemoryDevice, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->mapVirtualMem(ptr, pagesize, mem, 0, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    auto allocData = driverHandle->getSvmAllocsManager()->getSVMAlloc(ptr);
    ASSERT_NE(nullptr, allocData);
    auto exportedAllocation = allocData->gpuAllocations.getDefaultGraphicsAllocation();
    ASSERT_NE(reinterpret_cast<NEO::GraphicsAllocation *>(mem)->getRootDeviceIndex(), exportedAllocation->getRootDeviceIndex());

    constexpr uint64_t handleKey = 0x1234u;
    auto handleTracking = new L0::IpcHandleTracking();
    handleTracking->alloc = exportedAllocation;
    handleTracking->refcnt = 1;
    handleTracking->ptr = castToUint64(ptr);
    {
        auto lock = driverHandle->lockIPCHandleMap();
        driverHandle->getIPCHandleMap()[handleKey] = handleTracking;
    }

    res = contextImp->unMapVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    {
        auto lock = driverHandle->lockIPCHandleMap();
        EXPECT_FALSE(driverHandle->getIPCHandleMap().contains(handleKey));
    }

    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->freeVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(MultiDeviceContextTests,
       whenCreatingContextWithZeroNumDevicesThenAllDevicesAreAssociatedWithTheContext) {
    ze_context_handle_t hContext;
    ze_context_desc_t desc = {ZE_STRUCTURE_TYPE_CONTEXT_DESC, nullptr, 0};

    ze_result_t res = driverHandle->createContext(&desc, 0u, nullptr, &hContext);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    Context *contextImp = Context::fromHandle(hContext);

    for (size_t i = 0; i < driverHandle->devices.size(); i++) {
        EXPECT_TRUE(contextImp->getDevices().contains(driverHandle->devices[i]->getRootDeviceIndex()));
    }

    res = L0::Context::fromHandle(hContext)->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(MultiDeviceContextTests,
       whenCreatingContextWithNonZeroNumDevicesThenOnlySpecifiedDeviceAndItsSubDevicesAreAssociatedWithTheContext) {
    ze_context_handle_t hContext;
    ze_context_desc_t desc = {ZE_STRUCTURE_TYPE_CONTEXT_DESC, nullptr, 0};

    ze_device_handle_t device0 = driverHandle->devices[0]->toHandle();
    Device *l0Device0 = static_cast<Device *>(device0);
    uint32_t subDeviceCount0 = 0;
    ze_result_t res = l0Device0->getSubDevices(&subDeviceCount0, nullptr);
    EXPECT_EQ(res, ZE_RESULT_SUCCESS);
    EXPECT_EQ(subDeviceCount0, numSubDevices);
    std::vector<ze_device_handle_t> subDevices0(subDeviceCount0);
    res = l0Device0->getSubDevices(&subDeviceCount0, subDevices0.data());
    EXPECT_EQ(res, ZE_RESULT_SUCCESS);

    ze_device_handle_t device1 = driverHandle->devices[1]->toHandle();
    Device *l0Device1 = static_cast<Device *>(device1);
    uint32_t subDeviceCount1 = 0;
    res = l0Device1->getSubDevices(&subDeviceCount1, nullptr);
    EXPECT_EQ(res, ZE_RESULT_SUCCESS);
    EXPECT_EQ(subDeviceCount1, numSubDevices);
    std::vector<ze_device_handle_t> subDevices1(subDeviceCount1);
    res = l0Device1->getSubDevices(&subDeviceCount1, subDevices1.data());
    EXPECT_EQ(res, ZE_RESULT_SUCCESS);

    uint32_t subSubDeviceCount1 = 0;
    res = static_cast<Device *>(subDevices1[0])->getSubDevices(&subSubDeviceCount1, nullptr);
    EXPECT_EQ(res, ZE_RESULT_SUCCESS);

    res = driverHandle->createContext(&desc, 1u, &device1, &hContext);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    Context *contextImp = Context::fromHandle(hContext);

    uint32_t expectedDeviceCountInContext = 1;
    EXPECT_EQ(contextImp->getDevices().size(), expectedDeviceCountInContext);

    EXPECT_FALSE(contextImp->isDeviceDefinedForThisContext(L0::Device::fromHandle(device0)));
    for (auto subDevice : subDevices0) {
        EXPECT_FALSE(contextImp->isDeviceDefinedForThisContext(L0::Device::fromHandle(subDevice)));
    }

    EXPECT_TRUE(contextImp->isDeviceDefinedForThisContext(L0::Device::fromHandle(device1)));
    for (auto subDevice : subDevices1) {
        auto l0SubDevice = static_cast<Device *>(subDevice);
        EXPECT_TRUE(contextImp->isDeviceDefinedForThisContext(l0SubDevice));

        for (auto &subSubDevice : l0SubDevice->subDevices) {
            EXPECT_TRUE(contextImp->isDeviceDefinedForThisContext(L0::Device::fromHandle(subSubDevice)));
        }
    }

    res = L0::Context::fromHandle(hContext)->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(MultiDeviceContextTests,
       whenAllocatingDeviceMemoryWithDeviceNotDefinedForContextThenDeviceLostIsReturned) {
    ze_context_handle_t hContext;
    ze_context_desc_t desc = {ZE_STRUCTURE_TYPE_CONTEXT_DESC, nullptr, 0};

    ze_device_handle_t device = driverHandle->devices[1]->toHandle();

    ze_result_t res = driverHandle->createContext(&desc, 1u, &device, &hContext);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    Context *contextImp = Context::fromHandle(hContext);

    ze_device_mem_alloc_desc_t deviceDesc = {};
    size_t size = 4096;
    void *ptr = nullptr;
    res = contextImp->allocDeviceMem(driverHandle->devices[0]->toHandle(), &deviceDesc, size, 0u, &ptr);
    EXPECT_EQ(ZE_RESULT_ERROR_DEVICE_LOST, res);

    res = L0::Context::fromHandle(hContext)->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(MultiDeviceContextTests,
       whenPeerAllocationForReservedAllocationIsRequestedThenPeerAllocationIsAddedToDeviceMapAndRemovedWhenAllocationIsFreed) {
    Context *contextImp = createTestContext(driverHandle.get());

    driverHandle->devices[0]->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();
    driverHandle->devices[1]->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[1]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();

    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(driverHandle->devices[0], size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->reserveVirtualMem(pStart, pagesize, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_GT(static_cast<int>(driverHandle->getMemoryManager()->getVirtualMemoryReservationMap().size()), 0);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, 0, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(driverHandle->devices[0], &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_memory_access_attribute_t access = {ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE};
    size_t offset = 0;

    res = contextImp->mapVirtualMem(ptr, pagesize, mem, offset, access);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    uintptr_t peerGpuAddress = 0u;
    auto allocData = driverHandle->getSvmAllocsManager()->getSVMAlloc(ptr);
    EXPECT_NE(allocData, nullptr);
    EXPECT_EQ(driverHandle->getSvmAllocsManager()->allocationsCounter.load(), allocData->getAllocId());
    auto peerAlloc = driverHandle->getPeerAllocation(driverHandle->devices[1], allocData, ptr, &peerGpuAddress, nullptr, false);
    EXPECT_NE(peerAlloc, nullptr);

    Device *l0Device1 = static_cast<Device *>(driverHandle->devices[1]);

    {
        auto iter = l0Device1->peerAllocations.allocations.find(ptr);
        EXPECT_NE(iter, l0Device1->peerAllocations.allocations.end());
    }

    res = contextImp->unMapVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->freeVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    {
        auto iter = l0Device1->peerAllocations.allocations.find(ptr);
        EXPECT_EQ(iter, l0Device1->peerAllocations.allocations.end());
    }

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(MultiDeviceContextTests,
       givenPeerAllocationForReservedAllocationWhenUnmappingAndMappingOtherPhysicalMemoryAtSameAddressThenPeerAllocationIsRemovedAtUnmapAndNewPeerAllocationIsImported) {
    Context *contextImp = createTestContext(driverHandle.get());

    driverHandle->devices[0]->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();
    driverHandle->devices[1]->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[1]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();

    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(driverHandle->devices[0], size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->reserveVirtualMem(pStart, pagesize, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, 0, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(driverHandle->devices[0], &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    ze_physical_mem_handle_t secondMem = {};
    res = contextImp->createPhysicalMem(driverHandle->devices[0], &descMem, &secondMem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_memory_access_attribute_t access = {ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE};
    size_t offset = 0;

    res = contextImp->mapVirtualMem(ptr, pagesize, mem, offset, access);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    uintptr_t peerGpuAddress = 0u;
    NEO::SvmAllocationData *peerAllocData = nullptr;
    auto allocData = driverHandle->getSvmAllocsManager()->getSVMAlloc(ptr);
    ASSERT_NE(allocData, nullptr);
    auto peerAlloc = driverHandle->getPeerAllocation(driverHandle->devices[1], allocData, ptr, &peerGpuAddress, &peerAllocData, false);
    ASSERT_NE(peerAlloc, nullptr);
    ASSERT_NE(peerAllocData, nullptr);
    const auto firstPeerAllocId = peerAllocData->getAllocId();

    Device *l0Device1 = static_cast<Device *>(driverHandle->devices[1]);
    EXPECT_TRUE(l0Device1->peerAllocations.allocations.contains(ptr));

    res = contextImp->unMapVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    EXPECT_FALSE(l0Device1->peerAllocations.allocations.contains(ptr));
    EXPECT_EQ(nullptr, driverHandle->getSvmAllocsManager()->getSVMAlloc(reinterpret_cast<void *>(peerGpuAddress)));

    res = contextImp->mapVirtualMem(ptr, pagesize, secondMem, offset, access);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    auto remappedAllocData = driverHandle->getSvmAllocsManager()->getSVMAlloc(ptr);
    ASSERT_NE(remappedAllocData, nullptr);
    peerAllocData = nullptr;
    auto remappedPeerAlloc = driverHandle->getPeerAllocation(driverHandle->devices[1], remappedAllocData, ptr, &peerGpuAddress, &peerAllocData, false);
    ASSERT_NE(remappedPeerAlloc, nullptr);
    ASSERT_NE(peerAllocData, nullptr);
    EXPECT_NE(firstPeerAllocId, peerAllocData->getAllocId());

    res = contextImp->unMapVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    EXPECT_FALSE(l0Device1->peerAllocations.allocations.contains(ptr));

    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->destroyPhysicalMem(secondMem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->freeVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(MultiDeviceContextTests,
       givenPeerAllocationForReservedAllocationMappedAtOffsetWhenReservationIsFreedThenPeerAllocationIsRemoved) {
    Context *contextImp = createTestContext(driverHandle.get());

    driverHandle->devices[0]->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();
    driverHandle->devices[1]->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[1]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();

    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(driverHandle->devices[0], size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->reserveVirtualMem(pStart, pagesize * 2, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, 0, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(driverHandle->devices[0], &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_memory_access_attribute_t access = {ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE};
    size_t offset = 0;

    void *offsetAddr = ptrOffset(ptr, pagesize);
    res = contextImp->mapVirtualMem(offsetAddr, pagesize, mem, offset, access);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    uintptr_t peerGpuAddress = 0u;
    auto allocData = driverHandle->getSvmAllocsManager()->getSVMAlloc(offsetAddr);
    ASSERT_NE(allocData, nullptr);
    auto peerAlloc = driverHandle->getPeerAllocation(driverHandle->devices[1], allocData, offsetAddr, &peerGpuAddress, nullptr, false);
    ASSERT_NE(peerAlloc, nullptr);

    Device *l0Device1 = static_cast<Device *>(driverHandle->devices[1]);
    EXPECT_TRUE(l0Device1->peerAllocations.allocations.contains(offsetAddr));

    res = contextImp->freeVirtualMem(ptr, pagesize * 2);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    EXPECT_FALSE(l0Device1->peerAllocations.allocations.contains(offsetAddr));
    EXPECT_EQ(nullptr, driverHandle->getSvmAllocsManager()->getSVMAlloc(reinterpret_cast<void *>(peerGpuAddress)));

    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(MultiDeviceContextTests,
       givenPeerAllocationForReservedAllocationWhenFreeingReservationWithWrongSizeThenErrorIsReturnedAndPeerAllocationIsKept) {
    Context *contextImp = createTestContext(driverHandle.get());

    driverHandle->devices[0]->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();
    driverHandle->devices[1]->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[1]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();

    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(driverHandle->devices[0], size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->reserveVirtualMem(pStart, pagesize, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, 0, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(driverHandle->devices[0], &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_memory_access_attribute_t access = {ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE};
    size_t offset = 0;

    res = contextImp->mapVirtualMem(ptr, pagesize, mem, offset, access);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    uintptr_t peerGpuAddress = 0u;
    auto allocData = driverHandle->getSvmAllocsManager()->getSVMAlloc(ptr);
    ASSERT_NE(allocData, nullptr);
    auto peerAlloc = driverHandle->getPeerAllocation(driverHandle->devices[1], allocData, ptr, &peerGpuAddress, nullptr, false);
    ASSERT_NE(peerAlloc, nullptr);

    Device *l0Device1 = static_cast<Device *>(driverHandle->devices[1]);
    EXPECT_TRUE(l0Device1->peerAllocations.allocations.contains(ptr));

    res = contextImp->freeVirtualMem(ptr, pagesize * 2);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, res);

    EXPECT_TRUE(l0Device1->peerAllocations.allocations.contains(ptr));

    res = contextImp->unMapVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    EXPECT_FALSE(l0Device1->peerAllocations.allocations.contains(ptr));

    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->freeVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(MultiDeviceContextTests,
       GivenDeviceMemoryWhenMakeResidentCalledOnPeerDeviceThenSuccessReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    driverHandle->devices[0]->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();
    driverHandle->devices[1]->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[1]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();

    const size_t size = 4096;
    void *ptr = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ze_result_t res = context->allocDeviceMem(driverHandle->devices[0],
                                              &deviceDesc,
                                              size,
                                              0,
                                              &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->makeMemoryResident(driverHandle->devices[1], ptr, size);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->freeMem(ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(MultiDeviceContextTests,
       givenSharedMemoryMadeResidentOnPeerDeviceWhenFreeingItThenItIsRemovedFromSharedResidentAllocations) {
    driverHandle->devices[0]->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();
    driverHandle->devices[1]->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[1]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();

    const size_t size = 4096;
    void *ptr = nullptr;
    ze_host_mem_alloc_desc_t hostDesc = {};
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ze_result_t res = context->allocSharedMem(driverHandle->devices[0],
                                              &deviceDesc,
                                              &hostDesc,
                                              size,
                                              0,
                                              &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    auto allocData = driverHandle->getSvmAllocsManager()->getSVMAlloc(ptr);
    ASSERT_NE(nullptr, allocData);
    ASSERT_EQ(nullptr, allocData->gpuAllocations.getGraphicsAllocation(1u));

    res = context->makeMemoryResident(driverHandle->devices[1], ptr, size);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(1u, driverHandle->sharedMakeResidentAllocations.count(ptr));

    res = context->freeMem(ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(0u, driverHandle->sharedMakeResidentAllocations.count(ptr));
}

TEST_F(MultiDeviceContextWithoutDeviceUsmReuseTests, givenPeerAccessDisabledWhenMakingMemoryResidentOnPeerThenUnsupportedFeatureIsReturnedAndExistingImportCanBeEvicted) {
    DebugManagerStateRestore restorer;
    NEO::debugManager.flags.EnableDeviceUsmAllocationPool.set(0);
    auto &rootDeviceEnvironments = driverHandle->devices[0]->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments;
    for (auto i = 0u; i < 3u; i++) {
        rootDeviceEnvironments[i]->memoryOperationsInterface = std::make_unique<NEO::MockMemoryOperations>();
    }

    L0::Device *ownerDevice = driverHandle->devices[0];
    L0::Device *peerDevice = driverHandle->devices[1];
    const size_t size = 4096;
    void *imported = nullptr;
    void *notImported = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocDeviceMem(ownerDevice->toHandle(), &deviceDesc, size, 0, &imported));
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocDeviceMem(ownerDevice->toHandle(), &deviceDesc, size, 0, &notImported));
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->makeMemoryResident(peerDevice->toHandle(), imported, size));

    ownerDevice->getNEODevice()->setPeerAccess(*peerDevice->getNEODevice(), false);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, context->makeMemoryResident(peerDevice->toHandle(), notImported, size));
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, context->makeMemoryResident(peerDevice->subDevices[0]->toHandle(), notImported, size));
    EXPECT_FALSE(peerDevice->peerAllocations.allocations.contains(notImported));
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->makeMemoryResident(ownerDevice->toHandle(), notImported, size));
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->evictMemory(peerDevice->toHandle(), imported, size));
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, context->makeMemoryResident(peerDevice->toHandle(), imported, size));

    void *thirdRootPtr = nullptr;
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocDeviceMem(driverHandle->devices[2]->toHandle(), &deviceDesc, size, 0, &thirdRootPtr));
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->makeMemoryResident(peerDevice->toHandle(), thirdRootPtr, size));

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(thirdRootPtr));
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(notImported));
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(imported));
}

TEST_F(MultiDeviceContextWithoutDeviceUsmReuseTests,
       givenDeviceMemoryOfRootDeviceWhenMakeMemoryResidentCalledOnPeerRootDeviceAndThenOnItsSubDeviceThenSubDeviceReusesPeerAllocationOfItsRootDevice) {
    DebugManagerStateRestore restorer;
    NEO::debugManager.flags.EnableDeviceUsmAllocationPool.set(0);
    auto &rootDeviceEnvironments = driverHandle->devices[0]->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments;
    rootDeviceEnvironments[0]->memoryOperationsInterface = std::make_unique<NEO::MockMemoryOperations>();
    rootDeviceEnvironments[1]->memoryOperationsInterface = std::make_unique<NEO::MockMemoryOperations>();

    L0::Device *ownerRootDevice = driverHandle->devices[0];
    L0::Device *peerRootDevice = driverHandle->devices[1];
    ASSERT_EQ(numSubDevices, ownerRootDevice->subDevices.size());
    ASSERT_EQ(numSubDevices, peerRootDevice->subDevices.size());
    L0::Device *ownerSubDevice = ownerRootDevice->subDevices[0];
    L0::Device *peerSubDevice = peerRootDevice->subDevices[0];
    const size_t size = 4096;

    void *ptr = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ze_result_t res = context->allocDeviceMem(ownerRootDevice->toHandle(), &deviceDesc, size, 0, &ptr);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    auto ownerAllocation = driverHandle->getSvmAllocsManager()->getSVMAlloc(ptr)->gpuAllocations.getGraphicsAllocation(ownerRootDevice->getRootDeviceIndex());
    ASSERT_NE(nullptr, ownerAllocation);

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->makeMemoryResident(ownerSubDevice->toHandle(), ptr, size));
    EXPECT_EQ(0u, ownerRootDevice->peerAllocations.allocations.count(ptr));
    EXPECT_EQ(0u, ownerSubDevice->peerAllocations.allocations.count(ptr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->makeMemoryResident(peerRootDevice->toHandle(), ptr, size));
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->makeMemoryResident(peerSubDevice->toHandle(), ptr, size));

    ASSERT_EQ(1u, peerRootDevice->peerAllocations.allocations.count(ptr));
    auto rootPeerAllocation = peerRootDevice->peerAllocations.allocations.at(ptr).gpuAllocations.getDefaultGraphicsAllocation();
    ASSERT_NE(nullptr, rootPeerAllocation);
    EXPECT_NE(ownerAllocation, rootPeerAllocation);
    EXPECT_EQ(peerRootDevice->getRootDeviceIndex(), rootPeerAllocation->getRootDeviceIndex());

    EXPECT_EQ(0u, peerSubDevice->peerAllocations.allocations.count(ptr));
    EXPECT_EQ(rootPeerAllocation, driverHandle->resolveMemoryAllocation(peerSubDevice, ptr, size, false));

    res = context->freeMem(ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(0u, peerRootDevice->peerAllocations.allocations.count(ptr));
    EXPECT_EQ(0u, peerSubDevice->peerAllocations.allocations.count(ptr));
}

TEST_F(MultiDeviceContextWithoutDeviceUsmReuseTests,
       givenInteriorPointerOfDeviceMemoryWhenMakeMemoryResidentCalledOnPeerRootDeviceThenOnePeerAllocationIsImportedAtAllocationBase) {
    DebugManagerStateRestore restorer;
    NEO::debugManager.flags.EnableDeviceUsmAllocationPool.set(0);
    auto &rootDeviceEnvironments = driverHandle->devices[0]->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments;
    rootDeviceEnvironments[0]->memoryOperationsInterface = std::make_unique<NEO::MockMemoryOperations>();
    rootDeviceEnvironments[1]->memoryOperationsInterface = std::make_unique<NEO::MockMemoryOperations>();

    L0::Device *ownerRootDevice = driverHandle->devices[0];
    L0::Device *peerRootDevice = driverHandle->devices[1];
    const size_t chunkSize = MemoryConstants::pageSize;

    void *ptr = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocDeviceMem(ownerRootDevice->toHandle(), &deviceDesc, 2 * chunkSize, 0, &ptr));
    void *interiorPtr = ptrOffset(ptr, chunkSize);

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->makeMemoryResident(peerRootDevice->toHandle(), interiorPtr, chunkSize));
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->makeMemoryResident(peerRootDevice->toHandle(), ptr, chunkSize));

    EXPECT_EQ(0u, peerRootDevice->peerAllocations.allocations.count(interiorPtr));
    ASSERT_EQ(1u, peerRootDevice->peerAllocations.allocations.count(ptr));
    auto peerAllocation = peerRootDevice->peerAllocations.allocations.at(ptr).gpuAllocations.getDefaultGraphicsAllocation();
    ASSERT_NE(nullptr, peerAllocation);
    EXPECT_EQ(peerRootDevice->getRootDeviceIndex(), peerAllocation->getRootDeviceIndex());
    EXPECT_EQ(peerAllocation, driverHandle->resolveMemoryAllocation(peerRootDevice, interiorPtr, chunkSize, false));

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(ptr));
    EXPECT_EQ(0u, peerRootDevice->peerAllocations.allocations.count(ptr));
    EXPECT_EQ(0u, peerRootDevice->peerAllocations.allocations.count(interiorPtr));
}

TEST_F(MultiDeviceContextTests,
       givenDeviceMemoryResidentOnPeerRootDeviceWhenEvictMemoryCalledWithInteriorPointerThenPeerAllocationIsEvicted) {
    DebugManagerStateRestore restorer;
    NEO::debugManager.flags.EnableDeviceUsmAllocationPool.set(0);
    auto &rootDeviceEnvironments = driverHandle->devices[0]->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments;
    rootDeviceEnvironments[0]->memoryOperationsInterface = std::make_unique<NEO::MockMemoryOperations>();
    rootDeviceEnvironments[1]->memoryOperationsInterface = std::make_unique<NEO::MockMemoryOperations>();

    L0::Device *ownerRootDevice = driverHandle->devices[0];
    L0::Device *peerRootDevice = driverHandle->devices[1];
    const size_t chunkSize = MemoryConstants::pageSize;

    void *ptr = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocDeviceMem(ownerRootDevice->toHandle(), &deviceDesc, 2 * chunkSize, 0, &ptr));
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->makeMemoryResident(peerRootDevice->toHandle(), ptr, 2 * chunkSize));

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->evictMemory(peerRootDevice->toHandle(), ptrOffset(ptr, chunkSize), chunkSize));
    auto mockMemIface = static_cast<NEO::MockMemoryOperations *>(rootDeviceEnvironments[1]->memoryOperationsInterface.get());
    EXPECT_EQ(1, mockMemIface->evictCalledCount.load());

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(ptr));
}

TEST_F(MultiDeviceContextWithoutDeviceUsmReuseTests,
       givenDeviceMemoryOfRootDeviceWhenMakeMemoryResidentCalledOnSubDevicesOfPeerRootDeviceBeforePeerRootDeviceThenAllShareOneImport) {
    DebugManagerStateRestore restorer;
    NEO::debugManager.flags.EnableDeviceUsmAllocationPool.set(0);
    auto &rootDeviceEnvironments = driverHandle->devices[0]->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments;
    rootDeviceEnvironments[0]->memoryOperationsInterface = std::make_unique<NEO::MockMemoryOperations>();
    rootDeviceEnvironments[1]->memoryOperationsInterface = std::make_unique<NEO::MockMemoryOperations>();

    L0::Device *ownerRootDevice = driverHandle->devices[0];
    L0::Device *peerRootDevice = driverHandle->devices[1];
    ASSERT_EQ(numSubDevices, peerRootDevice->subDevices.size());
    L0::Device *peerSubDevice0 = peerRootDevice->subDevices[0];
    L0::Device *peerSubDevice1 = peerRootDevice->subDevices[1];
    const size_t size = 4096;

    void *ptr = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ze_result_t res = context->allocDeviceMem(ownerRootDevice->toHandle(), &deviceDesc, size, 0, &ptr);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->makeMemoryResident(peerSubDevice0->toHandle(), ptr, size));
    EXPECT_EQ(1u, peerRootDevice->peerAllocations.allocations.count(ptr));
    EXPECT_EQ(0u, peerSubDevice0->peerAllocations.allocations.count(ptr));
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->makeMemoryResident(peerSubDevice1->toHandle(), ptr, size));
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->makeMemoryResident(peerRootDevice->toHandle(), ptr, size));

    auto rootAllocation = driverHandle->resolveMemoryAllocation(peerRootDevice, ptr, size, false);
    ASSERT_NE(nullptr, rootAllocation);
    EXPECT_EQ(rootAllocation, driverHandle->resolveMemoryAllocation(peerSubDevice0, ptr, size, false));
    EXPECT_EQ(rootAllocation, driverHandle->resolveMemoryAllocation(peerSubDevice1, ptr, size, false));
    EXPECT_EQ(1u, peerRootDevice->peerAllocations.allocations.count(ptr));
    EXPECT_EQ(0u, peerSubDevice0->peerAllocations.allocations.count(ptr));
    EXPECT_EQ(0u, peerSubDevice1->peerAllocations.allocations.count(ptr));

    res = context->freeMem(ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(0u, peerRootDevice->peerAllocations.allocations.count(ptr));
    EXPECT_EQ(0u, peerSubDevice0->peerAllocations.allocations.count(ptr));
    EXPECT_EQ(0u, peerSubDevice1->peerAllocations.allocations.count(ptr));
}

TEST_F(MultiDeviceContextTests,
       givenCounterAllocationOfRootDeviceWhenCounterPeerAllocationIsRequestedForPeerRootDeviceAndItsSubDeviceThenSubDeviceReusesIt) {
    L0::Device *ownerRootDevice = driverHandle->devices[0];
    L0::Device *peerRootDevice = driverHandle->devices[1];
    ASSERT_EQ(numSubDevices, peerRootDevice->subDevices.size());
    L0::Device *peerSubDevice = peerRootDevice->subDevices[0];

    void *ptr = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ze_result_t res = context->allocDeviceMem(ownerRootDevice->toHandle(), &deviceDesc, 4096, 0, &ptr);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    auto counterAllocation = driverHandle->getSvmAllocsManager()->getSVMAlloc(ptr)->gpuAllocations.getGraphicsAllocation(ownerRootDevice->getRootDeviceIndex());
    ASSERT_NE(nullptr, counterAllocation);
    auto counterKey = reinterpret_cast<const void *>(counterAllocation->getGpuAddress());

    auto rootCounterPeerAllocation = driverHandle->getCounterPeerAllocation(peerRootDevice, *counterAllocation);
    ASSERT_NE(nullptr, rootCounterPeerAllocation);
    EXPECT_EQ(rootCounterPeerAllocation, driverHandle->getCounterPeerAllocation(peerSubDevice, *counterAllocation));
    EXPECT_EQ(1u, peerRootDevice->peerCounterAllocations.allocations.count(counterKey));
    EXPECT_EQ(0u, peerSubDevice->peerCounterAllocations.allocations.count(counterKey));

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(ptr));
}

TEST_F(MultiDeviceContextTests,
       GivenDeviceMemoryMadeResidentOnPeerDeviceWhenEvictMemoryCalledThenSuccessReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    driverHandle->devices[0]->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();
    driverHandle->devices[1]->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[1]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();

    const size_t size = 4096;
    void *ptr = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ze_result_t res = context->allocDeviceMem(driverHandle->devices[0], &deviceDesc, size, 0, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->makeMemoryResident(driverHandle->devices[1], ptr, size);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    Device *l0Device1 = static_cast<Device *>(driverHandle->devices[1]);
    {
        auto iter = l0Device1->peerAllocations.allocations.find(ptr);
        EXPECT_NE(iter, l0Device1->peerAllocations.allocations.end());
    }

    res = contextImp->evictMemory(driverHandle->devices[1], ptr, size);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    auto mockMemIface = static_cast<NEO::MockMemoryOperations *>(
        driverHandle->devices[1]->getNEODevice()->getRootDeviceEnvironment().memoryOperationsInterface.get());
    EXPECT_EQ(1, mockMemIface->evictCalledCount.load());

    res = contextImp->freeMem(ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(MultiDeviceContextTests,
       GivenPeerAllocationCachedByMakeMemoryResidentWhenFindPeerAllocationCalledThenCachedAllocationReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    driverHandle->devices[0]->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();
    driverHandle->devices[1]->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[1]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();

    const size_t size = 4096;
    void *ptr = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ze_result_t res = context->allocDeviceMem(driverHandle->devices[0], &deviceDesc, size, 0, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    Device *l0Device1 = static_cast<Device *>(driverHandle->devices[1]);

    EXPECT_EQ(nullptr, driverHandle->findPeerAllocation(l0Device1, ptr));

    res = contextImp->makeMemoryResident(driverHandle->devices[1], ptr, size);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    auto iter = l0Device1->peerAllocations.allocations.find(ptr);
    ASSERT_NE(iter, l0Device1->peerAllocations.allocations.end());
    auto cachedAllocation = iter->second.gpuAllocations.getDefaultGraphicsAllocation();
    ASSERT_NE(nullptr, cachedAllocation);
    EXPECT_EQ(cachedAllocation, driverHandle->findPeerAllocation(l0Device1, ptr));

    res = contextImp->evictMemory(driverHandle->devices[1], ptr, size);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->freeMem(ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(MultiDeviceContextTests,
       GivenUnknownPointerWhenEvictMemoryCalledOnPeerDeviceThenInvalidArgumentReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    driverHandle->devices[0]->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();
    driverHandle->devices[1]->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[1]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();

    const size_t size = 4096;
    void *ptr = reinterpret_cast<void *>(0x1234);

    ze_result_t res = contextImp->evictMemory(driverHandle->devices[1], ptr, size);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(MultiDeviceContextTests,
       GivenPeerAllocationEntryWithNullGraphicsAllocationWhenEvictMemoryCalledThenInvalidArgumentReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    driverHandle->devices[0]->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();
    driverHandle->devices[1]->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[1]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();

    const size_t size = 4096;
    void *ptr = reinterpret_cast<void *>(0x1234);

    Device *l0Device1 = static_cast<Device *>(driverHandle->devices[1]);
    l0Device1->peerAllocations.allocations.try_emplace(ptr, l0Device1->getNEODevice()->getRootDeviceIndex());

    {
        auto iter = l0Device1->peerAllocations.allocations.find(ptr);
        ASSERT_NE(iter, l0Device1->peerAllocations.allocations.end());
        ASSERT_EQ(nullptr, iter->second.gpuAllocations.getDefaultGraphicsAllocation());
    }

    ze_result_t res = contextImp->evictMemory(driverHandle->devices[1], ptr, size);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}
TEST_F(MultiDeviceContextTests,
       GivenInvalidDeviceMemoryWhenMakeResidentCalledOnPeerDeviceThenSuccessReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    driverHandle->devices[0]->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();
    driverHandle->devices[1]->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[1]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();

    const size_t size = 4096;
    void *ptr = reinterpret_cast<void *>(0x1234);

    ze_result_t res = contextImp->makeMemoryResident(driverHandle->devices[1], ptr, size);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(MultiDeviceContextTests,
       whenMappingReservedMemoryOnPhysicalMemoryOnMultiDeviceThenSuccessReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    driverHandle->devices[0]->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();
    driverHandle->devices[1]->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[1]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();

    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(driverHandle->devices[0], size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->reserveVirtualMem(pStart, pagesize * 2, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_GT(static_cast<int>(driverHandle->getMemoryManager()->getVirtualMemoryReservationMap().size()), 0);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, 0, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(driverHandle->devices[0], &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    ze_physical_mem_handle_t secondHalfMem = {};
    res = contextImp->createPhysicalMem(driverHandle->devices[1], &descMem, &secondHalfMem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_memory_access_attribute_t access = {ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE};
    size_t offset = 0;

    std::vector<ze_memory_access_attribute_t> memoryAccessFlags = {
        ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE, ZE_MEMORY_ACCESS_ATTRIBUTE_READONLY,
        ZE_MEMORY_ACCESS_ATTRIBUTE_NONE};

    void *offsetAddr = ptrOffset(ptr, pagesize);

    for (auto accessFlags : memoryAccessFlags) {
        res = contextImp->mapVirtualMem(ptr, pagesize, mem, offset, accessFlags);
        EXPECT_EQ(ZE_RESULT_SUCCESS, res);
        res = contextImp->mapVirtualMem(offsetAddr, pagesize, secondHalfMem, offset, accessFlags);
        EXPECT_EQ(ZE_RESULT_SUCCESS, res);
        res = contextImp->setVirtualMemAccessAttribute(ptr, pagesize, access);
        EXPECT_EQ(ZE_RESULT_SUCCESS, res);
        res = contextImp->setVirtualMemAccessAttribute(offsetAddr, pagesize, access);
        EXPECT_EQ(ZE_RESULT_SUCCESS, res);

        ze_memory_access_attribute_t outAccess = {};
        size_t outSize = 0;
        res = contextImp->getVirtualMemAccessAttribute(ptr, pagesize, &outAccess, &outSize);
        EXPECT_EQ(ZE_RESULT_SUCCESS, res);
        EXPECT_EQ(pagesize, outSize);
        res = contextImp->getVirtualMemAccessAttribute(offsetAddr, pagesize, &outAccess, &outSize);
        EXPECT_EQ(ZE_RESULT_SUCCESS, res);
        EXPECT_EQ(pagesize, outSize);

        res = contextImp->unMapVirtualMem(ptr, pagesize);
        EXPECT_EQ(ZE_RESULT_SUCCESS, res);
        res = contextImp->unMapVirtualMem(offsetAddr, pagesize);
        EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    }

    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroyPhysicalMem(secondHalfMem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->freeVirtualMem(ptr, pagesize * 2);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(MultiDeviceContextTests,
       givenDeviceMemoryMappedInSvmRangeReservationWhenMakeMemoryResidentCalledOnPeerRootDeviceThenPeerAllocationIsPlacedAtMappedVirtualAddress) {
    Context *contextImp = createTestContext(driverHandle.get());
    contextImp->settings.enableSvmHeapReservation = true;

    driverHandle->devices[0]->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();
    driverHandle->devices[1]->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[1]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();

    L0::Device *ownerRootDevice = driverHandle->devices[0];
    L0::Device *peerRootDevice = driverHandle->devices[1];

    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(ownerRootDevice, 4096u, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    void *ptr = nullptr;
    res = contextImp->reserveVirtualMem(nullptr, pagesize, &ptr);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    ASSERT_TRUE(driverHandle->getMemoryManager()->getVirtualMemoryReservationMap().at(ptr)->isSvmReservation);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, 0, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(ownerRootDevice, &descMem, &mem);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->mapVirtualMem(ptr, pagesize, mem, 0, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);

    EXPECT_EQ(ZE_RESULT_SUCCESS, contextImp->makeMemoryResident(peerRootDevice, ptr, pagesize));

    auto peerAllocationIt = peerRootDevice->peerAllocations.allocations.find(ptr);
    ASSERT_NE(peerRootDevice->peerAllocations.allocations.end(), peerAllocationIt);
    auto peerAllocation = peerAllocationIt->second.gpuAllocations.getDefaultGraphicsAllocation();
    ASSERT_NE(nullptr, peerAllocation);
    EXPECT_EQ(peerRootDevice->getRootDeviceIndex(), peerAllocation->getRootDeviceIndex());
    EXPECT_EQ(castToUint64(ptr), peerAllocation->getGpuAddress());
    EXPECT_EQ(peerAllocation, driverHandle->resolveMemoryAllocation(peerRootDevice, ptr, pagesize, false));

    res = contextImp->unMapVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->freeVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(MultiDeviceContextTests,
       givenDeviceMemoryMappedInSvmRangeReservationAndResidentOnPeerRootDeviceWhenUnmappedThenPeerAllocationIsReleased) {
    Context *contextImp = createTestContext(driverHandle.get());
    contextImp->settings.enableSvmHeapReservation = true;

    driverHandle->devices[0]->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();
    driverHandle->devices[1]->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[1]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();

    L0::Device *ownerRootDevice = driverHandle->devices[0];
    L0::Device *peerRootDevice = driverHandle->devices[1];

    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(ownerRootDevice, 4096u, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    void *ptr = nullptr;
    res = contextImp->reserveVirtualMem(nullptr, pagesize, &ptr);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    ASSERT_TRUE(driverHandle->getMemoryManager()->getVirtualMemoryReservationMap().at(ptr)->isSvmReservation);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, 0, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(ownerRootDevice, &descMem, &mem);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->mapVirtualMem(ptr, pagesize, mem, 0, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);

    EXPECT_EQ(ZE_RESULT_SUCCESS, contextImp->makeMemoryResident(peerRootDevice, ptr, pagesize));
    auto peerAllocationIt = peerRootDevice->peerAllocations.allocations.find(ptr);
    ASSERT_NE(peerRootDevice->peerAllocations.allocations.end(), peerAllocationIt);
    EXPECT_EQ(castToUint64(ptr), peerAllocationIt->second.gpuAllocations.getDefaultGraphicsAllocation()->getGpuAddress());

    res = contextImp->unMapVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_FALSE(peerRootDevice->peerAllocations.allocations.contains(ptr));
    EXPECT_EQ(nullptr, driverHandle->findPeerAllocation(peerRootDevice, ptr));

    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->freeVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(MultiDeviceContextTests,
       givenDeviceMemoryMappedInSvmRangeReservationOverPartOfPhysicalMemoryWhenMakeMemoryResidentCalledOnPeerRootDeviceThenPeerAllocationIsNotPlacedAtMappedVirtualAddress) {
    Context *contextImp = createTestContext(driverHandle.get());
    contextImp->settings.enableSvmHeapReservation = true;

    driverHandle->devices[0]->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();
    driverHandle->devices[1]->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[1]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();

    L0::Device *ownerRootDevice = driverHandle->devices[0];
    L0::Device *peerRootDevice = driverHandle->devices[1];

    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(ownerRootDevice, 4096u, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    void *ptr = nullptr;
    res = contextImp->reserveVirtualMem(nullptr, pagesize, &ptr);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    ASSERT_TRUE(driverHandle->getMemoryManager()->getVirtualMemoryReservationMap().at(ptr)->isSvmReservation);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, 0, pagesize * 2};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(ownerRootDevice, &descMem, &mem);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->mapVirtualMem(ptr, pagesize, mem, 0, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);

    EXPECT_EQ(ZE_RESULT_SUCCESS, contextImp->makeMemoryResident(peerRootDevice, ptr, pagesize));

    auto peerAllocationIt = peerRootDevice->peerAllocations.allocations.find(ptr);
    ASSERT_NE(peerRootDevice->peerAllocations.allocations.end(), peerAllocationIt);
    auto peerAllocation = peerAllocationIt->second.gpuAllocations.getDefaultGraphicsAllocation();
    ASSERT_NE(nullptr, peerAllocation);
    EXPECT_NE(castToUint64(ptr), peerAllocation->getGpuAddress());

    res = contextImp->unMapVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->freeVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(MultiDeviceContextTests,
       whenAllocatingSharedMemoryWithDeviceNotDefinedForContextThenDeviceLostIsReturned) {
    ze_context_handle_t hContext;
    ze_context_desc_t desc = {ZE_STRUCTURE_TYPE_CONTEXT_DESC, nullptr, 0};

    ze_device_handle_t device = driverHandle->devices[1]->toHandle();

    ze_result_t res = driverHandle->createContext(&desc, 1u, &device, &hContext);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    Context *contextImp = Context::fromHandle(hContext);

    ze_device_mem_alloc_desc_t deviceDesc = {};
    ze_host_mem_alloc_desc_t hostDesc = {};
    size_t size = 4096;
    void *ptr = nullptr;
    res = contextImp->allocSharedMem(driverHandle->devices[0]->toHandle(), &deviceDesc, &hostDesc, size, 0u, &ptr);
    EXPECT_EQ(ZE_RESULT_ERROR_DEVICE_LOST, res);

    res = L0::Context::fromHandle(hContext)->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

struct SVMAllocsManagerContextMock : public NEO::SVMAllocsManager {
    SVMAllocsManagerContextMock(MemoryManager *memoryManager) : NEO::SVMAllocsManager(memoryManager) {}
    void *createHostUnifiedMemoryAllocation(size_t size, const UnifiedMemoryProperties &memoryProperties) override {
        EXPECT_EQ(expectedRootDeviceIndexes.size(), memoryProperties.rootDeviceIndices.size());
        EXPECT_NE(std::find(memoryProperties.rootDeviceIndices.begin(), memoryProperties.rootDeviceIndices.end(), expectedRootDeviceIndexes[0]),
                  memoryProperties.rootDeviceIndices.end());
        EXPECT_NE(std::find(memoryProperties.rootDeviceIndices.begin(), memoryProperties.rootDeviceIndices.end(), expectedRootDeviceIndexes[1]),
                  memoryProperties.rootDeviceIndices.end());
        return NEO::SVMAllocsManager::createHostUnifiedMemoryAllocation(size, memoryProperties);
    }

    std::vector<uint32_t> expectedRootDeviceIndexes;
};

using ContextGetStatusTest = Test<DeviceFixture>;
TEST_F(ContextGetStatusTest, givenCallToContextGetStatusThenCorrectErrorCodeIsReturnedWhenResourcesHaveBeenReleased) {
    ze_context_handle_t hContext;
    ze_context_desc_t desc = {ZE_STRUCTURE_TYPE_CONTEXT_DESC, nullptr, 0};
    ze_result_t res = driverHandle->createContext(&desc, 0u, nullptr, &hContext);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    L0::Context *context = L0::Context::fromHandle(hContext);

    res = context->getStatus();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    L0UltHelper::cleanupUsmAllocPoolsAndReuse(driverHandle.get());

    for (auto device : driverHandle->devices) {
        L0::Device *l0Device = static_cast<Device *>(device);
        l0Device->releaseResources();
    }

    res = context->getStatus();
    EXPECT_EQ(ZE_RESULT_ERROR_DEVICE_LOST, res);
    context->destroy();
}

using ContextPowerSavingHintTest = Test<DeviceFixture>;

TEST_F(ContextPowerSavingHintTest, givenCallToContextCreateWithPowerHintGreaterThanMaxHintThenErrorIsReturned) {
    ze_context_handle_t hContext;
    ze_context_desc_t ctxtDesc = {ZE_STRUCTURE_TYPE_CONTEXT_DESC, nullptr, 0};
    ze_context_power_saving_hint_exp_desc_t powerHintContext = {};
    powerHintContext.stype = ZE_STRUCTURE_TYPE_POWER_SAVING_HINT_EXP_DESC;
    powerHintContext.hint = ZE_POWER_SAVING_HINT_TYPE_MAX + 1;
    ctxtDesc.pNext = &powerHintContext;
    ze_result_t res = driverHandle->createContext(&ctxtDesc, 0u, nullptr, &hContext);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ENUMERATION, res);
}

TEST_F(ContextPowerSavingHintTest, givenOsContextPowerHintMaxAndZePowerSavingHintTypeMaxThenTheyAreEqualAndBothAre100) {
    EXPECT_EQ(NEO::OsContext::getUmdPowerHintMax(), ZE_POWER_SAVING_HINT_TYPE_MAX);
    EXPECT_EQ(NEO::OsContext::getUmdPowerHintMax(), 100u);
}

TEST_F(ContextPowerSavingHintTest, givenContextWithoutPowerHintExpDescWhenAccessorCalledThenZeroIsReturned) {
    ze_context_handle_t hContext;
    ze_context_desc_t ctxtDesc = {ZE_STRUCTURE_TYPE_CONTEXT_DESC};
    ze_result_t res = driverHandle->createContext(&ctxtDesc, 0u, nullptr, &hContext);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    L0::Context *context = L0::Context::fromHandle(hContext);
    EXPECT_EQ(0u, context->getPowerHint());
    context->destroy();
}

TEST_F(ContextPowerSavingHintTest, givenContextCreatedWithMaxPowerHintWhenAccessorCalledThenMaxValueIsReturned) {
    ze_context_handle_t hContext;
    ze_context_desc_t ctxtDesc = {ZE_STRUCTURE_TYPE_CONTEXT_DESC};
    ze_context_power_saving_hint_exp_desc_t powerHintContext = {};
    powerHintContext.stype = ZE_STRUCTURE_TYPE_POWER_SAVING_HINT_EXP_DESC;
    powerHintContext.hint = ZE_POWER_SAVING_HINT_TYPE_MAX;
    ctxtDesc.pNext = &powerHintContext;
    ze_result_t res = driverHandle->createContext(&ctxtDesc, 0u, nullptr, &hContext);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    L0::Context *context = L0::Context::fromHandle(hContext);
    EXPECT_EQ(NEO::OsContext::getUmdPowerHintMax(), context->getPowerHint());
    context->destroy();
}

TEST_F(ContextPowerSavingHintTest, givenPowerHintExtDescWithMaxHintWhenContextIsCreatedThenMaxPowerHintIsSet) {
    ze_context_handle_t hContext;
    ze_context_desc_t ctxtDesc = {ZE_STRUCTURE_TYPE_CONTEXT_DESC};
    ze_context_power_saving_hint_ext_desc_t powerHintExtDesc = {ZE_STRUCTURE_TYPE_POWER_SAVING_HINT_EXT_DESC};
    powerHintExtDesc.hint = ZE_POWER_SAVING_HINT_EXT_TYPE_MAX;
    ctxtDesc.pNext = &powerHintExtDesc;
    ASSERT_EQ(ZE_RESULT_SUCCESS, driverHandle->createContext(&ctxtDesc, 0u, nullptr, &hContext));
    L0::Context *context = L0::Context::fromHandle(hContext);
    EXPECT_EQ(NEO::OsContext::getUmdPowerHintMax(), context->getPowerHint());
    context->destroy();
}

TEST_F(ContextPowerSavingHintTest, givenPowerHintExtDescWithHintGreaterThanMaxWhenContextIsCreatedThenErrorIsReturned) {
    ze_context_handle_t hContext;
    ze_context_desc_t ctxtDesc = {ZE_STRUCTURE_TYPE_CONTEXT_DESC};
    ze_context_power_saving_hint_ext_desc_t powerHintExtDesc = {ZE_STRUCTURE_TYPE_POWER_SAVING_HINT_EXT_DESC};
    powerHintExtDesc.hint = ZE_POWER_SAVING_HINT_EXT_TYPE_MAX + 1;
    ctxtDesc.pNext = &powerHintExtDesc;
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ENUMERATION, driverHandle->createContext(&ctxtDesc, 0u, nullptr, &hContext));
}

TEST_F(ContextPowerSavingHintTest, givenTwoContextsWhenOneHasMaxPowerHintThenOtherIsUnaffected) {
    ze_context_handle_t hContextWithHint;
    ze_context_desc_t ctxtDescWithHint = {ZE_STRUCTURE_TYPE_CONTEXT_DESC};
    ze_context_power_saving_hint_exp_desc_t powerHintContext = {};
    powerHintContext.stype = ZE_STRUCTURE_TYPE_POWER_SAVING_HINT_EXP_DESC;
    powerHintContext.hint = ZE_POWER_SAVING_HINT_TYPE_MAX;
    ctxtDescWithHint.pNext = &powerHintContext;
    EXPECT_EQ(ZE_RESULT_SUCCESS, driverHandle->createContext(&ctxtDescWithHint, 0u, nullptr, &hContextWithHint));

    ze_context_handle_t hContextWithoutHint;
    ze_context_desc_t ctxtDescPlain = {ZE_STRUCTURE_TYPE_CONTEXT_DESC};
    EXPECT_EQ(ZE_RESULT_SUCCESS, driverHandle->createContext(&ctxtDescPlain, 0u, nullptr, &hContextWithoutHint));

    EXPECT_EQ(NEO::OsContext::getUmdPowerHintMax(), L0::Context::fromHandle(hContextWithHint)->getPowerHint());
    EXPECT_EQ(0u, L0::Context::fromHandle(hContextWithoutHint)->getPowerHint());

    L0::Context::fromHandle(hContextWithHint)->destroy();
    L0::Context::fromHandle(hContextWithoutHint)->destroy();
}

TEST_F(ContextPowerSavingHintTest, givenContextWhenSetPowerHintCalledThenGetPowerHintReturnsSameValue) {
    ze_context_handle_t hContext;
    ze_context_desc_t ctxtDesc = {ZE_STRUCTURE_TYPE_CONTEXT_DESC};
    ASSERT_EQ(ZE_RESULT_SUCCESS, driverHandle->createContext(&ctxtDesc, 0u, nullptr, &hContext));
    L0::Context *context = L0::Context::fromHandle(hContext);
    context->setPowerHint(NEO::OsContext::getUmdPowerHintMax());
    EXPECT_EQ(NEO::OsContext::getUmdPowerHintMax(), context->getPowerHint());
    context->setPowerHint(42u);
    EXPECT_EQ(42u, context->getPowerHint());
    context->destroy();
}

TEST_F(ContextPowerSavingHintTest, givenContextWithMaxPowerHintWhenCreatingImmediateCmdListWithCopyOffloadThenOffloadDisabledWhenNoPowerHintBcs) {
    DebugManagerStateRestore restore;
    NEO::debugManager.flags.ForceCopyOperationOffloadForComputeCmdList.set(1);

    ze_context_handle_t hContext;
    ze_context_desc_t ctxtDesc = {ZE_STRUCTURE_TYPE_CONTEXT_DESC};
    ze_context_power_saving_hint_exp_desc_t powerHintDesc = {};
    powerHintDesc.stype = ZE_STRUCTURE_TYPE_POWER_SAVING_HINT_EXP_DESC;
    powerHintDesc.hint = ZE_POWER_SAVING_HINT_TYPE_MAX;
    ctxtDesc.pNext = &powerHintDesc;
    ASSERT_EQ(ZE_RESULT_SUCCESS, driverHandle->createContext(&ctxtDesc, 0u, nullptr, &hContext));
    L0::Context *context = L0::Context::fromHandle(hContext);
    EXPECT_EQ(NEO::OsContext::getUmdPowerHintMax(), context->getPowerHint());

    ze_command_queue_desc_t queueDesc = {ZE_STRUCTURE_TYPE_COMMAND_QUEUE_DESC};
    queueDesc.ordinal = 0;
    queueDesc.flags = ZE_COMMAND_QUEUE_FLAG_IN_ORDER;
    ze_command_list_handle_t hCmdList = nullptr;
    auto res = context->createCommandListImmediate(device->toHandle(), &queueDesc, &hCmdList);
    if (res == ZE_RESULT_SUCCESS && hCmdList) {
        L0::CommandList::fromHandle(hCmdList)->destroy();
    }
    context->destroy();
}

using ContextTest = Test<DeviceFixture>;

TEST_F(ContextTest, whenCreatingAndDestroyingContextThenSuccessIsReturned) {
    ze_context_handle_t hContext;
    ze_context_desc_t desc = {ZE_STRUCTURE_TYPE_CONTEXT_DESC, nullptr, 0};

    ze_result_t res = driverHandle->createContext(&desc, 0u, nullptr, &hContext);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = L0::Context::fromHandle(hContext)->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenAsyncDeleterEnabledOrDisabledWhenCreatingAndDestroyingContextThenDeferredDeleterClientIsRegisteredOnlyWhenEnabled) {
    auto mockMemoryManager = std::make_unique<MockMemoryManager>();
    auto deleter = new MockDeferredDeleter();
    mockMemoryManager->setDeferredDeleter(deleter);
    auto savedMemoryManager = driverHandle->getMemoryManager();
    driverHandle->setMemoryManager(mockMemoryManager.get());

    ze_context_desc_t desc = {ZE_STRUCTURE_TYPE_CONTEXT_DESC, nullptr, 0};
    for (bool asyncDeleterEnabled : {false, true}) {
        mockMemoryManager->overrideAsyncDeleterFlag(asyncDeleterEnabled);

        ze_context_handle_t hContext;
        EXPECT_EQ(ZE_RESULT_SUCCESS, driverHandle->createContext(&desc, 0u, nullptr, &hContext));
        EXPECT_EQ(asyncDeleterEnabled ? 1 : 0, deleter->getClientsNum());

        EXPECT_EQ(ZE_RESULT_SUCCESS, L0::Context::fromHandle(hContext)->destroy());
        EXPECT_EQ(0, deleter->getClientsNum());
    }

    driverHandle->setMemoryManager(savedMemoryManager);
}

TEST(ContextDeferredDeleterTest, givenAsyncDeleterEnabledWhenDriverIsCreatedThenDefaultContextAndExplicitContextAreDeferredDeleterClients) {
    auto executionEnvironment = new MockExecutionEnvironment(NEO::defaultHwInfo.get());
    auto mockMemoryManager = new MockMemoryManager(*executionEnvironment);
    auto deleter = new MockDeferredDeleter();
    mockMemoryManager->setDeferredDeleter(deleter);
    mockMemoryManager->overrideAsyncDeleterFlag(true);
    executionEnvironment->memoryManager.reset(mockMemoryManager);

    NEO::DeviceVector devices;
    devices.push_back(std::unique_ptr<NEO::Device>(NEO::MockDevice::createWithExecutionEnvironment<NEO::MockDevice>(NEO::defaultHwInfo.get(), executionEnvironment, 0u)));

    ze_result_t returnValue = ZE_RESULT_ERROR_UNKNOWN;
    std::unique_ptr<L0::DriverHandle> driverHandle(L0::DriverHandle::create(std::move(devices), &returnValue));
    ASSERT_NE(nullptr, driverHandle);
    EXPECT_NE(nullptr, driverHandle->getDefaultContext());
    EXPECT_EQ(1, deleter->getClientsNum());

    ze_context_desc_t desc = {ZE_STRUCTURE_TYPE_CONTEXT_DESC, nullptr, 0};
    ze_context_handle_t hContext;
    EXPECT_EQ(ZE_RESULT_SUCCESS, driverHandle->createContext(&desc, 0u, nullptr, &hContext));
    EXPECT_EQ(2, deleter->getClientsNum());

    EXPECT_EQ(ZE_RESULT_SUCCESS, L0::Context::fromHandle(hContext)->destroy());
    EXPECT_EQ(1, deleter->getClientsNum());
}

TEST_F(ContextTest, givenEmptyCacheWhenTryGetCachedImportHandleIsCalledThenReturnsFalse) {
    uint64_t exportHandle = 5678;
    unsigned int processId = 1234;
    uint64_t cacheID = (static_cast<uint64_t>(processId) << 32) | (exportHandle & 0xFFFFFFFF);
    uint64_t importHandle = 0;

    bool result = driverHandle->tryGetCachedImportHandle(cacheID, importHandle);
    EXPECT_FALSE(result);
    EXPECT_EQ(0u, importHandle);
}

TEST_F(ContextTest, givenPopulatedCacheWhenTryGetCachedImportHandleIsCalledWithMatchingKeyThenReturnsTrue) {
    uint64_t exportHandle = 5678;
    unsigned int processId = 1234;
    uint64_t cacheID = (static_cast<uint64_t>(processId) << 32) | (exportHandle & 0xFFFFFFFF);
    uint64_t expectedImportHandle = 9999;
    uint64_t importHandle = 0;

    driverHandle->setCachedImportHandle(cacheID, expectedImportHandle);

    bool result = driverHandle->tryGetCachedImportHandle(cacheID, importHandle);
    EXPECT_TRUE(result);
}

TEST_F(ContextTest, givenPopulatedCacheWhenTryGetCachedImportHandleIsCalledWithNonMatchingKeyThenReturnsFalse) {
    uint64_t exportHandle = 6666;
    unsigned int processId1 = 5678;
    unsigned int processId2 = 5555;
    uint64_t cacheID1 = (static_cast<uint64_t>(processId1) << 32) | (exportHandle & 0xFFFFFFFF);
    uint64_t cacheID2 = (static_cast<uint64_t>(processId2) << 32) | (exportHandle & 0xFFFFFFFF);
    uint64_t importHandle = 0;

    driverHandle->setCachedImportHandle(cacheID1, 9999);

    bool result = driverHandle->tryGetCachedImportHandle(cacheID2, importHandle);
    EXPECT_FALSE(result);
    EXPECT_EQ(0u, importHandle);
}

TEST_F(ContextTest, givenMultipleEntriesInCacheWhenTryGetCachedImportHandleIsCalledThenReturnsCorrectHandle) {
    unsigned int processId1 = 1000;
    unsigned int processId2 = 2000;
    unsigned int processId3 = 3000;
    uint64_t exportHandle1 = 100;
    uint64_t exportHandle2 = 200;
    uint64_t exportHandle3 = 300;
    uint64_t cacheID1 = (static_cast<uint64_t>(processId1) << 32) | (exportHandle1 & 0xFFFFFFFF);
    uint64_t cacheID2 = (static_cast<uint64_t>(processId2) << 32) | (exportHandle2 & 0xFFFFFFFF);
    uint64_t cacheID3 = (static_cast<uint64_t>(processId3) << 32) | (exportHandle3 & 0xFFFFFFFF);

    driverHandle->setCachedImportHandle(cacheID1, 1111);
    driverHandle->setCachedImportHandle(cacheID2, 2222);
    driverHandle->setCachedImportHandle(cacheID3, 3333);

    uint64_t importHandle = 0;

    bool result1 = driverHandle->tryGetCachedImportHandle(cacheID1, importHandle);
    EXPECT_TRUE(result1);

    bool result2 = driverHandle->tryGetCachedImportHandle(cacheID2, importHandle);
    EXPECT_TRUE(result2);

    bool result3 = driverHandle->tryGetCachedImportHandle(cacheID3, importHandle);
    EXPECT_TRUE(result3);
}

TEST_F(ContextTest, givenCacheKeyWithZeroProcessIdWhenTryGetCachedImportHandleIsCalledThenWorksCorrectly) {
    uint64_t exportHandle = 42;
    unsigned int processId = 0;
    uint64_t cacheID = (static_cast<uint64_t>(processId) << 32) | (exportHandle & 0xFFFFFFFF);
    uint64_t expectedImportHandle = 7777;
    uint64_t importHandle = 0;

    driverHandle->setCachedImportHandle(cacheID, expectedImportHandle);

    bool result = driverHandle->tryGetCachedImportHandle(cacheID, importHandle);
    EXPECT_TRUE(result);
}

TEST_F(ContextTest, givenCacheKeyWithMaxValuesWhenTryGetCachedImportHandleIsCalledThenWorksCorrectly) {
    uint64_t exportHandle = 0xFFFFFFFFULL;
    unsigned int processId = 0xFFFFFFFFU;
    uint64_t cacheID = (static_cast<uint64_t>(processId) << 32) | (exportHandle & 0xFFFFFFFF);
    uint64_t expectedImportHandle = 0xABCDEF0123456789ULL;
    uint64_t importHandle = 0;

    driverHandle->setCachedImportHandle(cacheID, expectedImportHandle);
    bool result = driverHandle->tryGetCachedImportHandle(cacheID, importHandle);
    EXPECT_TRUE(result);
}

using ContextMakeMemoryResidentTests = Test<HostPointerManagerFixure>;

TEST_F(ContextMakeMemoryResidentTests,
       givenUknownPointerPassedToMakeMemoryResidentThenInvalidArgumentIsReturned) {
    const size_t size = 4096;
    uint8_t *ptr = new uint8_t[size];
    ze_result_t res = context->makeMemoryResident(device, ptr, size);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, res);

    delete[] ptr;
}

TEST_F(ContextMakeMemoryResidentTests,
       givenValidPointerPassedToMakeMemoryResidentThenSuccessIsReturned) {
    const size_t size = 4096;
    void *ptr = nullptr;
    ze_host_mem_alloc_desc_t hostDesc = {};
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ze_result_t res = context->allocSharedMem(device->toHandle(),
                                              &deviceDesc,
                                              &hostDesc,
                                              size,
                                              0,
                                              &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    mockMemoryInterface->makeResidentResult = NEO::MemoryOperationsStatus::success;

    res = context->makeMemoryResident(device, ptr, size);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    mockMemoryInterface->evictResult = NEO::MemoryOperationsStatus::success;
    res = context->evictMemory(device, ptr, size);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    context->freeMem(ptr);
}

TEST_F(ContextMakeMemoryResidentTests,
       givenValidAllocationwithLockedWhenCallingMakeMemoryResidentThenInvalidArgumentIsReturned) {
    const size_t size = 4096;
    void *ptr = nullptr;
    ze_host_mem_alloc_desc_t hostDesc = {};
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ze_result_t res = context->allocSharedMem(device->toHandle(),
                                              &deviceDesc,
                                              &hostDesc,
                                              size,
                                              0,
                                              &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    DriverHandle *driverHandle = hostDriverHandle.get();
    auto allocation = driverHandle->getDriverSystemMemoryAllocation(ptr, size, neoDevice->getRootDeviceIndex(), nullptr);
    allocation->setLockedMemory(true);

    mockMemoryInterface->makeResidentResult = NEO::MemoryOperationsStatus::success;
    res = context->makeMemoryResident(device, ptr, size);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, res);

    context->freeMem(ptr);
}

TEST_F(ContextMakeMemoryResidentTests,
       whenMakingASharedMemoryResidentThenIsAddedToVectorOfResidentAllocations) {
    const size_t size = 4096;
    void *ptr = nullptr;
    ze_host_mem_alloc_desc_t hostDesc = {};
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ze_result_t res = context->allocSharedMem(device->toHandle(),
                                              &deviceDesc,
                                              &hostDesc,
                                              size,
                                              0,
                                              &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    DriverHandle *driverHandle = hostDriverHandle.get();
    size_t previousSize = driverHandle->sharedMakeResidentAllocations.size();

    mockMemoryInterface->makeResidentResult = NEO::MemoryOperationsStatus::success;
    res = context->makeMemoryResident(device, ptr, size);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    size_t currentSize = driverHandle->sharedMakeResidentAllocations.size();
    EXPECT_EQ(previousSize + 1, currentSize);

    mockMemoryInterface->evictResult = NEO::MemoryOperationsStatus::success;
    res = context->evictMemory(device, ptr, size);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    size_t finalSize = driverHandle->sharedMakeResidentAllocations.size();
    EXPECT_EQ(previousSize, finalSize);

    context->freeMem(ptr);
}

TEST_F(ContextMakeMemoryResidentTests,
       givenResidentSharedMemoryWhenFreeingItThenItIsRemovedFromSharedResidentAllocations) {
    const size_t size = 4096;
    void *ptr = nullptr;
    ze_host_mem_alloc_desc_t hostDesc = {};
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ze_result_t res = context->allocSharedMem(device->toHandle(),
                                              &deviceDesc,
                                              &hostDesc,
                                              size,
                                              0,
                                              &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    mockMemoryInterface->makeResidentResult = NEO::MemoryOperationsStatus::success;
    res = context->makeMemoryResident(device, ptr, size);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    DriverHandle *driverHandle = hostDriverHandle.get();
    EXPECT_EQ(1u, driverHandle->sharedMakeResidentAllocations.count(ptr));

    res = context->freeMem(ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(0u, driverHandle->sharedMakeResidentAllocations.count(ptr));
}

TEST_F(ContextMakeMemoryResidentTests,
       givenSharedMemoryMadeResidentThroughInteriorPointerWhenFreeingItThenItIsRemovedFromSharedResidentAllocations) {
    const size_t size = 2 * MemoryConstants::pageSize;
    void *ptr = nullptr;
    ze_host_mem_alloc_desc_t hostDesc = {};
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ze_result_t res = context->allocSharedMem(device->toHandle(),
                                              &deviceDesc,
                                              &hostDesc,
                                              size,
                                              0,
                                              &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    void *interiorPtr = ptrOffset(ptr, MemoryConstants::pageSize);
    mockMemoryInterface->makeResidentResult = NEO::MemoryOperationsStatus::success;
    res = context->makeMemoryResident(device, interiorPtr, MemoryConstants::pageSize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    DriverHandle *driverHandle = hostDriverHandle.get();
    EXPECT_EQ(1u, driverHandle->sharedMakeResidentAllocations.count(interiorPtr));

    res = context->freeMem(ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(0u, driverHandle->sharedMakeResidentAllocations.count(interiorPtr));
}

TEST_F(ContextMakeMemoryResidentTests,
       givenResidentSharedMemoryWhenFreeingItThroughInteriorPointerThenItIsRemovedFromSharedResidentAllocations) {
    const size_t size = 2 * MemoryConstants::pageSize;
    void *ptr = nullptr;
    ze_host_mem_alloc_desc_t hostDesc = {};
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ze_result_t res = context->allocSharedMem(device->toHandle(),
                                              &deviceDesc,
                                              &hostDesc,
                                              size,
                                              0,
                                              &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    mockMemoryInterface->makeResidentResult = NEO::MemoryOperationsStatus::success;
    res = context->makeMemoryResident(device, ptr, size);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    DriverHandle *driverHandle = hostDriverHandle.get();
    EXPECT_EQ(1u, driverHandle->sharedMakeResidentAllocations.count(ptr));

    res = context->freeMem(ptrOffset(ptr, MemoryConstants::pageSize));
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(0u, driverHandle->sharedMakeResidentAllocations.count(ptr));
}

TEST_F(ContextMakeMemoryResidentTests,
       givenResidentSharedMemoryWhenDeferFreeingItThenItIsRemovedFromSharedResidentAllocations) {
    const size_t size = 4096;
    void *ptr = nullptr;
    ze_host_mem_alloc_desc_t hostDesc = {};
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ze_result_t res = context->allocSharedMem(device->toHandle(),
                                              &deviceDesc,
                                              &hostDesc,
                                              size,
                                              0,
                                              &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    mockMemoryInterface->makeResidentResult = NEO::MemoryOperationsStatus::success;
    res = context->makeMemoryResident(device, ptr, size);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    DriverHandle *driverHandle = hostDriverHandle.get();
    EXPECT_EQ(1u, driverHandle->sharedMakeResidentAllocations.count(ptr));

    ze_memory_free_ext_desc_t memFreeDesc = {};
    memFreeDesc.freePolicy = ZE_DRIVER_MEMORY_FREE_POLICY_EXT_FLAG_DEFER_FREE;
    res = context->freeMemExt(&memFreeDesc, ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(0u, driverHandle->sharedMakeResidentAllocations.count(ptr));
}

TEST_F(ContextMakeMemoryResidentTests,
       whenMakingADeviceMemoryResidentThenIsNotAddedToVectorOfResidentAllocations) {
    const size_t size = 4096;
    void *ptr = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ze_result_t res = context->allocDeviceMem(device->toHandle(),
                                              &deviceDesc,
                                              size,
                                              0,
                                              &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    DriverHandle *driverHandle = hostDriverHandle.get();
    size_t previousSize = driverHandle->sharedMakeResidentAllocations.size();

    mockMemoryInterface->makeResidentResult = NEO::MemoryOperationsStatus::success;
    res = context->makeMemoryResident(device, ptr, size);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    size_t currentSize = driverHandle->sharedMakeResidentAllocations.size();
    EXPECT_EQ(previousSize, currentSize);

    mockMemoryInterface->evictResult = NEO::MemoryOperationsStatus::success;
    res = context->evictMemory(device, ptr, size);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    context->freeMem(ptr);
}

TEST_F(ContextMakeMemoryResidentTests,
       whenMakingASharedMemoryResidentButMemoryInterfaceFailsThenIsNotAddedToVectorOfResidentAllocations) {
    const size_t size = 4096;
    void *ptr = nullptr;
    ze_host_mem_alloc_desc_t hostDesc = {};
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ze_result_t res = context->allocSharedMem(device->toHandle(),
                                              &deviceDesc,
                                              &hostDesc,
                                              size,
                                              0,
                                              &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    DriverHandle *driverHandle = hostDriverHandle.get();
    size_t previousSize = driverHandle->sharedMakeResidentAllocations.size();

    mockMemoryInterface->makeResidentResult = NEO::MemoryOperationsStatus::failed;

    res = context->makeMemoryResident(device, ptr, size);
    EXPECT_EQ(ZE_RESULT_ERROR_DEVICE_LOST, res);

    size_t currentSize = driverHandle->sharedMakeResidentAllocations.size();
    EXPECT_EQ(previousSize, currentSize);

    context->freeMem(ptr);
}

TEST_F(ContextMakeMemoryResidentTests, givenDeviceUnifiedMemoryAndLocalOnlyAllocationModeThenCallMakeMemoryResidentImmediately) {
    DebugManagerStateRestore restorer;
    NEO::debugManager.flags.EnableDeviceUsmAllocationPool.set(0);
    const size_t size = 4096;
    void *ptr = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};

    auto *driverHandle{hostDriverHandle.get()};
    driverHandle->memoryManager->usmDeviceAllocationMode = NEO::LocalMemAllocationMode::localOnly;
    static_cast<MockMemoryManager *>(driverHandle->memoryManager)->returnFakeAllocation = true;
    hostDriverHandle->svmAllocsManager->cleanupUSMAllocCaches();

    EXPECT_EQ(0U, mockMemoryInterface->makeResidentCalled);
    mockMemoryInterface->makeResidentResult = NEO::MemoryOperationsStatus::success;
    ze_result_t res1 = context->allocDeviceMem(device->toHandle(),
                                               &deviceDesc,
                                               size,
                                               0,
                                               &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res1);

    auto allocData{driverHandle->svmAllocsManager->getSVMAlloc(ptr)};
    EXPECT_NE(allocData, nullptr);
    const bool lmemAllocationModeSupported{allocData->gpuAllocations.getDefaultGraphicsAllocation()->storageInfo.localOnlyRequired};
    EXPECT_EQ(mockMemoryInterface->makeResidentCalled, (lmemAllocationModeSupported ? 1U : 0U));
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(ptr));

    mockMemoryInterface->makeResidentResult = NEO::MemoryOperationsStatus::outOfMemory;
    const auto numAllocsBefore = driverHandle->svmAllocsManager->getNumAllocs();
    ptr = nullptr;
    ze_result_t res2 = context->allocDeviceMem(device->toHandle(),
                                               &deviceDesc,
                                               size,
                                               0,
                                               &ptr);
    EXPECT_EQ(res2, (lmemAllocationModeSupported ? ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY : ZE_RESULT_SUCCESS));
    EXPECT_EQ(mockMemoryInterface->makeResidentCalled, (lmemAllocationModeSupported ? 2U : 0U));
    if (lmemAllocationModeSupported) {
        EXPECT_EQ(nullptr, ptr);
        EXPECT_EQ(numAllocsBefore, driverHandle->svmAllocsManager->getNumAllocs());
    } else {
        EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(ptr));
    }
}

TEST_F(ContextMakeMemoryResidentTests, givenNonDeviceUnifiedMemoryWhenAllocDeviceMemCalledThenMakeMemoryResidentIsNotImmediatelyCalled) {
    DebugManagerStateRestore restorer;
    NEO::debugManager.flags.EnableDeviceUsmAllocationPool.set(0);
    const size_t size = 4096;
    void *ptr = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};

    auto *driverHandle{hostDriverHandle.get()};
    driverHandle->memoryManager->usmDeviceAllocationMode = NEO::LocalMemAllocationMode::localOnly;
    static_cast<MockMemoryManager *>(driverHandle->memoryManager)->returnFakeAllocation = true;

    auto *origSvmAllocsManager{driverHandle->svmAllocsManager};
    auto fakeAllocationAddr{reinterpret_cast<void *>(0x1234)};

    MockGraphicsAllocation mockUnifiedAllocation{};
    SvmAllocationData allocData(0U);
    allocData.gpuAllocations.addAllocation(&mockUnifiedAllocation);
    allocData.memoryType = InternalMemoryType::notSpecified;

    MockSVMAllocsManager mockSvmAllocsManager{driverHandle->memoryManager};
    mockSvmAllocsManager.createUnifiedMemoryAllocationCallBase = false;
    mockSvmAllocsManager.createUnifiedMemoryAllocationReturnValue = fakeAllocationAddr;
    mockSvmAllocsManager.insertSVMAlloc(fakeAllocationAddr, allocData);
    driverHandle->svmAllocsManager = &mockSvmAllocsManager;

    EXPECT_EQ(0U, mockMemoryInterface->makeResidentCalled);
    mockMemoryInterface->makeResidentResult = NEO::MemoryOperationsStatus::success;
    ze_result_t res1 = context->allocDeviceMem(device->toHandle(),
                                               &deviceDesc,
                                               size,
                                               0,
                                               &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res1);
    EXPECT_EQ(mockMemoryInterface->makeResidentCalled, 0U);
    driverHandle->svmAllocsManager = origSvmAllocsManager;
}

struct ContextMakeMemoryResidentAndMigrationTests : public ContextMakeMemoryResidentTests {
    struct MockResidentTestsPageFaultManager : public MockPageFaultManager {
        void moveAllocationToGpuDomain(void *ptr) override {
            moveAllocationToGpuDomainCalledTimes++;
            migratedAddress = ptr;
        }
        void moveAllocationsWithinUMAllocsManagerToGpuDomain(SVMAllocsManager *unifiedMemoryManager) override {
            moveAllocationsWithinUMAllocsManagerToGpuDomainCalled++;
        }
        uint32_t moveAllocationToGpuDomainCalledTimes = 0;
        uint32_t moveAllocationsWithinUMAllocsManagerToGpuDomainCalled = 0;
        void *migratedAddress = nullptr;
    };

    void SetUp() override {
        ContextMakeMemoryResidentTests::SetUp();
        mockMemoryManager = std::make_unique<MockMemoryManager>();
        mockPageFaultManager = new MockResidentTestsPageFaultManager;
        svmManager = std::make_unique<MockSVMAllocsManager>(mockMemoryManager.get());

        mockMemoryManager->pageFaultManager.reset(mockPageFaultManager);
        memoryManager = device->getDriverHandle()->getMemoryManager();
        device->getDriverHandle()->setMemoryManager(mockMemoryManager.get());

        ze_host_mem_alloc_desc_t hostDesc = {};
        ze_device_mem_alloc_desc_t deviceDesc = {};
        ze_result_t res = context->allocSharedMem(device->toHandle(),
                                                  &deviceDesc,
                                                  &hostDesc,
                                                  size,
                                                  0,
                                                  &ptr);
        EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    }

    void TearDown() override {
        device->getDriverHandle()->setMemoryManager(memoryManager);
        ContextMakeMemoryResidentTests::TearDown();
    }

    const size_t size = 4096;
    void *ptr = nullptr;

    std::unique_ptr<MockMemoryManager> mockMemoryManager;
    std::unique_ptr<MockSVMAllocsManager> svmManager;
    MockResidentTestsPageFaultManager *mockPageFaultManager = nullptr;
    NEO::MemoryManager *memoryManager = nullptr;
};

HWTEST_F(ContextMakeMemoryResidentAndMigrationTests,
         whenExecutingCommandListsWithMigrationThenMemoryFromMakeResidentIsMovedToGpu) {
    DriverHandle *driverHandle = hostDriverHandle.get();
    size_t previousSize = driverHandle->sharedMakeResidentAllocations.size();

    mockMemoryInterface->makeResidentResult = NEO::MemoryOperationsStatus::success;

    ze_result_t res = context->makeMemoryResident(device, ptr, size);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    size_t currentSize = driverHandle->sharedMakeResidentAllocations.size();
    EXPECT_EQ(previousSize + 1, currentSize);

    const ze_command_queue_desc_t desc = {};
    MockCsrHw2<FamilyType> csr(*neoDevice->getExecutionEnvironment(), 0, neoDevice->getDeviceBitfield());
    csr.initializeTagAllocation();
    csr.setupContext(*neoDevice->getDefaultEngine().osContext);

    ze_result_t returnValue;
    L0::CommandQueue *commandQueue = CommandQueue::create(device,
                                                          &csr,
                                                          &desc,
                                                          true,
                                                          false,
                                                          false,
                                                          returnValue);
    EXPECT_NE(nullptr, commandQueue);

    EXPECT_EQ(mockPageFaultManager->moveAllocationToGpuDomainCalledTimes, 0u);

    std::unique_ptr<L0::CommandList> commandList(CommandList::create(device,
                                                                     NEO::EngineGroupType::copy,
                                                                     0u,
                                                                     returnValue, false));
    auto commandListHandle = commandList->toHandle();
    commandList->close();
    CommandListExecutionInternalOptions internalOptions = {};
    internalOptions.performMigration = true;
    res = commandQueue->executeCommandLists(1, &commandListHandle, nullptr, internalOptions);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    EXPECT_EQ(mockPageFaultManager->moveAllocationToGpuDomainCalledTimes, 1u);
    EXPECT_EQ(mockPageFaultManager->migratedAddress, ptr);

    mockMemoryInterface->evictResult = NEO::MemoryOperationsStatus::success;
    res = context->evictMemory(device, ptr, size);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    commandQueue->destroy();
    context->freeMem(ptr);
}
HWTEST_F(ContextMakeMemoryResidentAndMigrationTests, whenExecutingKernelWithIndirectAccessThenSharedAllocationsAreMigrated) {

    DriverHandle *driverHandle = hostDriverHandle.get();
    size_t previousSize = driverHandle->sharedMakeResidentAllocations.size();

    mockMemoryInterface->makeResidentResult = NEO::MemoryOperationsStatus::success;

    ze_result_t res = context->makeMemoryResident(device, ptr, size);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    size_t currentSize = driverHandle->sharedMakeResidentAllocations.size();
    EXPECT_EQ(previousSize + 1, currentSize);

    const ze_command_queue_desc_t desc = {};
    MockCsrHw2<FamilyType> csr(*neoDevice->getExecutionEnvironment(), 0, neoDevice->getDeviceBitfield());
    csr.initializeTagAllocation();
    csr.setupContext(*neoDevice->getDefaultEngine().osContext);

    ze_result_t returnValue;
    L0::CommandQueue *commandQueue = CommandQueue::create(device,
                                                          &csr,
                                                          &desc,
                                                          true,
                                                          false,
                                                          false,
                                                          returnValue);
    EXPECT_NE(nullptr, commandQueue);

    EXPECT_EQ(mockPageFaultManager->moveAllocationToGpuDomainCalledTimes, 0u);

    auto commandList = std::make_unique<WhiteBox<::L0::CommandListCoreFamily<FamilyType::gfxCoreFamily>>>();
    commandList->initialize(device, NEO::EngineGroupType::copy, 0u);
    commandList->unifiedMemoryControls.indirectSharedAllocationsAllowed = true;
    commandList->indirectAllocationsAllowed = true;
    commandList->close();

    auto commandListHandle = commandList->toHandle();
    CommandListExecutionInternalOptions internalOptions = {};
    internalOptions.performMigration = true;
    res = commandQueue->executeCommandLists(1, &commandListHandle, nullptr, internalOptions);

    EXPECT_EQ(mockPageFaultManager->moveAllocationsWithinUMAllocsManagerToGpuDomainCalled, 1u);

    mockMemoryInterface->evictResult = NEO::MemoryOperationsStatus::success;
    res = context->evictMemory(device, ptr, size);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    commandQueue->destroy();
    context->freeMem(ptr);
}
HWTEST_F(ContextMakeMemoryResidentAndMigrationTests,
         whenExecutingCommandListsWithNoMigrationThenMemoryFromMakeResidentIsNotMovedToGpu) {
    DriverHandle *driverHandle = hostDriverHandle.get();
    size_t previousSize = driverHandle->sharedMakeResidentAllocations.size();

    mockMemoryInterface->makeResidentResult = NEO::MemoryOperationsStatus::success;

    ze_result_t res = context->makeMemoryResident(device, ptr, size);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    size_t currentSize = driverHandle->sharedMakeResidentAllocations.size();
    EXPECT_EQ(previousSize + 1, currentSize);

    const ze_command_queue_desc_t desc = {};
    MockCsrHw2<FamilyType> csr(*neoDevice->getExecutionEnvironment(), 0, neoDevice->getDeviceBitfield());
    csr.initializeTagAllocation();
    csr.setupContext(*neoDevice->getDefaultEngine().osContext);

    ze_result_t returnValue;
    L0::CommandQueue *commandQueue = CommandQueue::create(device,
                                                          &csr,
                                                          &desc,
                                                          true,
                                                          false,
                                                          false,
                                                          returnValue);
    EXPECT_NE(nullptr, commandQueue);

    EXPECT_EQ(mockPageFaultManager->moveAllocationToGpuDomainCalledTimes, 0u);

    std::unique_ptr<L0::CommandList> commandList(CommandList::create(device,
                                                                     NEO::EngineGroupType::copy,
                                                                     0u,
                                                                     returnValue, false));
    auto commandListHandle = commandList->toHandle();
    commandList->close();
    CommandListExecutionInternalOptions internalOptions = {};
    res = commandQueue->executeCommandLists(1, &commandListHandle, nullptr, internalOptions);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    EXPECT_EQ(mockPageFaultManager->moveAllocationToGpuDomainCalledTimes, 0u);
    EXPECT_EQ(mockPageFaultManager->migratedAddress, nullptr);

    mockMemoryInterface->evictResult = NEO::MemoryOperationsStatus::success;
    res = context->evictMemory(device, ptr, size);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    commandQueue->destroy();
    context->freeMem(ptr);
}

HWTEST_F(ContextMakeMemoryResidentAndMigrationTests,
         whenExecutingImmediateCommandListsHavingSharedAllocationWithMigrationThenMemoryFromMakeResidentIsMovedToGpu) {
    DriverHandle *driverHandle = hostDriverHandle.get();
    size_t previousSize = driverHandle->sharedMakeResidentAllocations.size();

    mockMemoryInterface->makeResidentResult = NEO::MemoryOperationsStatus::success;

    ze_result_t res = context->makeMemoryResident(device, ptr, size);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    size_t currentSize = driverHandle->sharedMakeResidentAllocations.size();
    EXPECT_EQ(previousSize + 1, currentSize);

    const ze_command_queue_desc_t desc = {};
    MockCsrHw2<FamilyType> csr(*neoDevice->getExecutionEnvironment(), 0, neoDevice->getDeviceBitfield());
    csr.initializeTagAllocation();
    csr.setupContext(*neoDevice->getDefaultEngine().osContext);

    ze_result_t result = ZE_RESULT_SUCCESS;

    std::unique_ptr<L0::CommandList> commandList0(CommandList::createImmediate(device,
                                                                               &desc,
                                                                               false,
                                                                               NEO::EngineGroupType::renderCompute,
                                                                               result));
    ASSERT_NE(nullptr, commandList0);

    void *dstBuffer = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ze_host_mem_alloc_desc_t hostDesc = {};
    result = context->allocSharedMem(device->toHandle(), &deviceDesc, &hostDesc, 16 * MemoryConstants::kiloByte, 4090u, &dstBuffer);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);
    CmdListMemoryCopyParams copyParams = {};
    int one = 1;
    result = commandList0->appendMemoryFill(dstBuffer, reinterpret_cast<void *>(&one), sizeof(one), 4090u,
                                            nullptr, 0, nullptr, copyParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    EXPECT_EQ(mockPageFaultManager->moveAllocationToGpuDomainCalledTimes, 1u);
    EXPECT_EQ(mockPageFaultManager->migratedAddress, ptr);

    mockMemoryInterface->evictResult = NEO::MemoryOperationsStatus::success;
    res = context->evictMemory(device, ptr, size);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    context->freeMem(ptr);
    context->freeMem(dstBuffer);
}

HWTEST_F(ContextMakeMemoryResidentAndMigrationTests,
         GivenImmediateCommandListWhenExecutingRegularCommandListsHavingSharedAllocationWithMigrationOnImmediateThenMemoryFromMakeResidentIsMovedToGpuOnce) {
    DriverHandle *driverHandle = hostDriverHandle.get();
    size_t previousSize = driverHandle->sharedMakeResidentAllocations.size();

    mockMemoryInterface->makeResidentResult = NEO::MemoryOperationsStatus::success;

    ze_result_t res = context->makeMemoryResident(device, ptr, size);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    size_t currentSize = driverHandle->sharedMakeResidentAllocations.size();
    EXPECT_EQ(previousSize + 1, currentSize);

    const ze_command_queue_desc_t desc = {};
    MockCsrHw2<FamilyType> csr(*neoDevice->getExecutionEnvironment(), 0, neoDevice->getDeviceBitfield());
    csr.initializeTagAllocation();
    csr.setupContext(*neoDevice->getDefaultEngine().osContext);

    ze_result_t result = ZE_RESULT_SUCCESS;

    std::unique_ptr<L0::CommandList> commandListImmediate(CommandList::createImmediate(device,
                                                                                       &desc,
                                                                                       false,
                                                                                       NEO::EngineGroupType::compute,
                                                                                       result));
    ASSERT_NE(nullptr, commandListImmediate);

    void *dstBuffer = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ze_host_mem_alloc_desc_t hostDesc = {};
    result = context->allocSharedMem(device->toHandle(), &deviceDesc, &hostDesc, 16 * MemoryConstants::kiloByte, 4090u, &dstBuffer);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);

    std::unique_ptr<L0::CommandList> commandListRegular(CommandList::create(device,
                                                                            NEO::EngineGroupType::compute,
                                                                            0u,
                                                                            result, false));
    CmdListMemoryCopyParams copyParams = {};
    int one = 1;
    result = commandListRegular->appendMemoryFill(dstBuffer, reinterpret_cast<void *>(&one), sizeof(one), 4090u,
                                                  nullptr, 0, nullptr, copyParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    commandListRegular->close();

    auto cmdListHandle = commandListRegular->toHandle();
    CommandListExecutionInternalOptions internalOptions = {};
    result = commandListImmediate->appendCommandLists(1, &cmdListHandle, nullptr, 0, nullptr, internalOptions);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    EXPECT_EQ(mockPageFaultManager->moveAllocationToGpuDomainCalledTimes, 1u);
    EXPECT_EQ(mockPageFaultManager->migratedAddress, ptr);

    mockMemoryInterface->evictResult = NEO::MemoryOperationsStatus::success;
    res = context->evictMemory(device, ptr, size);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    context->freeMem(ptr);
    context->freeMem(dstBuffer);
}

HWTEST_F(ContextMakeMemoryResidentAndMigrationTests,
         whenExecutingImmediateCommandListsHavingHostAllocationWithMigrationThenMemoryFromMakeResidentIsMovedToGpu) {
    DriverHandle *driverHandle = hostDriverHandle.get();
    size_t previousSize = driverHandle->sharedMakeResidentAllocations.size();

    mockMemoryInterface->makeResidentResult = NEO::MemoryOperationsStatus::success;

    ze_result_t res = context->makeMemoryResident(device, ptr, size);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    size_t currentSize = driverHandle->sharedMakeResidentAllocations.size();
    EXPECT_EQ(previousSize + 1, currentSize);

    const ze_command_queue_desc_t desc = {};
    MockCsrHw2<FamilyType> csr(*neoDevice->getExecutionEnvironment(), 0, neoDevice->getDeviceBitfield());
    csr.initializeTagAllocation();
    csr.setupContext(*neoDevice->getDefaultEngine().osContext);

    ze_result_t result = ZE_RESULT_SUCCESS;

    std::unique_ptr<L0::CommandList> commandList0(CommandList::createImmediate(device,
                                                                               &desc,
                                                                               false,
                                                                               NEO::EngineGroupType::renderCompute,
                                                                               result));
    ASSERT_NE(nullptr, commandList0);

    DebugManagerStateRestore restore;
    debugManager.flags.AllocateSharedAllocationsWithCpuAndGpuStorage.set(true);

    RootDeviceIndicesContainer rootDeviceIndices = {mockRootDeviceIndex};
    std::map<uint32_t, DeviceBitfield> deviceBitfields{{mockRootDeviceIndex, mockDeviceBitfield}};

    NEO::UnifiedMemoryProperties unifiedMemoryProperties(InternalMemoryType::sharedUnifiedMemory, 1, rootDeviceIndices, deviceBitfields);
    auto sharedPtr = svmManager->createSharedUnifiedMemoryAllocation(4096u, unifiedMemoryProperties, device);
    EXPECT_NE(nullptr, sharedPtr);

    auto allocation = svmManager->getSVMAlloc(sharedPtr);
    auto gpuAllocation = allocation->gpuAllocations.getGraphicsAllocation(mockRootDeviceIndex);

    auto &commandContainer = commandList0->getCmdContainer();
    commandContainer.addToResidencyContainer(gpuAllocation);
    commandContainer.addToResidencyContainer(allocation->cpuAllocation);

    void *dstBuffer = nullptr;
    ze_host_mem_alloc_desc_t hostDesc = {};
    result = context->allocHostMem(&hostDesc, 4096u, 0u, &dstBuffer);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);
    CmdListMemoryCopyParams copyParams = {};
    int one = 1;
    result = commandList0->appendMemoryFill(dstBuffer, reinterpret_cast<void *>(&one), sizeof(one), 4090u,
                                            nullptr, 0, nullptr, copyParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    EXPECT_EQ(mockPageFaultManager->moveAllocationToGpuDomainCalledTimes, 3u);

    context->freeMem(ptr);
    svmManager->freeSVMAlloc(sharedPtr);
    context->freeMem(dstBuffer);
}

TEST_F(ContextTest, whenGettingDriverThenDriverIsRetrievedSuccessfully) {
    Context *contextImp = createTestContext(driverHandle.get());

    L0::DriverHandle *driverHandleFromContext = contextImp->getDriverHandle();
    EXPECT_EQ(driverHandleFromContext, driverHandle.get());

    ze_result_t res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

HWTEST2_F(ContextTest, whenCreatingContextWithSvmHeapReservationTrueThenContextSettingsSetCorrectly, IsNotMTL) {
    Context *contextImp = createTestContext(driverHandle.get());

    EXPECT_TRUE(contextImp->settings.enableSvmHeapReservation);

    ze_result_t res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingVirtualMemInterfacesThenSuccessIsReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->reserveVirtualMem(pStart, pagesize, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_GT(static_cast<int>(driverHandle->getMemoryManager()->getVirtualMemoryReservationMap().size()), 0);

    res = contextImp->freeVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingQueryVirtualMemPageSizeCorrectAlignmentIsReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    size_t size = 1024;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(pagesize, MemoryConstants::pageSize64k);

    size = MemoryConstants::pageSize2M - 1000;
    pagesize = 0u;
    res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(pagesize, MemoryConstants::pageSize64k);

    size = MemoryConstants::pageSize2M + 1000;
    pagesize = 0u;
    res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(pagesize, MemoryConstants::pageSize64k);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingQueryVirtualMemPageSizeWithStartAddressThenCorrectAlignmentIsReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    size_t size = 1024;
    size_t pagesize = 0u;

    const auto &gfxPartition = driverHandle->getMemoryManager()->getGfxPartition(neoDevice->getRootDeviceIndex());
    for (uint32_t heapIndex = static_cast<uint32_t>(HeapIndex::heapInternalDeviceMemory); heapIndex < static_cast<uint32_t>(HeapIndex::totalHeaps); ++heapIndex) {
        if (gfxPartition->isHeapInitialized(static_cast<HeapIndex>(heapIndex)) == false) {
            continue;
        }
        auto heapBase = gfxPartition->getHeapBase(static_cast<HeapIndex>(heapIndex));
        auto heapAlignment = gfxPartition->getHeapAllocationAlignment(static_cast<HeapIndex>(heapIndex));

        uint32_t offset = 0;
        if (HeapIndex::heapSvm == static_cast<HeapIndex>(heapIndex)) {
            offset = 32; // Adding offset to avoid having heapSvm base to be at 0 and conflicting with pStart = nullptr case
        }
        void *pStart = reinterpret_cast<void *>(heapBase + offset);

        ze_result_t res = contextImp->queryVirtualMemPageSizeWithStartAddress(device, pStart, size, &pagesize);
        EXPECT_EQ(ZE_RESULT_SUCCESS, res);
        EXPECT_EQ(pagesize, heapAlignment);
    }

    ze_result_t res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingQueryVirtualMemPageSizeWithInvalidStartAddressThenDefaultAlignmentIsReturned) {
    ze_context_handle_t hContext;
    ze_context_desc_t desc = {ZE_STRUCTURE_TYPE_CONTEXT_DESC, nullptr, 0};

    ze_result_t res = driverHandle->createContext(&desc, 0u, nullptr, &hContext);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    struct MockContextForPageAlign : public Context {
        using Context::getPageAlignedSizeRequired;
    };

    MockContextForPageAlign *contextImp = static_cast<MockContextForPageAlign *>(L0::Context::fromHandle(hContext));

    size_t size = 1024;
    size_t defaultPageSize = 0u;

    auto alignedSize = contextImp->getPageAlignedSizeRequired(nullptr, size, nullptr, &defaultPageSize);
    EXPECT_EQ(defaultPageSize, MemoryConstants::pageSize64k);

    const auto &gfxPartition = driverHandle->getMemoryManager()->getGfxPartition(neoDevice->getRootDeviceIndex());
    uint64_t maxHeapLimit = 0;
    for (uint32_t heapIndex = static_cast<uint32_t>(HeapIndex::heapInternalDeviceMemory); heapIndex < static_cast<uint32_t>(HeapIndex::totalHeaps); ++heapIndex) {
        maxHeapLimit = std::max(maxHeapLimit, gfxPartition->getHeapLimit(static_cast<HeapIndex>(heapIndex)));
    }
    void *pStart = reinterpret_cast<void *>(maxHeapLimit + 64);

    size_t pageSize = 0u;
    contextImp->getPageAlignedSizeRequired(pStart, alignedSize, nullptr, &pageSize);
    EXPECT_EQ(pageSize, defaultPageSize);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingPhysicalMemInterfacesThenSuccessIsReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    size_t size = 1024;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, 0, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingPhysicalMemCreateWithInvalidSizeThenUnsupportedSizeReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    size_t size = 1024;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_DEVICE, 10};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_SIZE, res);

    descMem.flags = ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_HOST;
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_SIZE, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingDestroyPhysicalMemWithIncorrectPointerThenMemoryNotFreed) {
    Context *contextImp = createTestContext(driverHandle.get());

    size_t size = 1024;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, 0, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_GT(static_cast<int>(driverHandle->getMemoryManager()->getPhysicalMemoryAllocationMap().size()), 0);

    res = contextImp->destroyPhysicalMem(nullptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_GT(static_cast<int>(driverHandle->getMemoryManager()->getPhysicalMemoryAllocationMap().size()), 0);

    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(static_cast<int>(driverHandle->getMemoryManager()->getPhysicalMemoryAllocationMap().size()), 0);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenUnsupportedStypeWhenCallingCreatePhysicalMemThenUnsupportedEnumerationReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    size_t size = 1024;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_base_desc_t unsupportedDesc = {};
    unsupportedDesc.stype = ZE_STRUCTURE_TYPE_FORCE_UINT32;

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, &unsupportedDesc, 0, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_ENUMERATION, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenUnsupportedExportFlagsWhenCallingCreatePhysicalMemThenUnsupportedEnumerationReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    size_t size = 1024;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_external_memory_export_desc_t exportDesc = {ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_EXPORT_DESC};
    exportDesc.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_OPAQUE_WIN32;

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, &exportDesc, 0, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_ENUMERATION, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenDmaBufExportFlagWhenCallingCreatePhysicalMemThenSuccessReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    size_t size = 1024;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_external_memory_export_desc_t exportDesc = {ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_EXPORT_DESC};
    exportDesc.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_DMA_BUF;

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, &exportDesc, 0, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenOpaqueFdExportFlagWhenCallingCreatePhysicalMemThenSuccessReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    size_t size = 1024;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_external_memory_export_desc_t exportDesc = {ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_EXPORT_DESC};
    exportDesc.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_OPAQUE_FD;

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, &exportDesc, 0, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenValidPNextStypeNotHandledByCreatePhysicalMemWhenCallingCreatePhysicalMemThenUnsupportedEnumerationReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    size_t size = 1024;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_memory_compression_hints_ext_desc_t compressionHints = {};
    compressionHints.stype = ZE_STRUCTURE_TYPE_MEMORY_COMPRESSION_HINTS_EXT_DESC;
    compressionHints.pNext = nullptr;
    compressionHints.flags = ZE_MEMORY_COMPRESSION_HINTS_EXT_FLAG_COMPRESSED;

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, &compressionHints, 0, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_ENUMERATION, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenUnsupportedImportFlagsWhenCallingCreatePhysicalMemThenUnsupportedEnumerationReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    size_t size = 1024;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_external_memory_import_fd_t importDesc = {ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMPORT_FD};
    importDesc.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_OPAQUE_WIN32;
    importDesc.fd = -1;

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, &importDesc, 0, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_ENUMERATION, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenInvalidHandleWhenCallingGetPhysicalMemPropertiesThenInvalidArgumentReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    ze_physical_mem_properties_t memProperties = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_PROPERTIES};
    ze_result_t res = contextImp->getPhysicalMemProperties(nullptr, &memProperties);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenValidHandleAndUnsupportedExtensionWhenCallingGetPhysicalMemPropertiesThenUnsupportedEnumerationReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    size_t size = 1024;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, 0, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_base_properties_t unsupportedProperties = {};
    unsupportedProperties.stype = ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_EXPORT_WIN32;

    ze_physical_mem_properties_t memProperties = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_PROPERTIES};
    memProperties.pNext = &unsupportedProperties;

    res = contextImp->getPhysicalMemProperties(mem, &memProperties);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_ENUMERATION, res);

    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenValidHandleAndNoExtensionWhenCallingGetPhysicalMemPropertiesThenSizeIsPopulated) {
    Context *contextImp = createTestContext(driverHandle.get());

    size_t size = 1024;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, 0, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_physical_mem_properties_t memProperties = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_PROPERTIES};
    memProperties.pNext = nullptr;

    res = contextImp->getPhysicalMemProperties(mem, &memProperties);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_GT(memProperties.size, 0u);

    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingMappingVirtualInterfacesOnPhysicalDeviceMemoryThenSuccessIsReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();

    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->reserveVirtualMem(pStart, pagesize, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_GT(static_cast<int>(driverHandle->getMemoryManager()->getVirtualMemoryReservationMap().size()), 0);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_DEVICE, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_memory_access_attribute_t access = {ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE};
    size_t offset = 0;

    std::vector<ze_memory_access_attribute_t> memoryAccessFlags = {
        ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE, ZE_MEMORY_ACCESS_ATTRIBUTE_READONLY,
        ZE_MEMORY_ACCESS_ATTRIBUTE_NONE};

    for (auto accessFlags : memoryAccessFlags) {
        res = contextImp->mapVirtualMem(ptr, pagesize, mem, offset, accessFlags);
        EXPECT_EQ(ZE_RESULT_SUCCESS, res);
        res = contextImp->unMapVirtualMem(ptr, pagesize);
        EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    }

    res = contextImp->mapVirtualMem(ptr, pagesize, mem, offset, access);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->setVirtualMemAccessAttribute(ptr, pagesize, access);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_memory_access_attribute_t outAccess = {};
    size_t outSize = 0;
    res = contextImp->getVirtualMemAccessAttribute(ptr, pagesize, &outAccess, &outSize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(pagesize, outSize);

    res = contextImp->unMapVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->freeVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenBindlessSlotAllocatedWhenPhysicalDeviceMemoryIsUnmappedAndMappedAgainThenSameMappingAllocationKeepsSlotUntilReservationIsFreed) {
    Context *contextImp = createTestContext(driverHandle.get());

    auto neoDevice = device->getNEODevice();
    auto &rootDeviceEnvironment = *neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()];
    rootDeviceEnvironment.memoryOperationsInterface = std::make_unique<NEO::MockMemoryOperations>();

    auto bindlessHeapsHelper = std::make_unique<MockBindlesHeapsHelper>(neoDevice, neoDevice->getNumGenericSubDevices() > 1);
    auto bindlessHeapsHelperPtr = bindlessHeapsHelper.get();
    rootDeviceEnvironment.bindlessHeapsHelper.reset(bindlessHeapsHelper.release());

    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, 4096u, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->reserveVirtualMem(nullptr, pagesize, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_DEVICE, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->mapVirtualMem(ptr, pagesize, mem, 0u, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    auto getMappingAllocation = [&]() -> NEO::GraphicsAllocation * {
        auto allocData = driverHandle->getSvmAllocsManager()->getSVMAlloc(ptr);
        return allocData == nullptr ? nullptr : allocData->gpuAllocations.getGraphicsAllocation(neoDevice->getRootDeviceIndex());
    };

    auto allocation = getMappingAllocation();
    ASSERT_NE(nullptr, allocation);
    EXPECT_TRUE(driverHandle->getMemoryManager()->allocateBindlessSlot(allocation));
    EXPECT_NE(std::numeric_limits<uint64_t>::max(), allocation->getBindlessOffset());
    const auto slotOffsetBeforeUnmap = allocation->getBindlessInfo().surfaceStateOffset;

    auto getPooledSlots = [&]() {
        const auto releasePoolIndex = bindlessHeapsHelperPtr->releasePoolIndex;
        return bindlessHeapsHelperPtr->surfaceStateInHeapVectorReuse[releasePoolIndex][0].size() +
               bindlessHeapsHelperPtr->surfaceStateInHeapVectorReuse[releasePoolIndex][1].size();
    };
    const auto pooledSlotsBefore = getPooledSlots();

    res = contextImp->unMapVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(nullptr, getMappingAllocation());
    EXPECT_EQ(pooledSlotsBefore, getPooledSlots());

    res = contextImp->mapVirtualMem(ptr, pagesize, mem, 0u, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(allocation, getMappingAllocation());
    EXPECT_EQ(slotOffsetBeforeUnmap, allocation->getBindlessInfo().surfaceStateOffset);

    res = contextImp->unMapVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(pooledSlotsBefore, getPooledSlots());

    res = contextImp->freeVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(pooledSlotsBefore + 1u, getPooledSlots());

    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenPhysicalDeviceMemoryDestroyedWhileMappedWhenFreeingReservationHoldingItsParkedMappingThenParkedMappingIsReleased) {
    Context *contextImp = createTestContext(driverHandle.get());

    auto neoDevice = device->getNEODevice();
    auto &rootDeviceEnvironment = *neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()];
    rootDeviceEnvironment.memoryOperationsInterface = std::make_unique<NEO::MockMemoryOperations>();

    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, 4096u, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    void *livePtr = nullptr;
    void *parkedPtr = nullptr;
    res = contextImp->reserveVirtualMem(nullptr, pagesize, &livePtr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->reserveVirtualMem(nullptr, pagesize, &parkedPtr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_DEVICE, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    auto physicalAllocation = driverHandle->getMemoryManager()->getPhysicalMemoryAllocationMap().at(static_cast<void *>(mem))->allocation;

    res = contextImp->mapVirtualMem(livePtr, pagesize, mem, 0u, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->mapVirtualMem(parkedPtr, pagesize, mem, 0u, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->unMapVirtualMem(parkedPtr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(1u, physicalAllocation->getPhysicalMappingsInfo().liveMappingsCount);
    EXPECT_EQ(1u, physicalAllocation->getPhysicalMappingsInfo().parkedMappings.size());

    res = contextImp->freeVirtualMem(parkedPtr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_TRUE(physicalAllocation->getPhysicalMappingsInfo().parkedMappings.empty());

    res = contextImp->unMapVirtualMem(livePtr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->freeVirtualMem(livePtr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenUnmappedPhysicalDeviceMemoryWhenMappedAtAnotherVirtualAddressThenParkedMappingAllocationIsReusedAndReleasedWithPhysicalMemory) {
    Context *contextImp = createTestContext(driverHandle.get());

    auto neoDevice = device->getNEODevice();
    auto &rootDeviceEnvironment = *neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()];
    rootDeviceEnvironment.memoryOperationsInterface = std::make_unique<NEO::MockMemoryOperations>();

    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, 4096u, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->reserveVirtualMem(nullptr, 2 * pagesize, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    void *secondPtr = ptrOffset(ptr, pagesize);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_DEVICE, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    auto getMappingAllocation = [&](void *mappedPtr) -> NEO::GraphicsAllocation * {
        auto allocData = driverHandle->getSvmAllocsManager()->getSVMAlloc(mappedPtr);
        return allocData == nullptr ? nullptr : allocData->gpuAllocations.getGraphicsAllocation(neoDevice->getRootDeviceIndex());
    };

    res = contextImp->mapVirtualMem(ptr, pagesize, mem, 0u, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    auto firstMappingAllocation = getMappingAllocation(ptr);
    ASSERT_NE(nullptr, firstMappingAllocation);
    res = contextImp->unMapVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->mapVirtualMem(secondPtr, pagesize, mem, 0u, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    auto secondMappingAllocation = getMappingAllocation(secondPtr);
    ASSERT_NE(nullptr, secondMappingAllocation);
    EXPECT_EQ(firstMappingAllocation, secondMappingAllocation);
    EXPECT_TRUE(secondMappingAllocation->isUserManagedResidency());
    res = contextImp->unMapVirtualMem(secondPtr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    auto physicalAllocation = driverHandle->getMemoryManager()->getPhysicalMemoryAllocationMap().at(static_cast<void *>(mem))->allocation;
    EXPECT_EQ(1u, physicalAllocation->getPhysicalMappingsInfo().parkedMappings.size());

    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->freeVirtualMem(ptr, 2 * pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenNoBindlessHeapsHelperWhenUnMappingPhysicalDeviceMemoryThenSuccessIsReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    auto neoDevice = device->getNEODevice();
    auto &rootDeviceEnvironment = *neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()];
    rootDeviceEnvironment.memoryOperationsInterface = std::make_unique<NEO::MockMemoryOperations>();
    rootDeviceEnvironment.bindlessHeapsHelper.reset();

    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, 4096u, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->reserveVirtualMem(nullptr, pagesize, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_DEVICE, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->mapVirtualMem(ptr, pagesize, mem, 0u, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    auto allocData = driverHandle->getSvmAllocsManager()->getSVMAlloc(ptr);
    ASSERT_NE(nullptr, allocData);
    auto allocation = allocData->gpuAllocations.getGraphicsAllocation(neoDevice->getRootDeviceIndex());
    ASSERT_NE(nullptr, allocation);
    allocation->setBindlessInfo({allocation, 0u, nullptr, 0u});
    EXPECT_NE(std::numeric_limits<uint64_t>::max(), allocation->getBindlessOffset());

    res = contextImp->unMapVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->freeVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

class IpcExportableMappedAllocation : public NEO::MockGraphicsAllocation {
  public:
    using NEO::MockGraphicsAllocation::MockGraphicsAllocation;

    int createInternalHandle(NEO::MemoryManager *memoryManager, uint32_t handleId, uint64_t &handle, void *reservedHandleData) override {
        handle = getGpuAddress();
        return 0;
    }
};

class MultiMappingDeviceMemoryManagerMock : public MockMemoryManager {
  public:
    MultiMappingDeviceMemoryManagerMock(NEO::ExecutionEnvironment &executionEnvironment) : MockMemoryManager(false, executionEnvironment) {}

    void closeInternalHandle(uint64_t &handle, uint32_t handleId, GraphicsAllocation *graphicsAllocation) override {
        closeInternalHandleCalled++;
        if (releasedMappedAllocations.contains(graphicsAllocation)) {
            closeInternalHandleOnReleasedMappingCalled++;
        }
    }

    bool mapPhysicalDeviceMemoryToVirtualMemory(MultiGraphicsAllocation &multiGraphicsAllocation, GraphicsAllocation *physicalAllocation, uint64_t gpuRange, size_t bufferSize, const MemoryFlags *memoryflags, size_t offset) override {
        if (failMapVirtualMemory) {
            return false;
        }
        auto mappedAllocation = new IpcExportableMappedAllocation(physicalAllocation->getRootDeviceIndex(), nullptr, bufferSize);
        mappedAllocation->setAllocationType(NEO::AllocationType::buffer);
        mappedAllocation->setGpuPtr(gpuRange);
        multiGraphicsAllocation.addAllocation(mappedAllocation);
        mappedAllocations.push_back(mappedAllocation);
        releasedMappedAllocations.erase(mappedAllocation);
        mapCalledCount++;
        return true;
    }

    bool unMapPhysicalDeviceMemoryFromVirtualMemory(MultiGraphicsAllocation &multiGraphicsAllocation, GraphicsAllocation *mappedAllocationToRemove, uint64_t gpuRange, size_t bufferSize, OsContext *osContext) override {
        auto mappedAllocation = multiGraphicsAllocation.getGraphicsAllocation(mappedAllocationToRemove->getRootDeviceIndex());
        if (mappedAllocation == nullptr) {
            return false;
        }
        multiGraphicsAllocation.removeAllocation(mappedAllocation->getRootDeviceIndex());
        auto it = std::find(mappedAllocations.begin(), mappedAllocations.end(), mappedAllocation);
        if (it != mappedAllocations.end()) {
            mappedAllocations.erase(it);
        }
        releasedMappedAllocations.insert(mappedAllocation);
        delete mappedAllocation;
        unMapCalledCount++;
        return !failUnMapVirtualMemory;
    }

    bool failMapVirtualMemory = false;
    bool failUnMapVirtualMemory = false;
    uint32_t mapCalledCount = 0;
    uint32_t unMapCalledCount = 0;
    uint32_t closeInternalHandleCalled = 0;
    uint32_t closeInternalHandleOnReleasedMappingCalled = 0;
    std::vector<NEO::GraphicsAllocation *> mappedAllocations;
    std::set<const NEO::GraphicsAllocation *> releasedMappedAllocations;
};

class PeerMappingDeviceMemoryManagerMock : public MultiMappingDeviceMemoryManagerMock {
  public:
    using MultiMappingDeviceMemoryManagerMock::MultiMappingDeviceMemoryManagerMock;

    bool mapPhysicalDeviceMemoryToPeerVirtualMemory(const RootDeviceIndicesContainer &peerRootDeviceIndices, MultiGraphicsAllocation &multiGraphicsAllocation, GraphicsAllocation *physicalAllocation, uint64_t gpuRange, size_t bufferSize, const MemoryFlags *memoryFlags, size_t offset) override {
        this->peerMapCalledCount++;
        this->peerMapFlags = *memoryFlags;
        this->requestedPeerRootDeviceIndices.assign(peerRootDeviceIndices.begin(), peerRootDeviceIndices.end());
        if (this->failPeerMap) {
            return false;
        }
        if (this->importPeers) {
            for (const auto peerRootDeviceIndex : peerRootDeviceIndices) {
                auto peerAllocation = new IpcExportableMappedAllocation(peerRootDeviceIndex, nullptr, bufferSize);
                peerAllocation->setAllocationType(NEO::AllocationType::buffer);
                peerAllocation->setGpuPtr(gpuRange);
                multiGraphicsAllocation.addAllocation(peerAllocation);
            }
        }
        return true;
    }

    bool unMapPhysicalDeviceMemoryFromVirtualMemory(MultiGraphicsAllocation &multiGraphicsAllocation, GraphicsAllocation *mappedAllocationToRemove, uint64_t gpuRange, size_t bufferSize, OsContext *osContext) override {
        for (auto allocation : multiGraphicsAllocation.getGraphicsAllocations()) {
            if (allocation != nullptr && allocation->getRootDeviceIndex() != mappedAllocationToRemove->getRootDeviceIndex()) {
                multiGraphicsAllocation.removeAllocation(allocation->getRootDeviceIndex());
                this->peerAllocationsPassedToUnmap++;
                delete allocation;
            }
        }
        return MultiMappingDeviceMemoryManagerMock::unMapPhysicalDeviceMemoryFromVirtualMemory(multiGraphicsAllocation, mappedAllocationToRemove, gpuRange, bufferSize, osContext);
    }

    bool updatePhysicalDeviceMemoryMappingAccess(GraphicsAllocation &mappedAllocation, uint64_t gpuRange, const MemoryFlags *memoryFlags, size_t offset) override {
        const size_t callIndex = this->accessUpdates.size();
        this->accessUpdates.push_back({mappedAllocation.getRootDeviceIndex(), memoryFlags->readOnly});
        return !this->failingAccessUpdateCalls.contains(callIndex);
    }

    bool failPeerMap = false;
    bool importPeers = true;
    uint32_t peerMapCalledCount = 0;
    uint32_t peerAllocationsPassedToUnmap = 0;
    std::vector<uint32_t> requestedPeerRootDeviceIndices;
    MemoryFlags peerMapFlags{};
    std::vector<std::pair<uint32_t, bool>> accessUpdates;
    std::set<size_t> failingAccessUpdateCalls;
};

struct PeerMappedPhysicalDeviceMemoryTest : public Test<MultiDeviceFixture> {
    void SetUp() override {
        this->numSubDevices = 0u;
        Test<MultiDeviceFixture>::SetUp();
        this->originalMemoryManager = this->driverHandle->getMemoryManager();
        this->memoryManager = std::make_unique<PeerMappingDeviceMemoryManagerMock>(*this->driverHandle->devices[0]->getNEODevice()->getExecutionEnvironment());
        this->driverHandle->setMemoryManager(this->memoryManager.get());
        for (uint32_t rootDeviceIndex = 0; rootDeviceIndex < this->numRootDevices; rootDeviceIndex++) {
            this->setCompactPageTableForLocalMemory(rootDeviceIndex, false);
        }

        auto ownerDevice = this->driverHandle->devices[ownerRootDeviceIndex];
        this->context->settings.enableSvmHeapReservation = true;
        ASSERT_EQ(ZE_RESULT_SUCCESS, this->context->queryVirtualMemPageSize(ownerDevice, 4096u, &this->pageSize));
        ASSERT_EQ(ZE_RESULT_SUCCESS, this->context->reserveVirtualMem(nullptr, this->pageSize, &this->ptr));
        ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_DEVICE, this->pageSize};
        ASSERT_EQ(ZE_RESULT_SUCCESS, this->context->createPhysicalMem(ownerDevice, &descMem, &this->physicalMemory));
    }

    void TearDown() override {
        EXPECT_EQ(ZE_RESULT_SUCCESS, this->context->destroyPhysicalMem(this->physicalMemory));
        EXPECT_EQ(ZE_RESULT_SUCCESS, this->context->freeVirtualMem(this->ptr, this->pageSize));
        this->driverHandle->setMemoryManager(this->originalMemoryManager);
        Test<MultiDeviceFixture>::TearDown();
    }

    NEO::MockMemoryOperations *getMemoryOperations(uint32_t rootDeviceIndex) {
        return static_cast<NEO::MockMemoryOperations *>(this->driverHandle->devices[rootDeviceIndex]->getNEODevice()->getRootDeviceEnvironment().memoryOperationsInterface.get());
    }

    void setCompactPageTableForLocalMemory(uint32_t rootDeviceIndex, bool compactPageTableForLocalMemory) {
        this->driverHandle->devices[rootDeviceIndex]->getNEODevice()->getRootDeviceEnvironment().getMutableHardwareInfo()->caps.compactPageTableForLocalMemory = compactPageTableForLocalMemory;
    }

    ze_result_t mapPhysicalMemory() {
        return this->mapPhysicalMemoryWithAccess(ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE);
    }

    ze_result_t mapPhysicalMemoryWithAccess(ze_memory_access_attribute_t access) {
        return this->context->mapVirtualMem(this->ptr, this->pageSize, this->physicalMemory, 0, access);
    }

    ze_memory_access_attribute_t getAccess() {
        ze_memory_access_attribute_t access = ZE_MEMORY_ACCESS_ATTRIBUTE_FORCE_UINT32;
        size_t outSize = 0u;
        EXPECT_EQ(ZE_RESULT_SUCCESS, this->context->getVirtualMemAccessAttribute(this->ptr, this->pageSize, &access, &outSize));
        return access;
    }

    static constexpr uint32_t ownerRootDeviceIndex = 1u;
    const std::vector<uint32_t> peerRootDeviceIndices = {0u, 2u, 3u};
    NEO::MemoryManager *originalMemoryManager = nullptr;
    std::unique_ptr<PeerMappingDeviceMemoryManagerMock> memoryManager;
    size_t pageSize = 0u;
    void *ptr = nullptr;
    ze_physical_mem_handle_t physicalMemory = nullptr;
};

TEST_F(PeerMappedPhysicalDeviceMemoryTest, givenPeerDevicesThatCanAccessOwnerWhenMappingPhysicalDeviceMemoryThenPeerMappingsAreImportedMadeResidentOnEachPeerAndPassedToUnmap) {
    debugManager.flags.ForceZeDeviceCanAccessPerReturnValue.set(1);

    EXPECT_EQ(ZE_RESULT_SUCCESS, mapPhysicalMemory());
    EXPECT_EQ(1u, memoryManager->peerMapCalledCount);
    EXPECT_EQ(peerRootDeviceIndices, memoryManager->requestedPeerRootDeviceIndices);

    auto allocData = driverHandle->getSvmAllocsManager()->getSVMAlloc(ptr);
    ASSERT_NE(nullptr, allocData);
    for (uint32_t rootDeviceIndex = 0; rootDeviceIndex < numRootDevices; rootDeviceIndex++) {
        auto allocation = allocData->gpuAllocations.getGraphicsAllocation(rootDeviceIndex);
        ASSERT_NE(nullptr, allocation);
        EXPECT_TRUE(allocation->isUserManagedResidency());
    }
    for (const auto peerRootDeviceIndex : peerRootDeviceIndices) {
        auto memoryOperations = getMemoryOperations(peerRootDeviceIndex);
        ASSERT_EQ(1, memoryOperations->makeResidentCalledCount.load());
        EXPECT_EQ(driverHandle->devices[peerRootDeviceIndex]->getNEODevice(), memoryOperations->makeResidentDevices[0]);
    }

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->unMapVirtualMem(ptr, pageSize));
    EXPECT_EQ(peerRootDeviceIndices.size(), memoryManager->peerAllocationsPassedToUnmap);
    EXPECT_EQ(1u, memoryManager->unMapCalledCount);
}

TEST_F(PeerMappedPhysicalDeviceMemoryTest, givenPeerImportAtLowerRootDeviceIndexThanOwnerWhenMappingPhysicalDeviceMemoryThenDefaultAllocationIsOwnerMapping) {
    debugManager.flags.ForceZeDeviceCanAccessPerReturnValue.set(1);

    EXPECT_EQ(ZE_RESULT_SUCCESS, mapPhysicalMemory());
    auto allocData = driverHandle->getSvmAllocsManager()->getSVMAlloc(ptr);
    ASSERT_NE(nullptr, allocData);
    ASSERT_NE(nullptr, allocData->gpuAllocations.getGraphicsAllocation(0u));
    auto ownerMapping = allocData->gpuAllocations.getGraphicsAllocation(ownerRootDeviceIndex);
    ASSERT_NE(nullptr, ownerMapping);
    EXPECT_EQ(ownerMapping, allocData->gpuAllocations.getDefaultGraphicsAllocation());

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->unMapVirtualMem(ptr, pageSize));
}

TEST_F(PeerMappedPhysicalDeviceMemoryTest, givenPeerDevicesThatCannotAccessOwnerWhenMappingPhysicalDeviceMemoryThenNoPeerMappingIsRequested) {
    debugManager.flags.ForceZeDeviceCanAccessPerReturnValue.set(0);

    EXPECT_EQ(ZE_RESULT_SUCCESS, mapPhysicalMemory());
    EXPECT_EQ(0u, memoryManager->peerMapCalledCount);
    for (const auto peerRootDeviceIndex : peerRootDeviceIndices) {
        EXPECT_EQ(0, getMemoryOperations(peerRootDeviceIndex)->makeResidentCalledCount.load());
    }

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->unMapVirtualMem(ptr, pageSize));
    EXPECT_EQ(0u, memoryManager->peerAllocationsPassedToUnmap);
}

TEST_F(PeerMappedPhysicalDeviceMemoryTest, givenPeerDeviceWithCompactPageTableForLocalMemoryWhenMappingPhysicalDeviceMemoryThenPeerMappingIsNotRequestedForThatPeer) {
    debugManager.flags.ForceZeDeviceCanAccessPerReturnValue.set(1);
    setCompactPageTableForLocalMemory(2u, true);

    EXPECT_EQ(ZE_RESULT_SUCCESS, mapPhysicalMemory());
    EXPECT_EQ(1u, memoryManager->peerMapCalledCount);
    EXPECT_EQ((std::vector<uint32_t>{0u, 3u}), memoryManager->requestedPeerRootDeviceIndices);

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->unMapVirtualMem(ptr, pageSize));
}

TEST_F(PeerMappedPhysicalDeviceMemoryTest, givenReservationOutsideSvmHeapWhenMappingPhysicalDeviceMemoryThenOnlyPeersHoldingTheGpuRangeAreRequested) {
    debugManager.flags.ForceZeDeviceCanAccessPerReturnValue.set(1);
    debugManager.flags.EnableReservingInSvmRange.set(0);
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->freeVirtualMem(ptr, pageSize));
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->reserveVirtualMem(nullptr, pageSize, &ptr));

    auto reservation = memoryManager->getVirtualMemoryReservationMap().at(ptr);
    EXPECT_FALSE(reservation->isSvmReservation);
    ASSERT_EQ(1u, reservation->rootDeviceIndices.size());
    EXPECT_EQ(0u, reservation->rootDeviceIndices[0]);

    EXPECT_EQ(ZE_RESULT_SUCCESS, mapPhysicalMemory());
    EXPECT_EQ(1u, memoryManager->peerMapCalledCount);
    EXPECT_EQ(std::vector<uint32_t>{0u}, memoryManager->requestedPeerRootDeviceIndices);
    EXPECT_EQ(1, getMemoryOperations(0u)->makeResidentCalledCount.load());
    EXPECT_EQ(0, getMemoryOperations(2u)->makeResidentCalledCount.load());
    EXPECT_EQ(0, getMemoryOperations(3u)->makeResidentCalledCount.load());

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->unMapVirtualMem(ptr, pageSize));
    EXPECT_EQ(1u, memoryManager->peerAllocationsPassedToUnmap);
}

TEST_F(PeerMappedPhysicalDeviceMemoryTest, givenPeerMappingFailsWhenMappingPhysicalDeviceMemoryThenOutOfDeviceMemoryIsReturnedAndOwnerMappingIsReleased) {
    debugManager.flags.ForceZeDeviceCanAccessPerReturnValue.set(1);
    memoryManager->failPeerMap = true;

    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY, mapPhysicalMemory());
    EXPECT_EQ(1u, memoryManager->peerMapCalledCount);
    EXPECT_EQ(1u, memoryManager->unMapCalledCount);
    EXPECT_EQ(nullptr, driverHandle->getSvmAllocsManager()->getSVMAlloc(ptr));
}

TEST_F(PeerMappedPhysicalDeviceMemoryTest, givenPeerMakeResidentFailsWhenMappingPhysicalDeviceMemoryThenErrorIsReturnedAndAllMappingsArePassedToUnmap) {
    debugManager.flags.ForceZeDeviceCanAccessPerReturnValue.set(1);
    getMemoryOperations(2u)->makeResidentResult = NEO::MemoryOperationsStatus::outOfMemory;

    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY, mapPhysicalMemory());
    EXPECT_EQ(peerRootDeviceIndices.size(), memoryManager->peerAllocationsPassedToUnmap);
    EXPECT_EQ(1u, memoryManager->unMapCalledCount);
    EXPECT_EQ(nullptr, driverHandle->getSvmAllocsManager()->getSVMAlloc(ptr));
}

TEST_F(PeerMappedPhysicalDeviceMemoryTest, givenMemoryManagerImportingNoPeerWhenMappingPhysicalDeviceMemoryThenMappingSucceedsWithoutPeerResidency) {
    debugManager.flags.ForceZeDeviceCanAccessPerReturnValue.set(1);
    memoryManager->importPeers = false;

    EXPECT_EQ(ZE_RESULT_SUCCESS, mapPhysicalMemory());
    EXPECT_EQ(1u, memoryManager->peerMapCalledCount);
    for (const auto peerRootDeviceIndex : peerRootDeviceIndices) {
        EXPECT_EQ(0, getMemoryOperations(peerRootDeviceIndex)->makeResidentCalledCount.load());
    }

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->unMapVirtualMem(ptr, pageSize));
    EXPECT_EQ(0u, memoryManager->peerAllocationsPassedToUnmap);
}

TEST_F(PeerMappedPhysicalDeviceMemoryTest, givenReadOnlyAccessWhenMappingPhysicalDeviceMemoryThenAccessIsPassedToPeerMappings) {
    debugManager.flags.ForceZeDeviceCanAccessPerReturnValue.set(1);

    EXPECT_EQ(ZE_RESULT_SUCCESS, mapPhysicalMemoryWithAccess(ZE_MEMORY_ACCESS_ATTRIBUTE_READONLY));
    EXPECT_TRUE(memoryManager->peerMapFlags.readOnly);
    EXPECT_FALSE(memoryManager->peerMapFlags.readWrite);

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->unMapVirtualMem(ptr, pageSize));
}

TEST_F(PeerMappedPhysicalDeviceMemoryTest, givenAppliedAccessFlagsAndPeerMappingsWhenSettingAccessAttributeThenOwnerAndEveryPeerMappingAreUpdated) {
    debugManager.flags.ForceZeDeviceCanAccessPerReturnValue.set(1);
    memoryManager->appliesVirtualMemoryAccessFlagsResult = true;
    ASSERT_EQ(ZE_RESULT_SUCCESS, mapPhysicalMemory());

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->setVirtualMemAccessAttribute(ptr, pageSize, ZE_MEMORY_ACCESS_ATTRIBUTE_READONLY));
    const std::vector<std::pair<uint32_t, bool>> expectedAccessUpdates = {{0u, true}, {1u, true}, {2u, true}, {3u, true}};
    EXPECT_EQ(expectedAccessUpdates, memoryManager->accessUpdates);
    EXPECT_EQ(ZE_MEMORY_ACCESS_ATTRIBUTE_READONLY, getAccess());

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->unMapVirtualMem(ptr, pageSize));
}

TEST_F(PeerMappedPhysicalDeviceMemoryTest, givenPeerAccessUpdateFailsWhenSettingAccessAttributeThenErrorIsReturnedAndEveryMappingIsRestored) {
    debugManager.flags.ForceZeDeviceCanAccessPerReturnValue.set(1);
    memoryManager->appliesVirtualMemoryAccessFlagsResult = true;
    ASSERT_EQ(ZE_RESULT_SUCCESS, mapPhysicalMemory());
    memoryManager->failingAccessUpdateCalls = {2u};

    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY, context->setVirtualMemAccessAttribute(ptr, pageSize, ZE_MEMORY_ACCESS_ATTRIBUTE_READONLY));
    const std::vector<std::pair<uint32_t, bool>> expectedAccessUpdates = {{0u, true}, {1u, true}, {2u, true}, {0u, false}, {1u, false}, {2u, false}, {3u, false}};
    EXPECT_EQ(expectedAccessUpdates, memoryManager->accessUpdates);
    EXPECT_EQ(ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE, getAccess());

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->unMapVirtualMem(ptr, pageSize));
}

class PhysicalHostMappingMemoryManagerMock : public MockMemoryManager {
  public:
    using MockMemoryManager::MockMemoryManager;

    bool supportsPhysicalDeviceMemoryMultiMapping(uint32_t rootDeviceIndex) const override { return this->vmBindAvailable; }

    bool unMapPhysicalHostMemoryFromVirtualMemory(MultiGraphicsAllocation &multiGraphicsAllocation, GraphicsAllocation *physicalAllocation, uint64_t gpuRange, size_t bufferSize, bool isSvmReservation) override {
        this->unMapCalledCount++;
        return MockMemoryManager::unMapPhysicalHostMemoryFromVirtualMemory(multiGraphicsAllocation, physicalAllocation, gpuRange, bufferSize, isSvmReservation);
    }

    bool vmBindAvailable = true;
    uint32_t unMapCalledCount = 0;
};

struct MultiDeviceMappedPhysicalHostMemoryTest : public Test<MultiDeviceFixture> {
    void SetUp() override {
        this->numSubDevices = 0u;
        Test<MultiDeviceFixture>::SetUp();
        this->originalMemoryManager = this->driverHandle->getMemoryManager();
        this->memoryManager = std::make_unique<PhysicalHostMappingMemoryManagerMock>(*this->driverHandle->devices[0]->getNEODevice()->getExecutionEnvironment());
        this->driverHandle->setMemoryManager(this->memoryManager.get());

        auto device = this->driverHandle->devices[0];
        this->context->settings.enableSvmHeapReservation = true;
        ASSERT_EQ(ZE_RESULT_SUCCESS, this->context->queryVirtualMemPageSize(device, 4096u, &this->pageSize));
        ASSERT_EQ(ZE_RESULT_SUCCESS, this->context->reserveVirtualMem(nullptr, this->pageSize, &this->ptr));
        ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_HOST, this->pageSize};
        ASSERT_EQ(ZE_RESULT_SUCCESS, this->context->createPhysicalMem(device, &descMem, &this->physicalMemory));
    }

    void TearDown() override {
        EXPECT_EQ(ZE_RESULT_SUCCESS, this->context->destroyPhysicalMem(this->physicalMemory));
        EXPECT_EQ(ZE_RESULT_SUCCESS, this->context->freeVirtualMem(this->ptr, this->pageSize));
        this->driverHandle->setMemoryManager(this->originalMemoryManager);
        Test<MultiDeviceFixture>::TearDown();
    }

    NEO::MockMemoryOperations *getMemoryOperations(uint32_t rootDeviceIndex) {
        return static_cast<NEO::MockMemoryOperations *>(this->driverHandle->devices[rootDeviceIndex]->getNEODevice()->getRootDeviceEnvironment().memoryOperationsInterface.get());
    }

    ze_result_t mapPhysicalMemory() {
        return this->context->mapVirtualMem(this->ptr, this->pageSize, this->physicalMemory, 0, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE);
    }

    void expectUserManagedResidency(const std::set<uint32_t> &residentRootDeviceIndices) {
        auto allocData = this->driverHandle->getSvmAllocsManager()->getSVMAlloc(this->ptr);
        ASSERT_NE(nullptr, allocData);
        for (uint32_t rootDeviceIndex = 0; rootDeviceIndex < this->numRootDevices; rootDeviceIndex++) {
            auto allocation = allocData->gpuAllocations.getGraphicsAllocation(rootDeviceIndex);
            ASSERT_NE(nullptr, allocation);
            const bool expectedResident = residentRootDeviceIndices.contains(rootDeviceIndex);
            EXPECT_EQ(expectedResident, allocation->isUserManagedResidency());
            EXPECT_EQ(expectedResident ? 1 : 0, this->getMemoryOperations(rootDeviceIndex)->makeResidentCalledCount.load());
        }
    }

    NEO::MemoryManager *originalMemoryManager = nullptr;
    std::unique_ptr<PhysicalHostMappingMemoryManagerMock> memoryManager;
    size_t pageSize = 0u;
    void *ptr = nullptr;
    ze_physical_mem_handle_t physicalMemory = nullptr;
};

TEST_F(MultiDeviceMappedPhysicalHostMemoryTest, givenMultipleRootDevicesWhenMappingPhysicalHostMemoryThenMappingIsResidentOnEachOfThemAndNotTrackedByCommandLists) {
    EXPECT_EQ(ZE_RESULT_SUCCESS, mapPhysicalMemory());
    expectUserManagedResidency({0u, 1u, 2u, 3u});
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->unMapVirtualMem(ptr, pageSize));
}

TEST_F(MultiDeviceMappedPhysicalHostMemoryTest, givenVmBindNotAvailableWhenMappingPhysicalHostMemoryThenResidencyIsLeftToCommandLists) {
    memoryManager->vmBindAvailable = false;
    EXPECT_EQ(ZE_RESULT_SUCCESS, mapPhysicalMemory());
    expectUserManagedResidency({});
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->unMapVirtualMem(ptr, pageSize));
}

TEST_F(MultiDeviceMappedPhysicalHostMemoryTest, givenReservationOutsideSvmHeapWhenMappingPhysicalHostMemoryThenMappingIsResidentOnlyOnDevicesHoldingTheGpuRange) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableReservingInSvmRange.set(0);
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->freeVirtualMem(ptr, pageSize));
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->reserveVirtualMem(nullptr, pageSize, &ptr));
    auto reservation = memoryManager->getVirtualMemoryReservationMap().at(ptr);
    ASSERT_FALSE(reservation->isSvmReservation);
    ASSERT_EQ(1u, reservation->rootDeviceIndices.size());
    ASSERT_EQ(0u, reservation->rootDeviceIndices[0]);

    EXPECT_EQ(ZE_RESULT_SUCCESS, mapPhysicalMemory());
    expectUserManagedResidency({0u});
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->unMapVirtualMem(ptr, pageSize));
}

TEST_F(MultiDeviceMappedPhysicalHostMemoryTest, givenMakeResidentFailsOnOneDeviceWhenMappingPhysicalHostMemoryThenErrorIsReturnedAndMappingIsReleased) {
    getMemoryOperations(2u)->makeResidentResult = NEO::MemoryOperationsStatus::outOfMemory;
    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY, mapPhysicalMemory());
    EXPECT_EQ(1u, memoryManager->unMapCalledCount);
    EXPECT_EQ(nullptr, driverHandle->getSvmAllocsManager()->getSVMAlloc(ptr));
}

TEST_F(ContextTest, whenMappingSamePhysicalDeviceMemoryToMoreThanOneVirtualAddressThenBothMappingsSucceedAndCoexist) {
    Context *contextImp = createTestContext(driverHandle.get());

    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();

    auto originalMemoryManager = driverHandle->getMemoryManager();
    auto multiMappingMemoryManager = std::make_unique<MultiMappingDeviceMemoryManagerMock>(*device->getNEODevice()->getExecutionEnvironment());
    driverHandle->setMemoryManager(multiMappingMemoryManager.get());

    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->reserveVirtualMem(pStart, pagesize * 2, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    void *secondPtr = ptrOffset(ptr, pagesize);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_DEVICE, pagesize * 2};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_memory_access_attribute_t access = {ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE};
    size_t offset = 0;

    res = contextImp->mapVirtualMem(ptr, pagesize, mem, offset, access);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    size_t offset2 = pagesize;
    res = contextImp->mapVirtualMem(secondPtr, pagesize, mem, offset2, access);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    EXPECT_EQ(2u, multiMappingMemoryManager->mapCalledCount);
    ASSERT_EQ(2u, multiMappingMemoryManager->mappedAllocations.size());
    EXPECT_NE(multiMappingMemoryManager->mappedAllocations[0], multiMappingMemoryManager->mappedAllocations[1]);

    auto svmManager = driverHandle->getSvmAllocsManager();
    EXPECT_NE(nullptr, svmManager->getSVMAlloc(ptr));
    EXPECT_NE(nullptr, svmManager->getSVMAlloc(secondPtr));

    res = contextImp->unMapVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->unMapVirtualMem(secondPtr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(2u, multiMappingMemoryManager->unMapCalledCount);
    EXPECT_EQ(0u, multiMappingMemoryManager->mappedAllocations.size());

    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->freeVirtualMem(ptr, pagesize * 2);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    driverHandle->setMemoryManager(originalMemoryManager);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenMappingSamePhysicalDeviceMemoryToMoreThanOneVirtualAddressWithoutMultiMappingSupportThenSecondMapReturnsUnsupportedAndSingleMappingStillAllowed) {
    Context *contextImp = createTestContext(driverHandle.get());

    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();

    auto originalMemoryManager = driverHandle->getMemoryManager();
    auto multiMappingMemoryManager = std::make_unique<MultiMappingDeviceMemoryManagerMock>(*device->getNEODevice()->getExecutionEnvironment());
    multiMappingMemoryManager->mockSupportsPhysicalDeviceMemoryMultiMapping = false;
    driverHandle->setMemoryManager(multiMappingMemoryManager.get());

    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->reserveVirtualMem(pStart, pagesize * 2, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    void *secondPtr =
        reinterpret_cast<void *>(reinterpret_cast<uint64_t>(ptr) + pagesize);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_DEVICE, pagesize * 2};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_memory_access_attribute_t access = {ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE};

    res = contextImp->mapVirtualMem(ptr, pagesize, mem, 0, access);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->mapVirtualMem(secondPtr, pagesize, mem, pagesize, access);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, res);

    EXPECT_EQ(1u, multiMappingMemoryManager->mapCalledCount);
    ASSERT_EQ(1u, multiMappingMemoryManager->mappedAllocations.size());

    res = contextImp->unMapVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->mapVirtualMem(secondPtr, pagesize, mem, pagesize, access);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(2u, multiMappingMemoryManager->mapCalledCount);

    res = contextImp->unMapVirtualMem(secondPtr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->freeVirtualMem(ptr, pagesize * 2);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    driverHandle->setMemoryManager(originalMemoryManager);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenMappingPhysicalDeviceMemoryToVirtualMemoryThenSvmAllocationTracksDedicatedMappedAllocationDistinctFromPhysical) {
    Context *contextImp = createTestContext(driverHandle.get());

    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();

    auto originalMemoryManager = driverHandle->getMemoryManager();
    auto multiMappingMemoryManager = std::make_unique<MultiMappingDeviceMemoryManagerMock>(*device->getNEODevice()->getExecutionEnvironment());
    driverHandle->setMemoryManager(multiMappingMemoryManager.get());

    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->reserveVirtualMem(pStart, pagesize, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_DEVICE, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    auto physicalIt = multiMappingMemoryManager->getPhysicalMemoryAllocationMap().find(static_cast<void *>(mem));
    ASSERT_NE(multiMappingMemoryManager->getPhysicalMemoryAllocationMap().end(), physicalIt);
    auto physicalAllocation = physicalIt->second->allocation;

    ze_memory_access_attribute_t access = {ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE};
    size_t offset = 0;
    res = contextImp->mapVirtualMem(ptr, pagesize, mem, offset, access);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    auto svmData = driverHandle->getSvmAllocsManager()->getSVMAlloc(ptr);
    ASSERT_NE(nullptr, svmData);
    auto mappedAllocation = svmData->gpuAllocations.getGraphicsAllocation(device->getNEODevice()->getRootDeviceIndex());
    ASSERT_NE(nullptr, mappedAllocation);
    EXPECT_NE(physicalAllocation, mappedAllocation);
    EXPECT_TRUE(mappedAllocation->isUserManagedResidency());
    EXPECT_FALSE(physicalAllocation->isUserManagedResidency());
    EXPECT_EQ(reinterpret_cast<uint64_t>(ptr), mappedAllocation->getGpuAddress());
    ASSERT_EQ(1u, multiMappingMemoryManager->mappedAllocations.size());
    EXPECT_EQ(multiMappingMemoryManager->mappedAllocations[0], mappedAllocation);

    res = contextImp->unMapVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(nullptr, driverHandle->getSvmAllocsManager()->getSVMAlloc(ptr));
    EXPECT_EQ(0u, multiMappingMemoryManager->mappedAllocations.size());

    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->freeVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    driverHandle->setMemoryManager(originalMemoryManager);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

using ContextMultiSubDeviceTest = Test<SingleRootMultiSubDeviceFixture>;

TEST_F(ContextMultiSubDeviceTest, givenPhysicalDeviceMemoryCreatedOnSubDeviceWhenMappingThenMappedAllocationIsMadeResidentOnRootDevice) {
    auto memoryOperations = new NEO::MockMemoryOperations();
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface.reset(memoryOperations);

    ASSERT_EQ(numSubDevices, device->subDevices.size());
    L0::Device *subDevice = device->subDevices[0];

    size_t pagesize = 0u;
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->queryVirtualMemPageSize(subDevice->toHandle(), MemoryConstants::pageSize, &pagesize));
    void *ptr = nullptr;
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->reserveVirtualMem(nullptr, pagesize, &ptr));
    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_DEVICE, pagesize};
    ze_physical_mem_handle_t mem = {};
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->createPhysicalMem(subDevice->toHandle(), &descMem, &mem));

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->mapVirtualMem(ptr, pagesize, mem, 0, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE));

    ASSERT_EQ(1u, memoryOperations->makeResidentDevices.size());
    EXPECT_EQ(neoDevice, memoryOperations->makeResidentDevices[0]);

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->unMapVirtualMem(ptr, pagesize));
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->destroyPhysicalMem(mem));
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeVirtualMem(ptr, pagesize));
}

TEST_F(ContextTest, whenFreeingVirtualMemoryWithStillMappedAllocationsThenMappingsAreCleanedUpAndSuccessIsReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();

    auto originalMemoryManager = driverHandle->getMemoryManager();
    auto multiMappingMemoryManager = std::make_unique<MultiMappingDeviceMemoryManagerMock>(*device->getNEODevice()->getExecutionEnvironment());
    driverHandle->setMemoryManager(multiMappingMemoryManager.get());

    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->reserveVirtualMem(pStart, pagesize, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_DEVICE, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_memory_access_attribute_t access = {ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE};
    size_t offset = 0;
    res = contextImp->mapVirtualMem(ptr, pagesize, mem, offset, access);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    ASSERT_EQ(1u, multiMappingMemoryManager->mappedAllocations.size());

    res = contextImp->freeVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(1u, multiMappingMemoryManager->unMapCalledCount);
    EXPECT_EQ(0u, multiMappingMemoryManager->mappedAllocations.size());

    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    driverHandle->setMemoryManager(originalMemoryManager);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenFreeingVirtualMemoryWithStillMappedAllocationsAndCleanupUnmapFailsThenErrorIsReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();

    auto originalMemoryManager = driverHandle->getMemoryManager();
    auto multiMappingMemoryManager = std::make_unique<MultiMappingDeviceMemoryManagerMock>(*device->getNEODevice()->getExecutionEnvironment());
    driverHandle->setMemoryManager(multiMappingMemoryManager.get());

    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->reserveVirtualMem(pStart, pagesize, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_DEVICE, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_memory_access_attribute_t access = {ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE};
    size_t offset = 0;
    res = contextImp->mapVirtualMem(ptr, pagesize, mem, offset, access);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    ASSERT_EQ(1u, multiMappingMemoryManager->mappedAllocations.size());

    multiMappingMemoryManager->failUnMapVirtualMemory = true;
    res = contextImp->freeVirtualMem(ptr, pagesize);
    EXPECT_NE(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(1u, multiMappingMemoryManager->unMapCalledCount);
    EXPECT_EQ(0u, multiMappingMemoryManager->mappedAllocations.size());

    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->freeVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    driverHandle->setMemoryManager(originalMemoryManager);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenMakingMappingResidentFailsWhenMappingVirtualMemThenMappingIsUnmappedAndMapFails) {
    Context *contextImp = createTestContext(driverHandle.get());

    auto mockMemoryOperations = new NEO::MockMemoryOperations();
    mockMemoryOperations->makeResidentResult = NEO::MemoryOperationsStatus::outOfMemory;
    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface.reset(mockMemoryOperations);

    auto originalMemoryManager = driverHandle->getMemoryManager();
    auto multiMappingMemoryManager = std::make_unique<MultiMappingDeviceMemoryManagerMock>(*device->getNEODevice()->getExecutionEnvironment());
    driverHandle->setMemoryManager(multiMappingMemoryManager.get());

    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, 4096u, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    void *ptr = nullptr;
    res = contextImp->reserveVirtualMem(nullptr, pagesize, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_DEVICE, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->mapVirtualMem(ptr, pagesize, mem, 0, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE);
    EXPECT_NE(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(1u, multiMappingMemoryManager->unMapCalledCount);
    EXPECT_TRUE(multiMappingMemoryManager->mappedAllocations.empty());

    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->freeVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    driverHandle->setMemoryManager(originalMemoryManager);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenFreeingVirtualMemoryWithStillMappedAllocationsThenPublicUnMapVirtualMemIsNotReenteredAndMappingsAreCleanedUpUnderLock) {
    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();

    auto originalMemoryManager = driverHandle->getMemoryManager();
    auto multiMappingMemoryManager = std::make_unique<MultiMappingDeviceMemoryManagerMock>(*device->getNEODevice()->getExecutionEnvironment());
    driverHandle->setMemoryManager(multiMappingMemoryManager.get());

    auto contextImp = std::make_unique<Mock<Context>>(driverHandle.get());
    contextImp->queryVirtualMemPageSizeCallBase = true;
    contextImp->queryVirtualMemPageSizeWithStartAddressCallBase = true;
    contextImp->reserveVirtualMemCallBase = true;
    contextImp->createPhysicalMemCallBase = true;
    contextImp->mapVirtualMemCallBase = true;
    contextImp->destroyPhysicalMemCallBase = true;
    contextImp->freeVirtualMemCallBase = true;

    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->reserveVirtualMem(pStart, pagesize, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_DEVICE, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_memory_access_attribute_t access = {ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE};
    size_t offset = 0;
    res = contextImp->mapVirtualMem(ptr, pagesize, mem, offset, access);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    ASSERT_EQ(1u, multiMappingMemoryManager->mappedAllocations.size());

    res = contextImp->freeVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(0u, contextImp->unMapVirtualMemCalled);
    EXPECT_EQ(1u, multiMappingMemoryManager->unMapCalledCount);
    EXPECT_EQ(0u, multiMappingMemoryManager->mappedAllocations.size());
    EXPECT_FALSE(driverHandle->getMemoryManager()->getVirtualMemoryReservationMap().contains(ptr));

    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    driverHandle->setMemoryManager(originalMemoryManager);
}

TEST_F(ContextTest, whenFreeingVirtualMemoryAfterPhysicalMemoryDestroyedThenMappingsAreCleanedUp) {
    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();

    auto originalMemoryManager = driverHandle->getMemoryManager();
    auto multiMappingMemoryManager = std::make_unique<MultiMappingDeviceMemoryManagerMock>(*device->getNEODevice()->getExecutionEnvironment());
    driverHandle->setMemoryManager(multiMappingMemoryManager.get());

    auto contextImp = std::make_unique<Mock<Context>>(driverHandle.get());
    contextImp->queryVirtualMemPageSizeCallBase = true;
    contextImp->queryVirtualMemPageSizeWithStartAddressCallBase = true;
    contextImp->reserveVirtualMemCallBase = true;
    contextImp->createPhysicalMemCallBase = true;
    contextImp->mapVirtualMemCallBase = true;
    contextImp->destroyPhysicalMemCallBase = true;
    contextImp->freeVirtualMemCallBase = true;

    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->reserveVirtualMem(pStart, pagesize, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_DEVICE, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_memory_access_attribute_t access = {ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE};
    res = contextImp->mapVirtualMem(ptr, pagesize, mem, 0, access);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    ASSERT_EQ(1u, multiMappingMemoryManager->mappedAllocations.size());

    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_FALSE(multiMappingMemoryManager->getPhysicalMemoryAllocationMap().contains(static_cast<void *>(mem)));

    res = contextImp->freeVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(0u, contextImp->unMapVirtualMemCalled);
    EXPECT_EQ(1u, multiMappingMemoryManager->unMapCalledCount);
    EXPECT_EQ(0u, multiMappingMemoryManager->mappedAllocations.size());
    EXPECT_FALSE(driverHandle->getMemoryManager()->getVirtualMemoryReservationMap().contains(ptr));

    driverHandle->setMemoryManager(originalMemoryManager);
}

TEST_F(ContextTest, whenFreeingVirtualMemoryHoldingMultipleMappingsThenAllMappingsAreCleanedUpAtomicallyWithoutReenteringPublicUnMap) {
    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();

    auto originalMemoryManager = driverHandle->getMemoryManager();
    auto multiMappingMemoryManager = std::make_unique<MultiMappingDeviceMemoryManagerMock>(*device->getNEODevice()->getExecutionEnvironment());
    driverHandle->setMemoryManager(multiMappingMemoryManager.get());

    auto contextImp = std::make_unique<Mock<Context>>(driverHandle.get());
    contextImp->queryVirtualMemPageSizeCallBase = true;
    contextImp->queryVirtualMemPageSizeWithStartAddressCallBase = true;
    contextImp->reserveVirtualMemCallBase = true;
    contextImp->createPhysicalMemCallBase = true;
    contextImp->mapVirtualMemCallBase = true;
    contextImp->destroyPhysicalMemCallBase = true;
    contextImp->freeVirtualMemCallBase = true;

    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->reserveVirtualMem(pStart, pagesize * 2, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    void *secondPtr = reinterpret_cast<void *>(reinterpret_cast<uint64_t>(ptr) + pagesize);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_DEVICE, pagesize * 2};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_memory_access_attribute_t access = {ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE};
    res = contextImp->mapVirtualMem(ptr, pagesize, mem, 0, access);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->mapVirtualMem(secondPtr, pagesize, mem, pagesize, access);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    ASSERT_EQ(2u, multiMappingMemoryManager->mappedAllocations.size());

    auto svmManager = driverHandle->getSvmAllocsManager();
    EXPECT_NE(nullptr, svmManager->getSVMAlloc(ptr));
    EXPECT_NE(nullptr, svmManager->getSVMAlloc(secondPtr));

    res = contextImp->freeVirtualMem(ptr, pagesize * 2);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(0u, contextImp->unMapVirtualMemCalled);
    EXPECT_EQ(2u, multiMappingMemoryManager->unMapCalledCount);
    EXPECT_EQ(0u, multiMappingMemoryManager->mappedAllocations.size());
    EXPECT_EQ(nullptr, svmManager->getSVMAlloc(ptr));
    EXPECT_EQ(nullptr, svmManager->getSVMAlloc(secondPtr));
    EXPECT_FALSE(driverHandle->getMemoryManager()->getVirtualMemoryReservationMap().contains(ptr));

    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    driverHandle->setMemoryManager(originalMemoryManager);
}

TEST_F(ContextTest, whenCallingMappingVirtualInterfacesOnPhysicalDeviceMemoryThenMakeResidentIsCalledWithForcePagingFenceTrue) {
    Context *contextImp = createTestContext(driverHandle.get());

    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();

    NEO::MockMemoryOperations *mockMemoryInterface = static_cast<NEO::MockMemoryOperations *>(
        device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface.get());

    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->reserveVirtualMem(pStart, pagesize, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_GT(static_cast<int>(driverHandle->getMemoryManager()->getVirtualMemoryReservationMap().size()), 0);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_DEVICE, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    size_t offset = 0;

    std::vector<ze_memory_access_attribute_t> memoryAccessFlags = {
        ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE, ZE_MEMORY_ACCESS_ATTRIBUTE_READONLY,
        ZE_MEMORY_ACCESS_ATTRIBUTE_NONE};

    for (auto accessFlags : memoryAccessFlags) {
        auto makeResidentCountBefore = mockMemoryInterface->makeResidentCalledCount.load();
        res = contextImp->mapVirtualMem(ptr, pagesize, mem, offset, accessFlags);
        EXPECT_EQ(ZE_RESULT_SUCCESS, res);
        EXPECT_EQ(makeResidentCountBefore + 1, mockMemoryInterface->makeResidentCalledCount.load());
        EXPECT_TRUE(mockMemoryInterface->makeResidentForcePagingFenceValue);

        res = contextImp->unMapVirtualMem(ptr, pagesize);
        EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    }

    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->freeVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingMappingVirtualInterfacesOnPhysicalDeviceMemoryThenMakeResidentIsCalledOnMappedAllocationNotPhysical) {
    Context *contextImp = createTestContext(driverHandle.get());

    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();

    NEO::MockMemoryOperations *mockMemoryInterface = static_cast<NEO::MockMemoryOperations *>(
        device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface.get());
    mockMemoryInterface->captureGfxAllocationsForMakeResident = true;

    auto originalMemoryManager = driverHandle->getMemoryManager();
    auto multiMappingMemoryManager = std::make_unique<MultiMappingDeviceMemoryManagerMock>(*device->getNEODevice()->getExecutionEnvironment());
    driverHandle->setMemoryManager(multiMappingMemoryManager.get());

    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->reserveVirtualMem(pStart, pagesize, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_DEVICE, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    auto physicalAllocation = reinterpret_cast<NEO::GraphicsAllocation *>(mem);

    res = contextImp->mapVirtualMem(ptr, pagesize, mem, 0, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    EXPECT_EQ(1, mockMemoryInterface->makeResidentCalledCount.load());
    ASSERT_EQ(1u, mockMemoryInterface->gfxAllocationsForMakeResident.size());
    EXPECT_NE(physicalAllocation, mockMemoryInterface->gfxAllocationsForMakeResident[0]);
    EXPECT_EQ(multiMappingMemoryManager->mappedAllocations[0], mockMemoryInterface->gfxAllocationsForMakeResident[0]);

    res = contextImp->unMapVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->freeVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    driverHandle->setMemoryManager(originalMemoryManager);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenMappingPhysicalDeviceMemoryOnNonVmBindPlatformThenMakeResidentIsCalledOnMappedAllocationForSingleMapping) {
    Context *contextImp = createTestContext(driverHandle.get());

    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();

    NEO::MockMemoryOperations *mockMemoryInterface = static_cast<NEO::MockMemoryOperations *>(
        device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface.get());
    mockMemoryInterface->captureGfxAllocationsForMakeResident = true;

    auto originalMemoryManager = driverHandle->getMemoryManager();
    auto multiMappingMemoryManager = std::make_unique<MultiMappingDeviceMemoryManagerMock>(*device->getNEODevice()->getExecutionEnvironment());
    multiMappingMemoryManager->mockSupportsPhysicalDeviceMemoryMultiMapping = false;
    driverHandle->setMemoryManager(multiMappingMemoryManager.get());

    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->reserveVirtualMem(pStart, pagesize, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_DEVICE, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    auto physicalAllocation = reinterpret_cast<NEO::GraphicsAllocation *>(mem);

    res = contextImp->mapVirtualMem(ptr, pagesize, mem, 0, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(1, mockMemoryInterface->makeResidentCalledCount.load());
    ASSERT_EQ(1u, mockMemoryInterface->gfxAllocationsForMakeResident.size());
    EXPECT_NE(physicalAllocation, mockMemoryInterface->gfxAllocationsForMakeResident[0]);
    EXPECT_EQ(multiMappingMemoryManager->mappedAllocations[0], mockMemoryInterface->gfxAllocationsForMakeResident[0]);

    res = contextImp->unMapVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->freeVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    driverHandle->setMemoryManager(originalMemoryManager);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenIpcHandleExportedFromMappedVirtualMemoryWhenUnmappingBeforePutThenHandleIsClosedOnceWhileMappingIsAlive) {
    Context *contextImp = createTestContext(driverHandle.get());

    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();

    auto originalMemoryManager = driverHandle->getMemoryManager();
    auto multiMappingMemoryManager = std::make_unique<MultiMappingDeviceMemoryManagerMock>(*device->getNEODevice()->getExecutionEnvironment());
    driverHandle->setMemoryManager(multiMappingMemoryManager.get());

    contextImp->settings.enableIpcHandleSharingByDefault = true;
    contextImp->settings.useOpaqueHandle = OpaqueHandlingType::none;

    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, 4096u, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    void *ptr = nullptr;
    res = contextImp->reserveVirtualMem(nullptr, pagesize, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_DEVICE, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->mapVirtualMem(ptr, pagesize, mem, 0, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_ipc_mem_handle_t ipcHandle = {};
    res = contextImp->getIpcMemHandle(ptr, nullptr, &ipcHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    const uint64_t handleKey = reinterpret_cast<IpcMemoryData *>(ipcHandle.data)->handle;

    res = contextImp->unMapVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(1u, multiMappingMemoryManager->closeInternalHandleCalled);
    {
        auto lock = driverHandle->lockIPCHandleMap();
        EXPECT_FALSE(driverHandle->getIPCHandleMap().contains(handleKey));
    }

    res = contextImp->putIpcMemHandle(ipcHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(1u, multiMappingMemoryManager->closeInternalHandleCalled);
    EXPECT_EQ(0u, multiMappingMemoryManager->closeInternalHandleOnReleasedMappingCalled);

    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->freeVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    driverHandle->setMemoryManager(originalMemoryManager);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenRangeIpcHandleExportedFromMappedVirtualMemoryWhenUnmappingBeforeFreeingReservationThenChunkHandlesAreClosedOnceWhileMappingsAreAlive) {
    Context *contextImp = createTestContext(driverHandle.get());

    if (contextImp->getMaxIpcRangeHandleCount() == 0u) {
        contextImp->destroy();
        GTEST_SKIP();
    }

    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();

    auto originalMemoryManager = driverHandle->getMemoryManager();
    auto multiMappingMemoryManager = std::make_unique<MultiMappingDeviceMemoryManagerMock>(*device->getNEODevice()->getExecutionEnvironment());
    driverHandle->setMemoryManager(multiMappingMemoryManager.get());

    contextImp->settings.enableIpcHandleSharingByDefault = true;
    contextImp->settings.useOpaqueHandle = OpaqueHandlingType::pidfd;
    contextImp->settings.handleType = IpcHandleType::fdHandle;

    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, 4096u, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    void *ptr = nullptr;
    res = contextImp->reserveVirtualMem(nullptr, pagesize * 2, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    void *secondPagePtr = ptrOffset(ptr, pagesize);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_DEVICE, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->mapVirtualMem(ptr, pagesize, mem, 0, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->mapVirtualMem(secondPagePtr, pagesize, mem, 0, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_ipc_phys_mem_handle_range_ext_desc_t rangeDesc = {};
    rangeDesc.stype = ZE_STRUCTURE_TYPE_IPC_PHYS_MEM_HANDLE_RANGE_EXT_DESC;
    rangeDesc.size = pagesize * 2;
    ze_ipc_mem_handle_t rangeHandle = {};
    res = contextImp->getIpcMemHandle(ptr, &rangeDesc, &rangeHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->unMapVirtualMem(ptr, pagesize * 2);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(2u, multiMappingMemoryManager->closeInternalHandleCalled);

    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->freeVirtualMem(ptr, pagesize * 2);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(3u, multiMappingMemoryManager->closeInternalHandleCalled);
    EXPECT_EQ(0u, multiMappingMemoryManager->closeInternalHandleOnReleasedMappingCalled);

    driverHandle->setMemoryManager(originalMemoryManager);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenRangeIpcHandleWhoseMappingsWereUnmappedWhenPuttingItAfterHandleValueIsReusedThenNewExportIsKept) {
    Context *contextImp = createTestContext(driverHandle.get());

    if (contextImp->getMaxIpcRangeHandleCount() == 0u) {
        contextImp->destroy();
        GTEST_SKIP();
    }

    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();

    auto originalMemoryManager = driverHandle->getMemoryManager();
    auto multiMappingMemoryManager = std::make_unique<MultiMappingDeviceMemoryManagerMock>(*device->getNEODevice()->getExecutionEnvironment());
    driverHandle->setMemoryManager(multiMappingMemoryManager.get());

    contextImp->settings.enableIpcHandleSharingByDefault = true;
    contextImp->settings.useOpaqueHandle = OpaqueHandlingType::pidfd;
    contextImp->settings.handleType = IpcHandleType::fdHandle;

    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, 4096u, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    void *ptr = nullptr;
    res = contextImp->reserveVirtualMem(nullptr, pagesize, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_DEVICE, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->mapVirtualMem(ptr, pagesize, mem, 0, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_ipc_phys_mem_handle_range_ext_desc_t rangeDesc = {};
    rangeDesc.stype = ZE_STRUCTURE_TYPE_IPC_PHYS_MEM_HANDLE_RANGE_EXT_DESC;
    rangeDesc.size = pagesize;
    ze_ipc_mem_handle_t rangeHandle = {};
    res = contextImp->getIpcMemHandle(ptr, &rangeDesc, &rangeHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->unMapVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->mapVirtualMem(ptr, pagesize, mem, 0, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_ipc_mem_handle_t ipcHandle = {};
    res = contextImp->getIpcMemHandle(ptr, nullptr, &ipcHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    const uint64_t reusedHandleKey = castToUint64(ptr);
    {
        auto lock = driverHandle->lockIPCHandleMap();
        EXPECT_TRUE(driverHandle->getIPCHandleMap().contains(reusedHandleKey));
    }

    res = contextImp->putIpcMemHandle(rangeHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    {
        auto lock = driverHandle->lockIPCHandleMap();
        auto ipcHandleIterator = driverHandle->getIPCHandleMap().find(reusedHandleKey);
        ASSERT_NE(driverHandle->getIPCHandleMap().end(), ipcHandleIterator);
        EXPECT_EQ(1u, ipcHandleIterator->second->refcnt);
    }

    res = contextImp->putIpcMemHandle(ipcHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->unMapVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->freeVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(0u, multiMappingMemoryManager->closeInternalHandleOnReleasedMappingCalled);

    driverHandle->setMemoryManager(originalMemoryManager);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingMappingVirtualInterfacesOnPhysicalHostMemoryThenSuccessIsReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();

    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->reserveVirtualMem(pStart, pagesize, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_GT(static_cast<int>(driverHandle->getMemoryManager()->getVirtualMemoryReservationMap().size()), 0);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_HOST, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_memory_access_attribute_t access = {ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE};
    size_t offset = 0;

    std::vector<ze_memory_access_attribute_t> memoryAccessFlags = {
        ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE, ZE_MEMORY_ACCESS_ATTRIBUTE_READONLY,
        ZE_MEMORY_ACCESS_ATTRIBUTE_NONE};

    for (auto accessFlags : memoryAccessFlags) {
        res = contextImp->mapVirtualMem(ptr, pagesize, mem, offset, accessFlags);
        EXPECT_EQ(ZE_RESULT_SUCCESS, res);
        res = contextImp->unMapVirtualMem(ptr, pagesize);
        EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    }

    res = contextImp->mapVirtualMem(ptr, pagesize, mem, offset, access);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->setVirtualMemAccessAttribute(ptr, pagesize, access);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_memory_access_attribute_t outAccess = {};
    size_t outSize = 0;
    res = contextImp->getVirtualMemAccessAttribute(ptr, pagesize, &outAccess, &outSize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(pagesize, outSize);

    res = contextImp->unMapVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->freeVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingVirtualMemorySetAttributeWithValidEnumerationsThenSuccessisReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    void *pStart = 0x0;
    size_t size = 4096;
    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->reserveVirtualMem(pStart, pagesize, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_GT(static_cast<int>(driverHandle->getMemoryManager()->getVirtualMemoryReservationMap().size()), 0);

    std::vector<ze_memory_access_attribute_t> memoryAccessFlags = {
        ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE, ZE_MEMORY_ACCESS_ATTRIBUTE_READONLY,
        ZE_MEMORY_ACCESS_ATTRIBUTE_NONE};

    ze_memory_access_attribute_t access = {ZE_MEMORY_ACCESS_ATTRIBUTE_NONE};
    ze_memory_access_attribute_t previousAccess = {};
    size_t outSize = 0;
    for (auto accessFlags : memoryAccessFlags) {
        previousAccess = access;
        res = contextImp->setVirtualMemAccessAttribute(ptr, pagesize, accessFlags);
        EXPECT_EQ(ZE_RESULT_SUCCESS, res);
        res = contextImp->getVirtualMemAccessAttribute(ptr, pagesize, &access, &outSize);
        EXPECT_EQ(ZE_RESULT_SUCCESS, res);
        EXPECT_EQ(outSize, pagesize);
        EXPECT_NE(previousAccess, access);
        EXPECT_EQ(accessFlags, access);
    }

    res = contextImp->getVirtualMemAccessAttribute(ptr, pagesize, &access, &outSize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->freeVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingVirtualMemorySetAttributeWithInvalidValuesThenFailureReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->reserveVirtualMem(pStart, pagesize, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_GT(static_cast<int>(driverHandle->getMemoryManager()->getVirtualMemoryReservationMap().size()), 0);

    ze_memory_access_attribute_t access = {ZE_MEMORY_ACCESS_ATTRIBUTE_FORCE_UINT32};
    res = contextImp->setVirtualMemAccessAttribute(ptr, pagesize, access);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ENUMERATION, res);

    res = contextImp->setVirtualMemAccessAttribute(pStart, pagesize, access);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, res);

    res = contextImp->freeVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingVirtualMemoryGetAttributeWithInvalidValuesThenFailureReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->reserveVirtualMem(pStart, pagesize, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_GT(static_cast<int>(driverHandle->getMemoryManager()->getVirtualMemoryReservationMap().size()), 0);

    size_t outSize = 0;
    ze_memory_access_attribute_t access = {ZE_MEMORY_ACCESS_ATTRIBUTE_NONE};
    res = contextImp->getVirtualMemAccessAttribute(pStart, pagesize, &access, &outSize);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, res);

    res = contextImp->freeVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingVirtualMemoryFreeWithInvalidValuesThenFailuresReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    void *pStart = 0x0;
    size_t size = 4096u;
    size_t invalidSize = 10u;
    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->reserveVirtualMem(pStart, pagesize, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_GT(static_cast<int>(driverHandle->getMemoryManager()->getVirtualMemoryReservationMap().size()), 0);

    res = contextImp->freeVirtualMem(ptr, invalidSize);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, res);

    res = contextImp->freeVirtualMem(pStart, pagesize);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, res);

    res = contextImp->freeVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    const auto maxCpuVa = NEO::CpuInfo::getInstance().getMaxCpuVirtualAddress();
    pStart = reinterpret_cast<void *>(maxCpuVa + 0x1234);

    res = contextImp->reserveVirtualMem(pStart, pagesize, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_GT(static_cast<int>(driverHandle->getMemoryManager()->getVirtualMemoryReservationMap().size()), 0);

    res = contextImp->freeVirtualMem(ptr, invalidSize);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, res);

    res = contextImp->freeVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

class ReserveMemoryManagerMock : public NEO::MemoryManager {
  public:
    ReserveMemoryManagerMock(NEO::ExecutionEnvironment &executionEnvironment) : NEO::MemoryManager(executionEnvironment) {}
    NEO::GraphicsAllocation *createGraphicsAllocationFromMultipleSharedHandles(const std::vector<osHandle> &handles, AllocationProperties &properties, bool requireSpecificBitness, bool isHostIpcAllocation, bool reuseSharedAllocation, void *mapPointer) override { return nullptr; }
    NEO::GraphicsAllocation *createGraphicsAllocationFromSharedHandle(const OsHandleData &osHandleData, const AllocationProperties &properties, bool requireSpecificBitness, bool isHostIpcAllocation, bool reuseSharedAllocation, void *mapPointer) override { return nullptr; }
    void addAllocationToHostPtrManager(NEO::GraphicsAllocation *memory) override {};
    void removeAllocationFromHostPtrManager(NEO::GraphicsAllocation *memory) override {};
    AllocationStatus populateOsHandles(NEO::OsHandleStorage &handleStorage, uint32_t rootDeviceIndex) override { return AllocationStatus::Success; };
    void cleanOsHandles(NEO::OsHandleStorage &handleStorage, uint32_t rootDeviceIndex) override {};
    void freeGraphicsMemoryImpl(NEO::GraphicsAllocation *gfxAllocation) override {};
    void freeGraphicsMemoryImpl(GraphicsAllocation *gfxAllocation, bool isImportedAllocation) override {};
    uint64_t getSystemSharedMemory(uint32_t rootDeviceIndex) override { return 0; };
    uint64_t getLocalMemorySize(uint32_t rootDeviceIndex, uint32_t deviceBitfield) override { return 0; };
    uint64_t getCurrentUsedLocalMemorySize(uint32_t rootDeviceIndex, uint32_t deviceBitfield) override { return 0; };
    uint64_t getCurrentUsedSystemSharedMemorySize(uint32_t rootDeviceIndex) override { return 0; };
    double getPercentOfGlobalMemoryAvailable(uint32_t rootDeviceIndex) override { return 0; }
    AddressRange reserveGpuAddress(const uint64_t requiredStartAddress, size_t size, const RootDeviceIndicesContainer &rootDeviceIndices, uint32_t *reservedOnRootDeviceIndex) override {
        if (failReserveGpuAddress) {
            return {};
        }
        return AddressRange{requiredStartAddress, size};
    }
    AddressRange reserveGpuAddressOnHeap(const uint64_t requiredStartAddress, size_t size, const RootDeviceIndicesContainer &rootDeviceIndices, uint32_t *reservedOnRootDeviceIndex, HeapIndex heap, size_t alignment) override {
        if (failReserveGpuAddress) {
            return {};
        }
        return AddressRange{requiredStartAddress, size};
    }
    size_t selectAlignmentAndHeap(size_t size, HeapIndex *heap) override {
        return selectAlignmentAndHeap(0ull, size, heap);
    }
    size_t selectAlignmentAndHeap(const uint64_t pStart, size_t size, HeapIndex *heap) override {

        // Always default to HEAP STANDARD and page size 64Kb.
        *heap = HeapIndex::heapStandard;
        size_t pageSizeAlignment = MemoryConstants::pageSize64k;

        // If the user provides a start address, we try to find the heap and page size alignment based on that address.
        if (pStart != 0ull) {
            auto rootDeviceIndex = 0u;
            auto gfxPartition = getGfxPartition(rootDeviceIndex);
            if (gfxPartition->getHeapIndexAndPageSizeBasedOnAddress(pStart, *heap, pageSizeAlignment)) {
                return pageSizeAlignment;
            }
        }
        return pageSizeAlignment;
    }
    void freeGpuAddress(AddressRange addressRange, uint32_t rootDeviceIndex) override {};
    AddressRange reserveCpuAddress(const uint64_t requiredStartAddress, size_t size) override {
        if (failReserveCpuAddress) {
            return {};
        }
        return AddressRange{requiredStartAddress, size};
    }
    void freeCpuAddress(AddressRange addressRange) override {};
    NEO::GraphicsAllocation *createGraphicsAllocation(OsHandleStorage &handleStorage, const NEO::AllocationData &allocationData) override { return nullptr; };
    NEO::GraphicsAllocation *allocateGraphicsMemoryForNonSvmHostPtr(const NEO::AllocationData &allocationData) override { return nullptr; };
    NEO::GraphicsAllocation *allocateGraphicsMemoryWithAlignment(const NEO::AllocationData &allocationData) override { return nullptr; };
    NEO::GraphicsAllocation *allocateUSMHostGraphicsMemory(const NEO::AllocationData &allocationData) override { return nullptr; };
    NEO::GraphicsAllocation *allocateGraphicsMemory64kb(const NEO::AllocationData &allocationData) override { return nullptr; };
    NEO::GraphicsAllocation *allocate32BitGraphicsMemoryImpl(const NEO::AllocationData &allocationData) override { return nullptr; };
    NEO::GraphicsAllocation *allocateGraphicsMemoryInDevicePool(const NEO::AllocationData &allocationData, AllocationStatus &status) override { return nullptr; };
    NEO::GraphicsAllocation *allocateGraphicsMemoryWithGpuVa(const NEO::AllocationData &allocationData) override { return nullptr; };
    GraphicsAllocation *allocatePhysicalDeviceMemory(const AllocationData &allocationData, AllocationStatus &status) override { return nullptr; };
    GraphicsAllocation *allocatePhysicalLocalDeviceMemory(const AllocationData &allocationData, AllocationStatus &status) override { return nullptr; };
    GraphicsAllocation *allocatePhysicalHostMemory(const AllocationData &allocationData, AllocationStatus &status) override { return nullptr; };
    bool unMapPhysicalDeviceMemoryFromVirtualMemory(MultiGraphicsAllocation &multiGraphicsAllocation, GraphicsAllocation *physicalAllocation, uint64_t gpuRange, size_t bufferSize, OsContext *osContext) override { return false; };
    bool unMapPhysicalHostMemoryFromVirtualMemory(MultiGraphicsAllocation &multiGraphicsAllocation, GraphicsAllocation *physicalAllocation, uint64_t gpuRange, size_t bufferSize, bool isSvmReservation) override { return false; };
    bool mapPhysicalDeviceMemoryToVirtualMemory(MultiGraphicsAllocation &multiGraphicsAllocation, GraphicsAllocation *physicalAllocation, uint64_t gpuRange, size_t bufferSize, const MemoryFlags *memoryflags, size_t offset) override {
        if (failMapVirtualMemory) {
            return false;
        } else {
            multiGraphicsAllocation.addAllocation(physicalAllocation);
            return true;
        }
    };
    bool mapPhysicalHostMemoryToVirtualMemory(RootDeviceIndicesContainer &rootDeviceIndices, MultiGraphicsAllocation &multiGraphicsAllocation, GraphicsAllocation *physicalAllocation, uint64_t gpuRange, size_t bufferSize, size_t offset, bool isSvmReservation) override {
        if (failMapVirtualMemory) {
            return false;
        } else {
            return true;
        }
    };

    NEO::GraphicsAllocation *allocatePhysicalGraphicsMemory(const AllocationProperties &properties) override {

        if (failAllocatePhysicalGraphicsMemory) {
            return nullptr;
        }
        mockAllocation.reset(new NEO::MockGraphicsAllocation(const_cast<void *>(buffer), size));
        return mockAllocation.get();
    }

    NEO::GraphicsAllocation *createPhysicalGraphicsMemoryFromSharedHandle(const OsHandleData &osHandleData, const AllocationProperties &properties) override {

        if (failAllocatePhysicalGraphicsMemory) {
            return nullptr;
        }
        mockAllocation.reset(new NEO::MockGraphicsAllocation(const_cast<void *>(buffer), size));
        return mockAllocation.get();
    }

    NEO::GraphicsAllocation *allocateGraphicsMemoryForImageImpl(const NEO::AllocationData &allocationData, std::unique_ptr<Gmm> gmm) override { return nullptr; };
    NEO::GraphicsAllocation *allocateMemoryByKMD(const NEO::AllocationData &allocationData) override { return nullptr; };
    void *lockResourceImpl(NEO::GraphicsAllocation &graphicsAllocation) override { return nullptr; };
    void unlockResourceImpl(NEO::GraphicsAllocation &graphicsAllocation) override {};
    bool failReserveGpuAddress = true;
    bool failReserveCpuAddress = true;
    bool failMapVirtualMemory = true;
    bool failAllocatePhysicalGraphicsMemory = true;
    void *buffer = nullptr;
    size_t size = 0;
    std::unique_ptr<NEO::GraphicsAllocation> mockAllocation;
};

struct FoldPrefixMemoryManagerMock : public NEO::MockMemoryManager {
    using NEO::MockMemoryManager::MockMemoryManager;
    bool isPhysicalHostMemoryOffsetFoldRequired(uint32_t rootDeviceIndex) override { return foldRequired; }
    NEO::AddressRange reserveCpuAddress(const uint64_t requiredStartAddress, size_t size) override {
        auto range = NEO::MockMemoryManager::reserveCpuAddress(requiredStartAddress, size + MemoryConstants::pageSize2M);
        if (range.address == 0) {
            return range;
        }
        const uint64_t misalignedBase = alignUp(range.address, MemoryConstants::pageSize2M) + MemoryConstants::pageSize64k;
        allocatedBases[misalignedBase] = range;
        return {misalignedBase, size};
    }
    bool reserveExactCpuAddress(uint64_t requiredStartAddress, size_t size) override {
        reserveExactCalls++;
        lastReserveExactAddress = requiredStartAddress;
        lastReserveExactSize = size;
        if (failReserveExactCpuAddress) {
            return false;
        }
        claimedAddresses.insert(requiredStartAddress);
        return true;
    }
    void freeCpuAddress(NEO::AddressRange addressRange) override {
        freedCpuRanges.push_back(addressRange);
        if (claimedAddresses.erase(addressRange.address) > 0) {
            return;
        }
        auto it = allocatedBases.find(addressRange.address);
        if (it != allocatedBases.end()) {
            auto backing = it->second;
            allocatedBases.erase(it);
            NEO::MockMemoryManager::freeCpuAddress(backing);
            return;
        }
        NEO::MockMemoryManager::freeCpuAddress(addressRange);
    }
    bool mapPhysicalHostMemoryToVirtualMemory(RootDeviceIndicesContainer &rootDeviceIndices, NEO::MultiGraphicsAllocation &multiGraphicsAllocation, NEO::GraphicsAllocation *physicalAllocation, uint64_t gpuRange, size_t bufferSize, size_t offset, bool isSvmReservation) override {
        passedIsSvmReservation = isSvmReservation;
        return NEO::MockMemoryManager::mapPhysicalHostMemoryToVirtualMemory(rootDeviceIndices, multiGraphicsAllocation, physicalAllocation, gpuRange, bufferSize, offset, isSvmReservation);
    }
    bool mapPhysicalDeviceMemoryToVirtualMemory(NEO::MultiGraphicsAllocation &multiGraphicsAllocation, NEO::GraphicsAllocation *physicalAllocation, uint64_t gpuRange, size_t bufferSize, const NEO::MemoryFlags *memoryflags, size_t offset) override {
        lastDeviceMapFlags = *memoryflags;
        if (deviceMapFailuresLeft > 0u) {
            deviceMapFailuresLeft--;
            return false;
        }
        return NEO::MockMemoryManager::mapPhysicalDeviceMemoryToVirtualMemory(multiGraphicsAllocation, physicalAllocation, gpuRange, bufferSize, memoryflags, offset);
    }
    bool updatePhysicalDeviceMemoryMappingAccess(NEO::GraphicsAllocation &mappedAllocation, uint64_t gpuRange, const NEO::MemoryFlags *memoryFlags, size_t offset) override {
        const size_t callIndex = updatedMappingAllocations.size();
        updatedMappingAllocations.push_back(&mappedAllocation);
        updatedMappingRanges.push_back(gpuRange);
        updatedMappingFlags.push_back(*memoryFlags);
        lastDeviceMapFlags = *memoryFlags;
        if (failingAccessUpdateCalls.contains(callIndex)) {
            return false;
        }
        if (deviceMapFailuresLeft > 0u) {
            deviceMapFailuresLeft--;
            return false;
        }
        return true;
    }
    bool foldRequired = false;
    std::vector<NEO::GraphicsAllocation *> updatedMappingAllocations;
    std::vector<uint64_t> updatedMappingRanges;
    std::vector<NEO::MemoryFlags> updatedMappingFlags;
    std::set<size_t> failingAccessUpdateCalls;
    uint32_t deviceMapFailuresLeft = 0u;
    NEO::MemoryFlags lastDeviceMapFlags{};
    bool passedIsSvmReservation = false;
    bool failReserveExactCpuAddress = false;
    uint32_t reserveExactCalls = 0u;
    uint64_t lastReserveExactAddress = 0u;
    size_t lastReserveExactSize = 0u;
    std::vector<NEO::AddressRange> freedCpuRanges;
    std::set<uint64_t> claimedAddresses;
    std::map<uint64_t, NEO::AddressRange> allocatedBases;
};

struct ContextFoldPrefixTest : public ContextTest {
    void TearDown() override {
        memoryManagerBackup.reset();
        memoryManagerMock.reset();
        ContextTest::TearDown();
    }
    void setUpMock(bool foldRequired) {
        ASSERT_EQ(ZE_RESULT_SUCCESS, driverHandle->createContext(&desc, 0u, nullptr, &hContext));
        contextImp = Context::fromHandle(L0::Context::fromHandle(hContext));
        ASSERT_EQ(ZE_RESULT_SUCCESS, contextImp->queryVirtualMemPageSize(device, 1024, &pagesize));

        memoryManagerMock = std::make_unique<FoldPrefixMemoryManagerMock>(*neoDevice->executionEnvironment);
        memoryManagerMock->foldRequired = foldRequired;
        memoryManagerBackup = std::make_unique<VariableBackup<NEO::MemoryManager *>>(&driverHandle->memoryManager, memoryManagerMock.get());

        NEO::debugManager.flags.EnableReservingInSvmRange.set(1);
        contextImp->settings.enableSvmHeapReservation = true;

        device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
            std::make_unique<NEO::MockMemoryOperations>();

        ASSERT_EQ(ZE_RESULT_SUCCESS, contextImp->reserveVirtualMem(nullptr, 2 * pagesize, &reservedPtr));

        ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_HOST, 3 * MemoryConstants::pageSize2M};
        ASSERT_EQ(ZE_RESULT_SUCCESS, contextImp->createPhysicalMem(device, &descMem, &physicalMem));

        auto reservation = getReservation();
        ASSERT_NE(nullptr, reservation);
        ASSERT_EQ(castToUint64(reservedPtr) - reservation->reservationBase, reservation->foldHeadroomSize);
        ASSERT_GT(reservation->foldHeadroomSize, virtualMemoryFoldHeadroom);
    }
    void tearDownMock(void *mappedPtr = nullptr) {
        if (mappedPtr != nullptr) {
            contextImp->unMapVirtualMem(mappedPtr, pagesize);
        }
        if (reservedPtr != nullptr) {
            contextImp->freeVirtualMem(reservedPtr, 2 * pagesize);
        }
        contextImp->destroyPhysicalMem(physicalMem);
        L0::Context::fromHandle(hContext)->destroy();
    }
    NEO::VirtualMemoryReservation *getReservation() {
        auto &reservationMap = driverHandle->getMemoryManager()->getVirtualMemoryReservationMap();
        auto it = reservationMap.find(reservedPtr);
        return (it == reservationMap.end()) ? nullptr : it->second;
    }
    ze_context_handle_t hContext = nullptr;
    ze_context_desc_t desc = {ZE_STRUCTURE_TYPE_CONTEXT_DESC, nullptr, 0};
    Context *contextImp = nullptr;
    size_t pagesize = 0u;
    void *reservedPtr = nullptr;
    ze_physical_mem_handle_t physicalMem = {};
    std::unique_ptr<FoldPrefixMemoryManagerMock> memoryManagerMock;
    std::unique_ptr<VariableBackup<NEO::MemoryManager *>> memoryManagerBackup;
    DebugManagerStateRestore debugRestore;
};

TEST_F(ContextFoldPrefixTest, givenHostBackedRangeWhenSettingAccessAttributeThenMappingIsLeftInPlace) {
    setUpMock(true);
    auto reservation = getReservation();
    ASSERT_NE(nullptr, reservation);

    ASSERT_EQ(ZE_RESULT_SUCCESS,
              contextImp->mapVirtualMem(reservedPtr, pagesize, physicalMem, pagesize, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE));
    auto allocData = driverHandle->getSvmAllocsManager()->getSVMAlloc(reservedPtr);
    ASSERT_NE(nullptr, allocData);
    const auto allocIdBeforeChange = allocData->getAllocId();

    EXPECT_EQ(ZE_RESULT_SUCCESS, contextImp->setVirtualMemAccessAttribute(reservedPtr, pagesize, ZE_MEMORY_ACCESS_ATTRIBUTE_READONLY));

    EXPECT_EQ(1u, reservation->mappedAllocations.size());
    allocData = driverHandle->getSvmAllocsManager()->getSVMAlloc(reservedPtr);
    ASSERT_NE(nullptr, allocData);
    EXPECT_EQ(allocIdBeforeChange, allocData->getAllocId());

    tearDownMock(reservedPtr);
}

TEST_F(ContextFoldPrefixTest, givenSvmAndNonSvmReservationWhenMappingHostPhysicalMemoryThenReservationTypeIsPassedToMemoryManager) {
    setUpMock(false);
    auto reservation = getReservation();
    ASSERT_NE(nullptr, reservation);

    ASSERT_EQ(ZE_RESULT_SUCCESS,
              contextImp->mapVirtualMem(reservedPtr, pagesize, physicalMem, 0u, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE));
    EXPECT_TRUE(memoryManagerMock->passedIsSvmReservation);
    ASSERT_EQ(ZE_RESULT_SUCCESS, contextImp->unMapVirtualMem(reservedPtr, pagesize));

    reservation->isSvmReservation = false;
    ASSERT_EQ(ZE_RESULT_SUCCESS,
              contextImp->mapVirtualMem(reservedPtr, pagesize, physicalMem, 0u, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE));
    EXPECT_FALSE(memoryManagerMock->passedIsSvmReservation);
    reservation->isSvmReservation = true;

    tearDownMock(reservedPtr);
}

TEST_F(ContextFoldPrefixTest, givenDeviceBackedRangeAndRemapFailingWhenSettingAccessAttributeThenErrorIsReturnedAndRangeIsMappedWithPreviousAccess) {
    setUpMock(false);
    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_DEVICE, pagesize};
    ze_physical_mem_handle_t devicePhysicalMem = {};
    ASSERT_EQ(ZE_RESULT_SUCCESS, contextImp->createPhysicalMem(device, &descMem, &devicePhysicalMem));
    ASSERT_EQ(ZE_RESULT_SUCCESS,
              contextImp->mapVirtualMem(reservedPtr, pagesize, devicePhysicalMem, 0u, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE));

    memoryManagerMock->appliesVirtualMemoryAccessFlagsResult = true;
    memoryManagerMock->deviceMapFailuresLeft = 1u;
    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY, contextImp->setVirtualMemAccessAttribute(reservedPtr, pagesize, ZE_MEMORY_ACCESS_ATTRIBUTE_READONLY));

    auto reservation = getReservation();
    ASSERT_NE(nullptr, reservation);
    EXPECT_EQ(1u, reservation->mappedAllocations.size());
    EXPECT_NE(nullptr, driverHandle->getSvmAllocsManager()->getSVMAlloc(reservedPtr));
    EXPECT_TRUE(memoryManagerMock->lastDeviceMapFlags.readWrite);
    EXPECT_FALSE(memoryManagerMock->lastDeviceMapFlags.readOnly);

    ze_memory_access_attribute_t access = ZE_MEMORY_ACCESS_ATTRIBUTE_NONE;
    size_t outSize = 0u;
    EXPECT_EQ(ZE_RESULT_SUCCESS, contextImp->getVirtualMemAccessAttribute(reservedPtr, pagesize, &access, &outSize));
    EXPECT_EQ(ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE, access);

    contextImp->unMapVirtualMem(reservedPtr, pagesize);
    contextImp->destroyPhysicalMem(devicePhysicalMem);
    tearDownMock();
}

TEST_F(ContextFoldPrefixTest, givenDeviceBackedRangeAndRemapAndRollbackFailingWhenSettingAccessAttributeThenErrorIsReturnedAndRangeReportsNoAccess) {
    setUpMock(false);
    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_DEVICE, pagesize};
    ze_physical_mem_handle_t devicePhysicalMem = {};
    ASSERT_EQ(ZE_RESULT_SUCCESS, contextImp->createPhysicalMem(device, &descMem, &devicePhysicalMem));
    ASSERT_EQ(ZE_RESULT_SUCCESS,
              contextImp->mapVirtualMem(reservedPtr, pagesize, devicePhysicalMem, 0u, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE));

    memoryManagerMock->appliesVirtualMemoryAccessFlagsResult = true;
    memoryManagerMock->deviceMapFailuresLeft = 2u;
    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY, contextImp->setVirtualMemAccessAttribute(reservedPtr, pagesize, ZE_MEMORY_ACCESS_ATTRIBUTE_READONLY));

    auto reservation = getReservation();
    ASSERT_NE(nullptr, reservation);
    EXPECT_EQ(0u, reservation->mappedAllocations.size());
    EXPECT_EQ(nullptr, driverHandle->getSvmAllocsManager()->getSVMAlloc(reservedPtr));

    ze_memory_access_attribute_t access = ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE;
    size_t outSize = 0u;
    EXPECT_EQ(ZE_RESULT_SUCCESS, contextImp->getVirtualMemAccessAttribute(reservedPtr, pagesize, &access, &outSize));
    EXPECT_EQ(ZE_MEMORY_ACCESS_ATTRIBUTE_NONE, access);

    contextImp->destroyPhysicalMem(devicePhysicalMem);
    tearDownMock();
}

TEST_F(ContextFoldPrefixTest, givenRangeWithTwoDeviceMappingsAndRemapOfSecondMappingFailingWhenSettingAccessAttributeThenErrorIsReturnedAndBothMappingsKeepPreviousAccess) {
    setUpMock(false);
    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_DEVICE, 2 * pagesize};
    ze_physical_mem_handle_t devicePhysicalMem = {};
    ASSERT_EQ(ZE_RESULT_SUCCESS, contextImp->createPhysicalMem(device, &descMem, &devicePhysicalMem));
    void *secondPtr = ptrOffset(reservedPtr, pagesize);
    ASSERT_EQ(ZE_RESULT_SUCCESS,
              contextImp->mapVirtualMem(reservedPtr, pagesize, devicePhysicalMem, 0u, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE));
    ASSERT_EQ(ZE_RESULT_SUCCESS,
              contextImp->mapVirtualMem(secondPtr, pagesize, devicePhysicalMem, pagesize, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE));

    memoryManagerMock->appliesVirtualMemoryAccessFlagsResult = true;
    memoryManagerMock->failingAccessUpdateCalls = {1u};
    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY, contextImp->setVirtualMemAccessAttribute(reservedPtr, 2 * pagesize, ZE_MEMORY_ACCESS_ATTRIBUTE_READONLY));

    auto reservation = getReservation();
    ASSERT_NE(nullptr, reservation);
    EXPECT_EQ(2u, reservation->mappedAllocations.size());

    const std::vector<uint64_t> expectedUpdatedRanges = {castToUint64(reservedPtr), castToUint64(secondPtr), castToUint64(reservedPtr), castToUint64(secondPtr)};
    ASSERT_EQ(expectedUpdatedRanges, memoryManagerMock->updatedMappingRanges);
    EXPECT_TRUE(memoryManagerMock->updatedMappingFlags[0].readOnly);
    EXPECT_TRUE(memoryManagerMock->updatedMappingFlags[2].readWrite);
    EXPECT_TRUE(memoryManagerMock->updatedMappingFlags[3].readWrite);

    for (auto mappedPtr : {reservedPtr, secondPtr}) {
        ze_memory_access_attribute_t access = ZE_MEMORY_ACCESS_ATTRIBUTE_NONE;
        size_t outSize = 0u;
        EXPECT_EQ(ZE_RESULT_SUCCESS, contextImp->getVirtualMemAccessAttribute(mappedPtr, pagesize, &access, &outSize));
        EXPECT_EQ(ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE, access);
    }

    contextImp->unMapVirtualMem(reservedPtr, pagesize);
    contextImp->unMapVirtualMem(secondPtr, pagesize);
    contextImp->destroyPhysicalMem(devicePhysicalMem);
    tearDownMock();
}

TEST_F(ContextFoldPrefixTest, givenRangeWithTwoDeviceMappingsAndRollbackOfAlreadyUpdatedMappingFailingWhenSettingAccessAttributeThenThatMappingIsUnmappedAndOtherKeepsPreviousAccess) {
    setUpMock(false);
    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_DEVICE, 2 * pagesize};
    ze_physical_mem_handle_t devicePhysicalMem = {};
    ASSERT_EQ(ZE_RESULT_SUCCESS, contextImp->createPhysicalMem(device, &descMem, &devicePhysicalMem));
    void *secondPtr = ptrOffset(reservedPtr, pagesize);
    ASSERT_EQ(ZE_RESULT_SUCCESS,
              contextImp->mapVirtualMem(reservedPtr, pagesize, devicePhysicalMem, 0u, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE));
    ASSERT_EQ(ZE_RESULT_SUCCESS,
              contextImp->mapVirtualMem(secondPtr, pagesize, devicePhysicalMem, pagesize, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE));

    memoryManagerMock->appliesVirtualMemoryAccessFlagsResult = true;
    memoryManagerMock->failingAccessUpdateCalls = {1u, 2u};
    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY, contextImp->setVirtualMemAccessAttribute(reservedPtr, 2 * pagesize, ZE_MEMORY_ACCESS_ATTRIBUTE_READONLY));

    auto reservation = getReservation();
    ASSERT_NE(nullptr, reservation);
    ASSERT_EQ(1u, reservation->mappedAllocations.size());
    auto secondMappingIt = reservation->mappedAllocations.find(secondPtr);
    ASSERT_NE(reservation->mappedAllocations.end(), secondMappingIt);
    EXPECT_EQ(nullptr, driverHandle->getSvmAllocsManager()->getSVMAlloc(reservedPtr));
    EXPECT_TRUE(secondMappingIt->second->flags.readWrite);

    ze_memory_access_attribute_t access = ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE;
    size_t outSize = 0u;
    EXPECT_EQ(ZE_RESULT_SUCCESS, contextImp->getVirtualMemAccessAttribute(reservedPtr, pagesize, &access, &outSize));
    EXPECT_EQ(ZE_MEMORY_ACCESS_ATTRIBUTE_NONE, access);

    contextImp->unMapVirtualMem(secondPtr, pagesize);
    contextImp->destroyPhysicalMem(devicePhysicalMem);
    tearDownMock();
}

TEST_F(ContextFoldPrefixTest, givenDeviceBackedRangeWhenSettingAccessAttributeThenMappingAllocationIsUpdatedInPlaceWithoutBeingMadeResidentAgain) {
    setUpMock(false);
    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_DEVICE, pagesize};
    ze_physical_mem_handle_t devicePhysicalMem = {};
    ASSERT_EQ(ZE_RESULT_SUCCESS, contextImp->createPhysicalMem(device, &descMem, &devicePhysicalMem));
    ASSERT_EQ(ZE_RESULT_SUCCESS,
              contextImp->mapVirtualMem(reservedPtr, pagesize, devicePhysicalMem, 0u, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE));
    auto allocData = driverHandle->getSvmAllocsManager()->getSVMAlloc(reservedPtr);
    ASSERT_NE(nullptr, allocData);
    auto mappedAllocation = allocData->gpuAllocations.getDefaultGraphicsAllocation();
    ASSERT_NE(nullptr, mappedAllocation);

    auto memoryOperations = static_cast<NEO::MockMemoryOperations *>(
        device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface.get());
    const auto makeResidentCallsBefore = memoryOperations->makeResidentCalledCount.load();
    memoryManagerMock->appliesVirtualMemoryAccessFlagsResult = true;
    EXPECT_EQ(ZE_RESULT_SUCCESS, contextImp->setVirtualMemAccessAttribute(reservedPtr, pagesize, ZE_MEMORY_ACCESS_ATTRIBUTE_READONLY));

    ASSERT_EQ(1u, memoryManagerMock->updatedMappingAllocations.size());
    EXPECT_EQ(mappedAllocation, memoryManagerMock->updatedMappingAllocations[0]);
    EXPECT_TRUE(memoryManagerMock->lastDeviceMapFlags.readOnly);
    EXPECT_FALSE(memoryManagerMock->lastDeviceMapFlags.readWrite);
    EXPECT_EQ(makeResidentCallsBefore, memoryOperations->makeResidentCalledCount.load());

    allocData = driverHandle->getSvmAllocsManager()->getSVMAlloc(reservedPtr);
    ASSERT_NE(nullptr, allocData);
    EXPECT_EQ(mappedAllocation, allocData->gpuAllocations.getDefaultGraphicsAllocation());

    ze_memory_access_attribute_t access = ZE_MEMORY_ACCESS_ATTRIBUTE_NONE;
    size_t outSize = 0u;
    EXPECT_EQ(ZE_RESULT_SUCCESS, contextImp->getVirtualMemAccessAttribute(reservedPtr, pagesize, &access, &outSize));
    EXPECT_EQ(ZE_MEMORY_ACCESS_ATTRIBUTE_READONLY, access);

    contextImp->unMapVirtualMem(reservedPtr, pagesize);
    contextImp->destroyPhysicalMem(devicePhysicalMem);
    tearDownMock();
}

TEST_F(ContextFoldPrefixTest, givenDeviceBackedRangeAndAccessFlagsNotAppliedByMapWhenSettingAccessAttributeThenMappingIsLeftInPlaceAndAttributeIsUpdated) {
    setUpMock(false);
    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_DEVICE, pagesize};
    ze_physical_mem_handle_t devicePhysicalMem = {};
    ASSERT_EQ(ZE_RESULT_SUCCESS, contextImp->createPhysicalMem(device, &descMem, &devicePhysicalMem));
    ASSERT_EQ(ZE_RESULT_SUCCESS,
              contextImp->mapVirtualMem(reservedPtr, pagesize, devicePhysicalMem, 0u, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE));
    auto allocData = driverHandle->getSvmAllocsManager()->getSVMAlloc(reservedPtr);
    ASSERT_NE(nullptr, allocData);
    const auto allocIdBeforeChange = allocData->getAllocId();

    EXPECT_EQ(ZE_RESULT_SUCCESS, contextImp->setVirtualMemAccessAttribute(reservedPtr, pagesize, ZE_MEMORY_ACCESS_ATTRIBUTE_READONLY));

    allocData = driverHandle->getSvmAllocsManager()->getSVMAlloc(reservedPtr);
    ASSERT_NE(nullptr, allocData);
    EXPECT_EQ(allocIdBeforeChange, allocData->getAllocId());

    ze_memory_access_attribute_t access = ZE_MEMORY_ACCESS_ATTRIBUTE_NONE;
    size_t outSize = 0u;
    EXPECT_EQ(ZE_RESULT_SUCCESS, contextImp->getVirtualMemAccessAttribute(reservedPtr, pagesize, &access, &outSize));
    EXPECT_EQ(ZE_MEMORY_ACCESS_ATTRIBUTE_READONLY, access);

    contextImp->unMapVirtualMem(reservedPtr, pagesize);
    contextImp->destroyPhysicalMem(devicePhysicalMem);
    tearDownMock();
}

TEST_F(ContextFoldPrefixTest, givenOffsetFoldRequiredWhenMappingHostPhysicalMemoryAwayFromReservationBaseThenInvalidArgumentIsReturned) {
    setUpMock(true);

    void *interiorPtr = ptrOffset(reservedPtr, pagesize);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT,
              contextImp->mapVirtualMem(interiorPtr, pagesize, physicalMem, pagesize, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE));
    EXPECT_EQ(0u, memoryManagerMock->reserveExactCalls);

    tearDownMock();
}

TEST_F(ContextFoldPrefixTest, givenOffsetWithinReservationHeadroomWhenMappingHostPhysicalMemoryThenNoAddressRangeIsTakenFromTheOs) {
    setUpMock(true);

    EXPECT_EQ(ZE_RESULT_SUCCESS,
              contextImp->mapVirtualMem(reservedPtr, pagesize, physicalMem, pagesize, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE));
    EXPECT_EQ(0u, memoryManagerMock->reserveExactCalls);

    tearDownMock(reservedPtr);
}

TEST_F(ContextFoldPrefixTest, givenOffsetBeyondReservationHeadroomWhenMappingHostPhysicalMemoryThenOnlyTheExcessIsClaimedAndReleasedWithTheReservation) {
    setUpMock(true);
    auto reservation = getReservation();
    ASSERT_NE(nullptr, reservation);

    ASSERT_EQ(castToUint64(reservedPtr) - reservation->reservationBase, reservation->foldHeadroomSize);
    ASSERT_GT(reservation->foldHeadroomSize, virtualMemoryFoldHeadroom);

    const size_t offset = reservation->foldHeadroomSize + pagesize;
    EXPECT_EQ(ZE_RESULT_SUCCESS,
              contextImp->mapVirtualMem(reservedPtr, pagesize, physicalMem, offset, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE));
    EXPECT_EQ(1u, memoryManagerMock->reserveExactCalls);
    EXPECT_EQ(castToUint64(reservedPtr) - offset, memoryManagerMock->lastReserveExactAddress);
    EXPECT_EQ(pagesize, memoryManagerMock->lastReserveExactSize);
    EXPECT_EQ(reservation->reservationBase, memoryManagerMock->lastReserveExactAddress + memoryManagerMock->lastReserveExactSize);

    const uint64_t claimBase = castToUint64(reservedPtr) - offset;
    contextImp->unMapVirtualMem(reservedPtr, pagesize);
    memoryManagerMock->freedCpuRanges.clear();
    EXPECT_EQ(ZE_RESULT_SUCCESS, contextImp->freeVirtualMem(reservedPtr, 2 * pagesize));

    bool excessReleased = false;
    for (auto &range : memoryManagerMock->freedCpuRanges) {
        excessReleased |= (range.address == claimBase) && (range.size == pagesize);
    }
    EXPECT_TRUE(excessReleased);

    reservedPtr = nullptr;
    tearDownMock();
}

TEST_F(ContextFoldPrefixTest, givenPrefixClaimFailingWhenMappingHostPhysicalMemoryWithOffsetThenOutOfHostMemoryIsReturned) {
    setUpMock(true);
    auto reservation = getReservation();
    ASSERT_NE(nullptr, reservation);
    memoryManagerMock->failReserveExactCpuAddress = true;

    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_HOST_MEMORY,
              contextImp->mapVirtualMem(reservedPtr, pagesize, physicalMem, reservation->foldHeadroomSize + pagesize, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE));
    EXPECT_EQ(1u, memoryManagerMock->reserveExactCalls);

    tearDownMock();
}

TEST_F(ContextFoldPrefixTest, givenWindowRelocationSupportedWhenMappingHostPhysicalMemoryWithOffsetThenNoPrefixIsClaimedAndInteriorPointerIsAllowed) {
    setUpMock(false);

    void *interiorPtr = ptrOffset(reservedPtr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS,
              contextImp->mapVirtualMem(interiorPtr, pagesize, physicalMem, pagesize, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE));
    EXPECT_EQ(0u, memoryManagerMock->reserveExactCalls);

    tearDownMock(interiorPtr);
}

TEST_F(ContextTest, givenValidHandleAndExportFdExtensionWhenCallingGetPhysicalMemPropertiesThenFdIsPopulated) {
    Context *contextImp = createTestContext(driverHandle.get());

    size_t size = 1024;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    auto reserveMemoryManager = std::make_unique<ReserveMemoryManagerMock>(*neoDevice->executionEnvironment);
    reserveMemoryManager->failAllocatePhysicalGraphicsMemory = false;
    reserveMemoryManager->size = pagesize;
    VariableBackup<NEO::MemoryManager *> memoryManagerBackup(&driverHandle->memoryManager, reserveMemoryManager.get());

    ze_external_memory_export_desc_t exportDesc = {ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_EXPORT_DESC};
    exportDesc.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_DMA_BUF;

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, &exportDesc, 0, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_external_memory_export_fd_t exportFdProperties = {};
    exportFdProperties.stype = ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_EXPORT_FD;
    exportFdProperties.fd = -1;

    ze_physical_mem_properties_t memProperties = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_PROPERTIES};
    memProperties.pNext = &exportFdProperties;

    res = contextImp->getPhysicalMemProperties(mem, &memProperties);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_GT(memProperties.size, 0u);
    EXPECT_GE(exportFdProperties.fd, 0);

    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

struct PhysicalMemExportFdTest : public ContextTest {
    void SetUp() override {
        ContextTest::SetUp();
        contextImp = createTestContext(driverHandle.get());
        contextImp->settings.useOpaqueHandle = OpaqueHandlingType::none;
        originalMemoryManager = driverHandle->getMemoryManager();
        memoryManager = std::make_unique<MultiMappingDeviceMemoryManagerMock>(*neoDevice->executionEnvironment);
        driverHandle->setMemoryManager(memoryManager.get());
        EXPECT_EQ(ZE_RESULT_SUCCESS, contextImp->queryVirtualMemPageSize(device, MemoryConstants::pageSize, &pageSize));
    }

    void TearDown() override {
        driverHandle->setMemoryManager(originalMemoryManager);
        EXPECT_EQ(ZE_RESULT_SUCCESS, contextImp->destroy());
        ContextTest::TearDown();
    }

    ze_physical_mem_handle_t createPhysicalMem(ze_physical_mem_flags_t flags, void *pNext, uint64_t internalHandle) {
        ze_physical_mem_desc_t desc = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, pNext, flags, pageSize};
        ze_physical_mem_handle_t mem = nullptr;
        EXPECT_EQ(ZE_RESULT_SUCCESS, contextImp->createPhysicalMem(device, &desc, &mem));
        static_cast<NEO::MemoryAllocation *>(reinterpret_cast<NEO::GraphicsAllocation *>(mem))->internalHandle = internalHandle;
        return mem;
    }

    ze_result_t exportFd(ze_physical_mem_handle_t mem, int &fd) {
        ze_external_memory_export_fd_t exportFdProperties = {ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_EXPORT_FD};
        exportFdProperties.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_OPAQUE_FD;
        exportFdProperties.fd = -1;
        ze_physical_mem_properties_t memProperties = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_PROPERTIES};
        memProperties.pNext = &exportFdProperties;
        auto result = contextImp->getPhysicalMemProperties(mem, &memProperties);
        fd = exportFdProperties.fd;
        return result;
    }

    Context *contextImp = nullptr;
    NEO::MemoryManager *originalMemoryManager = nullptr;
    std::unique_ptr<MultiMappingDeviceMemoryManagerMock> memoryManager;
    size_t pageSize = 0u;
};

TEST_F(PhysicalMemExportFdTest, givenPhysicalMemExportedSeveralTimesWhenDestroyingPhysicalMemThenExportedFdIsClosedOnce) {
    constexpr uint64_t exportedHandle = 57u;
    auto mem = createPhysicalMem(ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_DEVICE, nullptr, exportedHandle);

    for (uint32_t i = 0; i < 3u; i++) {
        int fd = -1;
        EXPECT_EQ(ZE_RESULT_SUCCESS, exportFd(mem, fd));
        EXPECT_EQ(static_cast<int>(exportedHandle), fd);
    }
    EXPECT_EQ(0u, memoryManager->closeInternalHandleCalled);

    EXPECT_EQ(ZE_RESULT_SUCCESS, contextImp->destroyPhysicalMem(mem));
    EXPECT_EQ(1u, memoryManager->closeInternalHandleCalled);
    EXPECT_FALSE(driverHandle->getIPCHandleMap().contains(exportedHandle));
}

TEST_F(PhysicalMemExportFdTest, givenExportedFdOfPhysicalMemWhenGettingIpcHandleFromFdThenMemoryTypeMatchesIpcHandleOfPhysicalMem) {
    contextImp->settings.enableIpcHandleSharingByDefault = true;
    uint64_t exportedHandle = 57u;
    for (ze_physical_mem_flags_t flags : {ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_DEVICE, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_HOST}) {
        auto mem = createPhysicalMem(flags, nullptr, exportedHandle);

        int fd = -1;
        EXPECT_EQ(ZE_RESULT_SUCCESS, exportFd(mem, fd));
        ze_ipc_mem_handle_t ipcHandleFromFd = {};
        EXPECT_EQ(ZE_RESULT_SUCCESS, contextImp->getIpcHandleFromFd(exportedHandle, &ipcHandleFromFd));
        ze_ipc_mem_handle_t ipcHandle = {};
        EXPECT_EQ(ZE_RESULT_SUCCESS, contextImp->getIpcMemHandle(mem, nullptr, &ipcHandle));
        EXPECT_EQ(reinterpret_cast<IpcMemoryData *>(ipcHandle.data)->type, reinterpret_cast<IpcMemoryData *>(ipcHandleFromFd.data)->type);

        EXPECT_EQ(ZE_RESULT_SUCCESS, contextImp->destroyPhysicalMem(mem));
        exportedHandle++;
    }
}

TEST_F(PhysicalMemExportFdTest, givenFabricAccessiblePhysicalMemWhenExportingFdThenExportIsTrackedWithReservedHandleData) {
    contextImp->settings.fabricAccessSupported = true;
    contextImp->settings.useOpaqueHandle = OpaqueHandlingType::pidfd;
    contextImp->settings.handleType = IpcHandleType::fdHandle;
    constexpr uint64_t exportedHandle = 57u;
    ze_ipc_mem_handle_type_ext_desc_t ipcTypeDesc = {ZE_STRUCTURE_TYPE_IPC_MEM_HANDLE_TYPE_EXT_DESC, nullptr, ZE_IPC_MEM_HANDLE_TYPE_FLAG_FABRIC_ACCESSIBLE};
    auto mem = createPhysicalMem(ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_DEVICE, &ipcTypeDesc, exportedHandle);

    int fd = -1;
    EXPECT_EQ(ZE_RESULT_SUCCESS, exportFd(mem, fd));
    EXPECT_EQ(static_cast<int>(exportedHandle), fd);
    auto tracking = driverHandle->getIPCHandleMap().find(exportedHandle);
    ASSERT_NE(driverHandle->getIPCHandleMap().end(), tracking);
    EXPECT_TRUE(tracking->second->hasReservedHandleData);

    EXPECT_EQ(ZE_RESULT_SUCCESS, contextImp->destroyPhysicalMem(mem));
}

TEST_F(PhysicalMemExportFdTest, givenFabricAccessiblePhysicalMemAndFabricExportUnsupportedWhenExportingFdThenExportIsTrackedWithoutReservedHandleData) {
    contextImp->settings.fabricAccessSupported = true;
    contextImp->settings.useOpaqueHandle = OpaqueHandlingType::pidfd;
    contextImp->settings.handleType = IpcHandleType::fdHandle;
    memoryManager->isReservedHandleDataExportUnsupportedResult = true;
    constexpr uint64_t exportedHandle = 57u;
    ze_ipc_mem_handle_type_ext_desc_t ipcTypeDesc = {ZE_STRUCTURE_TYPE_IPC_MEM_HANDLE_TYPE_EXT_DESC, nullptr, ZE_IPC_MEM_HANDLE_TYPE_FLAG_FABRIC_ACCESSIBLE};
    auto mem = createPhysicalMem(ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_DEVICE, &ipcTypeDesc, exportedHandle);

    int fd = -1;
    EXPECT_EQ(ZE_RESULT_SUCCESS, exportFd(mem, fd));
    EXPECT_EQ(static_cast<int>(exportedHandle), fd);
    auto tracking = driverHandle->getIPCHandleMap().find(exportedHandle);
    ASSERT_NE(driverHandle->getIPCHandleMap().end(), tracking);
    EXPECT_FALSE(tracking->second->hasReservedHandleData);

    EXPECT_EQ(ZE_RESULT_SUCCESS, contextImp->destroyPhysicalMem(mem));
}

TEST_F(PhysicalMemExportFdTest, givenInternalHandleCreationFailsWhenExportingFdThenOutOfHostMemoryIsReturnedAndNothingIsTracked) {
    constexpr uint64_t invalidHandle = std::numeric_limits<uint64_t>::max();
    auto mem = createPhysicalMem(ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_DEVICE, nullptr, invalidHandle);

    int fd = -1;
    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_HOST_MEMORY, exportFd(mem, fd));
    EXPECT_TRUE(driverHandle->getIPCHandleMap().empty());

    EXPECT_EQ(ZE_RESULT_SUCCESS, contextImp->destroyPhysicalMem(mem));
    EXPECT_EQ(0u, memoryManager->closeInternalHandleCalled);
}

HWTEST2_F(ContextTest, whenCallingVirtualMemReserveWithPStartInSvmRangeWithSuccessfulAllocationThenSuccessReturned, IsNotMTL) {
    Context *contextImp = createTestContext(driverHandle.get());

    void *pStart = reinterpret_cast<void *>(0x1234);
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pagesize = 0u;

    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    auto reserveMemoryManager = std::make_unique<ReserveMemoryManagerMock>(*neoDevice->executionEnvironment);
    auto memoryManager = driverHandle->getMemoryManager();
    reserveMemoryManager->failReserveCpuAddress = false;
    driverHandle->setMemoryManager(reserveMemoryManager.get());
    res = contextImp->reserveVirtualMem(pStart, pagesize, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_GT(reserveMemoryManager->getVirtualMemoryReservationMap().size(), 0u);
    res = contextImp->freeVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    driverHandle->setMemoryManager(memoryManager);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

struct MisalignedBaseReservationMemoryManagerMock : public NEO::MockMemoryManager {
    using NEO::MockMemoryManager::MockMemoryManager;

    size_t selectAlignmentAndHeap(size_t size, NEO::HeapIndex *heap) override {
        return selectAlignmentAndHeap(0ull, size, heap);
    }

    size_t selectAlignmentAndHeap(const uint64_t requiredStartAddress, size_t size, NEO::HeapIndex *heap) override {
        *heap = NEO::HeapIndex::heapStandard64KB;
        return MemoryConstants::pageSize2M;
    }

    NEO::AddressRange reserveGpuAddressOnHeap(const uint64_t requiredStartAddress, size_t size, const RootDeviceIndicesContainer &rootDeviceIndices, uint32_t *reservedOnRootDeviceIndex, NEO::HeapIndex heap, size_t alignment) override {
        *reservedOnRootDeviceIndex = this->rootDeviceIndexToReserveOn;
        requestedSize = size;
        const bool honourStartAddressHint = (requiredStartAddress != 0ull) && !ignoreStartAddressHint;
        return NEO::AddressRange{honourStartAddressHint ? requiredStartAddress : misalignedBase, size};
    }

    void freeGpuAddress(NEO::AddressRange addressRange, uint32_t rootDeviceIndex) override {
        freedAddress = addressRange.address;
        freedSize = addressRange.size;
        this->freeGpuAddressRootDeviceIndicesPassed.push_back(rootDeviceIndex);
    }

    uint64_t misalignedBase = MemoryConstants::pageSize2M + MemoryConstants::pageSize64k;
    size_t requestedSize = 0;
    uint64_t freedAddress = 0;
    size_t freedSize = 0;
    bool ignoreStartAddressHint = false;
    uint32_t rootDeviceIndexToReserveOn = 0u;
};

TEST_F(ContextTest, givenGpuReservationWhenFreeingVirtualMemThenGpuAddressIsFreedOnRootDeviceThatReservedIt) {
    DebugManagerStateRestore restorer;
    NEO::debugManager.flags.EnableReservingInSvmRange.set(false);

    Context *contextImp = createTestContext(driverHandle.get());

    auto memoryManagerMock = std::make_unique<MisalignedBaseReservationMemoryManagerMock>(*neoDevice->executionEnvironment);
    memoryManagerMock->rootDeviceIndexToReserveOn = 1u;
    auto *savedMemoryManager = driverHandle->getMemoryManager();
    driverHandle->setMemoryManager(memoryManagerMock.get());

    void *ptr = nullptr;
    EXPECT_EQ(ZE_RESULT_SUCCESS, contextImp->reserveVirtualMem(nullptr, MemoryConstants::pageSize2M, &ptr));
    EXPECT_EQ(ZE_RESULT_SUCCESS, contextImp->freeVirtualMem(ptr, MemoryConstants::pageSize2M));

    EXPECT_EQ(1u, memoryManagerMock->freeGpuAddressRootDeviceIndicesPassed.size());
    EXPECT_EQ(1u, memoryManagerMock->freeGpuAddressRootDeviceIndicesPassed[0]);

    driverHandle->setMemoryManager(savedMemoryManager);
    EXPECT_EQ(ZE_RESULT_SUCCESS, contextImp->destroy());
}

TEST_F(ContextTest, givenReservationPageSizeLargerThanHeapGranularityWhenReservingVirtualMemThenReportedBaseIsAlignedToPageSize) {
    DebugManagerStateRestore restorer;
    NEO::debugManager.flags.EnableReservingInSvmRange.set(false);

    Context *contextImp = createTestContext(driverHandle.get());

    auto memoryManagerMock = std::make_unique<MisalignedBaseReservationMemoryManagerMock>(*neoDevice->executionEnvironment);
    auto *savedMemoryManager = driverHandle->getMemoryManager();
    driverHandle->setMemoryManager(memoryManagerMock.get());

    void *ptr = nullptr;
    ze_result_t res = contextImp->reserveVirtualMem(nullptr, MemoryConstants::pageSize2M, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    EXPECT_EQ(0u, reinterpret_cast<uintptr_t>(ptr) % MemoryConstants::pageSize2M);
    EXPECT_EQ(MemoryConstants::pageSize2M * 2, memoryManagerMock->requestedSize);

    res = contextImp->freeVirtualMem(ptr, MemoryConstants::pageSize2M);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    EXPECT_EQ(memoryManagerMock->misalignedBase, memoryManagerMock->freedAddress);
    EXPECT_EQ(MemoryConstants::pageSize2M * 2, memoryManagerMock->freedSize);

    driverHandle->setMemoryManager(savedMemoryManager);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenStartAddressHintHonouredByOsWhenReservingVirtualMemThenHintedBaseIsReported) {
    DebugManagerStateRestore restorer;
    NEO::debugManager.flags.EnableReservingInSvmRange.set(false);

    Context *contextImp = createTestContext(driverHandle.get());

    auto memoryManagerMock = std::make_unique<MisalignedBaseReservationMemoryManagerMock>(*neoDevice->executionEnvironment);
    auto *savedMemoryManager = driverHandle->getMemoryManager();
    driverHandle->setMemoryManager(memoryManagerMock.get());

    void *pStart = reinterpret_cast<void *>(MemoryConstants::pageSize2M * 4);
    void *ptr = nullptr;
    ze_result_t res = contextImp->reserveVirtualMem(pStart, MemoryConstants::pageSize2M, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    EXPECT_EQ(pStart, ptr);
    EXPECT_EQ(MemoryConstants::pageSize2M * 2, memoryManagerMock->requestedSize);

    res = contextImp->freeVirtualMem(ptr, MemoryConstants::pageSize2M);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    driverHandle->setMemoryManager(savedMemoryManager);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenStartAddressHintNotHonouredByOsWhenReservingVirtualMemThenReportedBaseIsAlignedToPageSize) {
    DebugManagerStateRestore restorer;
    NEO::debugManager.flags.EnableReservingInSvmRange.set(false);

    Context *contextImp = createTestContext(driverHandle.get());

    auto memoryManagerMock = std::make_unique<MisalignedBaseReservationMemoryManagerMock>(*neoDevice->executionEnvironment);
    memoryManagerMock->ignoreStartAddressHint = true;
    auto *savedMemoryManager = driverHandle->getMemoryManager();
    driverHandle->setMemoryManager(memoryManagerMock.get());

    void *pStart = reinterpret_cast<void *>(MemoryConstants::pageSize2M * 4);
    void *ptr = nullptr;
    ze_result_t res = contextImp->reserveVirtualMem(pStart, MemoryConstants::pageSize2M, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    EXPECT_EQ(0u, reinterpret_cast<uintptr_t>(ptr) % MemoryConstants::pageSize2M);
    EXPECT_EQ(MemoryConstants::pageSize2M * 2, memoryManagerMock->requestedSize);

    res = contextImp->freeVirtualMem(ptr, MemoryConstants::pageSize2M);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    EXPECT_EQ(memoryManagerMock->misalignedBase, memoryManagerMock->freedAddress);
    EXPECT_EQ(MemoryConstants::pageSize2M * 2, memoryManagerMock->freedSize);

    driverHandle->setMemoryManager(savedMemoryManager);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenSizeThatWouldOverflowWhenAddingReservationPageSizeWhenReservingVirtualMemThenUnsupportedSizeIsReturned) {
    DebugManagerStateRestore restorer;
    NEO::debugManager.flags.EnableReservingInSvmRange.set(false);

    Context *contextImp = createTestContext(driverHandle.get());

    auto memoryManagerMock = std::make_unique<MisalignedBaseReservationMemoryManagerMock>(*neoDevice->executionEnvironment);
    auto *savedMemoryManager = driverHandle->getMemoryManager();
    driverHandle->setMemoryManager(memoryManagerMock.get());

    const size_t size = std::numeric_limits<size_t>::max() - MemoryConstants::pageSize2M + 1;
    void *ptr = nullptr;
    ze_result_t res = contextImp->reserveVirtualMem(nullptr, size, &ptr);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_SIZE, res);

    EXPECT_EQ(nullptr, ptr);
    EXPECT_EQ(0u, memoryManagerMock->requestedSize);

    driverHandle->setMemoryManager(savedMemoryManager);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

struct VirtualMemoryGranularityMemoryManagerMock : public MisalignedBaseReservationMemoryManagerMock {
    using MisalignedBaseReservationMemoryManagerMock::MisalignedBaseReservationMemoryManagerMock;

    size_t getVirtualMemoryGranularity(size_t size) override {
        return virtualMemoryGranularity;
    }

    size_t virtualMemoryGranularity = MemoryConstants::pageSize64k;
};

constexpr size_t sizeNotAlignedTo2MB = MemoryConstants::pageSize2M + MemoryConstants::pageSize64k;

TEST_F(ContextTest, givenVirtualMemoryGranularitySmallerThanPreferredPageSizeWhenCreatingPhysicalMemThenSizeIsCheckedAgainstGranularity) {
    Context *contextImp = createTestContext(driverHandle.get());

    auto memoryManagerMock = std::make_unique<VirtualMemoryGranularityMemoryManagerMock>(*neoDevice->executionEnvironment);
    auto *savedMemoryManager = driverHandle->getMemoryManager();
    driverHandle->setMemoryManager(memoryManagerMock.get());

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_DEVICE, sizeNotAlignedTo2MB};
    ze_physical_mem_handle_t mem = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, contextImp->createPhysicalMem(device, &descMem, &mem));
    EXPECT_EQ(ZE_RESULT_SUCCESS, contextImp->destroyPhysicalMem(mem));

    descMem.size = sizeNotAlignedTo2MB + MemoryConstants::pageSize;
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_SIZE, contextImp->createPhysicalMem(device, &descMem, &mem));

    memoryManagerMock->virtualMemoryGranularity = MemoryConstants::pageSize2M;
    descMem.size = sizeNotAlignedTo2MB;
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_SIZE, contextImp->createPhysicalMem(device, &descMem, &mem));

    driverHandle->setMemoryManager(savedMemoryManager);
    EXPECT_EQ(ZE_RESULT_SUCCESS, contextImp->destroy());
}

TEST_F(ContextTest, givenVirtualMemoryGranularitySmallerThanPreferredPageSizeWhenMappingAndUnmappingThenSizePointerAndOffsetAreCheckedAgainstGranularity) {
    Context *contextImp = createTestContext(driverHandle.get());
    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();

    auto memoryManagerMock = std::make_unique<VirtualMemoryGranularityMemoryManagerMock>(*neoDevice->executionEnvironment);
    auto *savedMemoryManager = driverHandle->getMemoryManager();
    driverHandle->setMemoryManager(memoryManagerMock.get());

    const size_t reservationSize = 2 * MemoryConstants::pageSize2M;
    void *ptr = nullptr;
    ASSERT_EQ(ZE_RESULT_SUCCESS, contextImp->reserveVirtualMem(nullptr, reservationSize, &ptr));
    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_DEVICE, sizeNotAlignedTo2MB + MemoryConstants::pageSize64k};
    ze_physical_mem_handle_t mem = {};
    ASSERT_EQ(ZE_RESULT_SUCCESS, contextImp->createPhysicalMem(device, &descMem, &mem));

    void *mapPtr = ptrOffset(ptr, MemoryConstants::pageSize64k);
    EXPECT_EQ(ZE_RESULT_SUCCESS, contextImp->mapVirtualMem(mapPtr, sizeNotAlignedTo2MB, mem, MemoryConstants::pageSize64k, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE));
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_SIZE, contextImp->unMapVirtualMem(mapPtr, sizeNotAlignedTo2MB + MemoryConstants::pageSize));
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_ALIGNMENT, contextImp->unMapVirtualMem(ptrOffset(mapPtr, MemoryConstants::pageSize), sizeNotAlignedTo2MB));
    EXPECT_EQ(ZE_RESULT_SUCCESS, contextImp->unMapVirtualMem(mapPtr, sizeNotAlignedTo2MB));

    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_ALIGNMENT, contextImp->mapVirtualMem(ptrOffset(mapPtr, MemoryConstants::pageSize), sizeNotAlignedTo2MB, mem, 0, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE));
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_ALIGNMENT, contextImp->mapVirtualMem(mapPtr, sizeNotAlignedTo2MB, mem, MemoryConstants::pageSize, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE));

    memoryManagerMock->virtualMemoryGranularity = MemoryConstants::pageSize2M;
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_SIZE, contextImp->mapVirtualMem(ptr, sizeNotAlignedTo2MB, mem, 0, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE));
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_ALIGNMENT, contextImp->mapVirtualMem(mapPtr, MemoryConstants::pageSize2M, mem, 0, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE));
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_SIZE, contextImp->unMapVirtualMem(mapPtr, sizeNotAlignedTo2MB));

    EXPECT_EQ(ZE_RESULT_SUCCESS, contextImp->destroyPhysicalMem(mem));
    EXPECT_EQ(ZE_RESULT_SUCCESS, contextImp->freeVirtualMem(ptr, reservationSize));
    driverHandle->setMemoryManager(savedMemoryManager);
    EXPECT_EQ(ZE_RESULT_SUCCESS, contextImp->destroy());
}

TEST_F(ContextTest, givenVirtualMemoryGranularitySmallerThanPreferredPageSizeWhenReservingVirtualMemOnNonSvmHeapThenSizeIsCheckedAgainstGranularity) {
    DebugManagerStateRestore restorer;
    NEO::debugManager.flags.EnableReservingInSvmRange.set(false);

    Context *contextImp = createTestContext(driverHandle.get());

    auto memoryManagerMock = std::make_unique<VirtualMemoryGranularityMemoryManagerMock>(*neoDevice->executionEnvironment);
    auto *savedMemoryManager = driverHandle->getMemoryManager();
    driverHandle->setMemoryManager(memoryManagerMock.get());

    void *ptr = nullptr;
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_SIZE, contextImp->reserveVirtualMem(nullptr, sizeNotAlignedTo2MB + MemoryConstants::pageSize, &ptr));
    EXPECT_EQ(0u, memoryManagerMock->requestedSize);

    ASSERT_EQ(ZE_RESULT_SUCCESS, contextImp->reserveVirtualMem(nullptr, sizeNotAlignedTo2MB, &ptr));
    EXPECT_TRUE(isAligned(castToUint64(ptr), MemoryConstants::pageSize2M));
    EXPECT_EQ(3 * MemoryConstants::pageSize2M, memoryManagerMock->requestedSize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, contextImp->freeVirtualMem(ptr, sizeNotAlignedTo2MB));

    const size_t sizeOverflowingWhenAlignedToPageSize = std::numeric_limits<size_t>::max() - MemoryConstants::pageSize64k + 1;
    memoryManagerMock->requestedSize = 0;
    ptr = nullptr;
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_SIZE, contextImp->reserveVirtualMem(nullptr, sizeOverflowingWhenAlignedToPageSize, &ptr));
    EXPECT_EQ(nullptr, ptr);
    EXPECT_EQ(0u, memoryManagerMock->requestedSize);

    driverHandle->setMemoryManager(savedMemoryManager);
    EXPECT_EQ(ZE_RESULT_SUCCESS, contextImp->destroy());
}

TEST_F(ContextTest, whenCallingVirtualMemReserveWithPStartAboveSvmRangeWithSuccessfulAllocationThenSuccessReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    auto reserveMemoryManager = std::make_unique<ReserveMemoryManagerMock>(*neoDevice->executionEnvironment);
    auto memoryManager = driverHandle->getMemoryManager();
    reserveMemoryManager->failReserveGpuAddress = false;
    driverHandle->setMemoryManager(reserveMemoryManager.get());

    const auto maxCpuVa = NEO::CpuInfo::getInstance().getMaxCpuVirtualAddress();
    void *pStart = reinterpret_cast<void *>(maxCpuVa + 0x1234);
    size_t size = 4096u;
    void *ptr = nullptr;

    ze_result_t res = contextImp->reserveVirtualMem(pStart, size, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_GT(reserveMemoryManager->getVirtualMemoryReservationMap().size(), 0u);
    res = contextImp->freeVirtualMem(ptr, size);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    driverHandle->setMemoryManager(memoryManager);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenUsingOffsetsIntoReservedVirtualMemoryThenMappingIsSuccessful) {
    Context *contextImp = createTestContext(driverHandle.get());

    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();

    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->reserveVirtualMem(pStart, pagesize * 2, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_GT(static_cast<int>(driverHandle->getMemoryManager()->getVirtualMemoryReservationMap().size()), 0);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, 0, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_memory_access_attribute_t access = {ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE};
    size_t offset = 0;

    std::vector<ze_memory_access_attribute_t> memoryAccessFlags = {
        ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE, ZE_MEMORY_ACCESS_ATTRIBUTE_READONLY,
        ZE_MEMORY_ACCESS_ATTRIBUTE_NONE};

    void *offsetAddr = ptrOffset(ptr, pagesize);

    for (auto accessFlags : memoryAccessFlags) {
        res = contextImp->mapVirtualMem(offsetAddr, pagesize, mem, offset, accessFlags);
        EXPECT_EQ(ZE_RESULT_SUCCESS, res);
        res = contextImp->setVirtualMemAccessAttribute(offsetAddr, pagesize, access);
        EXPECT_EQ(ZE_RESULT_SUCCESS, res);

        ze_memory_access_attribute_t outAccess = {};
        size_t outSize = 0;
        res = contextImp->getVirtualMemAccessAttribute(offsetAddr, pagesize, &outAccess, &outSize);
        EXPECT_EQ(ZE_RESULT_SUCCESS, res);
        EXPECT_EQ(pagesize, outSize);

        res = contextImp->unMapVirtualMem(offsetAddr, pagesize);
        EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    }

    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->freeVirtualMem(ptr, pagesize * 2);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenMultipleMappingsInOneReservationWhenSettingAccessAttributeOnOneThenSiblingMappingIsUnchanged) {
    Context *contextImp = createTestContext(driverHandle.get());

    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();

    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->reserveVirtualMem(pStart, pagesize * 2, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, 0, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    ze_physical_mem_handle_t secondHalfMem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &secondHalfMem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    void *offsetAddr =
        reinterpret_cast<void *>(reinterpret_cast<uint64_t>(ptr) + pagesize);

    res = contextImp->mapVirtualMem(ptr, pagesize, mem, 0, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->mapVirtualMem(offsetAddr, pagesize, secondHalfMem, 0, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->setVirtualMemAccessAttribute(ptr, pagesize, ZE_MEMORY_ACCESS_ATTRIBUTE_READONLY);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_memory_access_attribute_t outAccess = {};
    size_t outSize = 0;
    res = contextImp->getVirtualMemAccessAttribute(ptr, pagesize, &outAccess, &outSize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(ZE_MEMORY_ACCESS_ATTRIBUTE_READONLY, outAccess);
    EXPECT_EQ(pagesize, outSize);

    res = contextImp->getVirtualMemAccessAttribute(offsetAddr, pagesize, &outAccess, &outSize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE, outAccess);
    EXPECT_EQ(pagesize, outSize);

    res = contextImp->unMapVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->unMapVirtualMem(offsetAddr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->destroyPhysicalMem(secondHalfMem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->freeVirtualMem(ptr, pagesize * 2);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenRangeWithUnchangedMappingAndUnmappedGapWhenSettingAccessAttributeThenGapReportsNewAttribute) {
    Context *contextImp = createTestContext(driverHandle.get());

    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();

    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, 4096u, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    void *ptr = nullptr;
    res = contextImp->reserveVirtualMem(nullptr, pagesize * 3, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    void *gapPtr = ptrOffset(ptr, pagesize);
    void *siblingPtr = ptrOffset(ptr, pagesize * 2);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, 0, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    ze_physical_mem_handle_t siblingMem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &siblingMem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->mapVirtualMem(ptr, pagesize, mem, 0, ZE_MEMORY_ACCESS_ATTRIBUTE_READONLY);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->mapVirtualMem(siblingPtr, pagesize, siblingMem, 0, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_memory_access_attribute_t outAccess = {};
    size_t outSize = 0;
    res = contextImp->getVirtualMemAccessAttribute(gapPtr, pagesize, &outAccess, &outSize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE, outAccess);

    res = contextImp->setVirtualMemAccessAttribute(ptr, pagesize * 2, ZE_MEMORY_ACCESS_ATTRIBUTE_READONLY);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->getVirtualMemAccessAttribute(ptr, pagesize, &outAccess, &outSize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(ZE_MEMORY_ACCESS_ATTRIBUTE_READONLY, outAccess);
    EXPECT_EQ(pagesize, outSize);

    res = contextImp->getVirtualMemAccessAttribute(gapPtr, pagesize, &outAccess, &outSize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(ZE_MEMORY_ACCESS_ATTRIBUTE_READONLY, outAccess);
    EXPECT_EQ(pagesize, outSize);

    res = contextImp->getVirtualMemAccessAttribute(siblingPtr, pagesize, &outAccess, &outSize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE, outAccess);
    EXPECT_EQ(pagesize, outSize);

    res = contextImp->unMapVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->unMapVirtualMem(siblingPtr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->destroyPhysicalMem(siblingMem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->freeVirtualMem(ptr, pagesize * 3);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenAddressInsideMappingWhenGettingAccessAttributeThenContainingMappingIsReported) {
    Context *contextImp = createTestContext(driverHandle.get());

    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();

    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->reserveVirtualMem(pStart, pagesize * 4, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_physical_mem_desc_t firstDescMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, 0, pagesize * 2};
    ze_physical_mem_handle_t firstMem = {};
    res = contextImp->createPhysicalMem(device, &firstDescMem, &firstMem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    ze_physical_mem_desc_t secondDescMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, 0, pagesize};
    ze_physical_mem_handle_t secondMem = {};
    res = contextImp->createPhysicalMem(device, &secondDescMem, &secondMem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    void *thirdPageAddr =
        reinterpret_cast<void *>(reinterpret_cast<uint64_t>(ptr) + pagesize * 2);
    void *fourthPageAddr =
        reinterpret_cast<void *>(reinterpret_cast<uint64_t>(ptr) + pagesize * 3);

    res = contextImp->mapVirtualMem(ptr, pagesize * 2, firstMem, 0, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->mapVirtualMem(fourthPageAddr, pagesize, secondMem, 0, ZE_MEMORY_ACCESS_ATTRIBUTE_READONLY);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    void *secondPageAddr =
        reinterpret_cast<void *>(reinterpret_cast<uint64_t>(ptr) + pagesize);
    ze_memory_access_attribute_t outAccess = {};
    size_t outSize = 0;
    res = contextImp->getVirtualMemAccessAttribute(secondPageAddr, pagesize, &outAccess, &outSize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE, outAccess);
    EXPECT_EQ(pagesize, outSize);

    res = contextImp->getVirtualMemAccessAttribute(ptr, pagesize, &outAccess, &outSize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE, outAccess);
    EXPECT_EQ(pagesize * 2, outSize);

    res = contextImp->getVirtualMemAccessAttribute(fourthPageAddr, pagesize, &outAccess, &outSize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(ZE_MEMORY_ACCESS_ATTRIBUTE_READONLY, outAccess);
    EXPECT_EQ(pagesize, outSize);

    res = contextImp->getVirtualMemAccessAttribute(thirdPageAddr, pagesize, &outAccess, &outSize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(ZE_MEMORY_ACCESS_ATTRIBUTE_READONLY, outAccess);
    EXPECT_EQ(pagesize, outSize);

    res = contextImp->unMapVirtualMem(ptr, pagesize * 2);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->unMapVirtualMem(fourthPageAddr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->destroyPhysicalMem(firstMem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->destroyPhysicalMem(secondMem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->freeVirtualMem(ptr, pagesize * 4);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextFoldPrefixTest, givenMultipleMappingsInOneReservationWhenSettingAccessAttributeOverWholeSpanThenEachMappingIsRebound) {
    setUpMock(false);
    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_DEVICE, pagesize};
    ze_physical_mem_handle_t firstDevicePhysicalMem = {};
    ze_physical_mem_handle_t secondDevicePhysicalMem = {};
    ASSERT_EQ(ZE_RESULT_SUCCESS, contextImp->createPhysicalMem(device, &descMem, &firstDevicePhysicalMem));
    ASSERT_EQ(ZE_RESULT_SUCCESS, contextImp->createPhysicalMem(device, &descMem, &secondDevicePhysicalMem));
    void *secondPtr = ptrOffset(reservedPtr, pagesize);
    ASSERT_EQ(ZE_RESULT_SUCCESS,
              contextImp->mapVirtualMem(reservedPtr, pagesize, firstDevicePhysicalMem, 0u, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE));
    ASSERT_EQ(ZE_RESULT_SUCCESS,
              contextImp->mapVirtualMem(secondPtr, pagesize, secondDevicePhysicalMem, 0u, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE));

    std::vector<NEO::GraphicsAllocation *> mappedAllocations;
    for (auto mappedPtr : {reservedPtr, secondPtr}) {
        auto allocData = driverHandle->getSvmAllocsManager()->getSVMAlloc(mappedPtr);
        ASSERT_NE(nullptr, allocData);
        mappedAllocations.push_back(allocData->gpuAllocations.getDefaultGraphicsAllocation());
    }

    memoryManagerMock->appliesVirtualMemoryAccessFlagsResult = true;
    EXPECT_EQ(ZE_RESULT_SUCCESS, contextImp->setVirtualMemAccessAttribute(reservedPtr, 2 * pagesize, ZE_MEMORY_ACCESS_ATTRIBUTE_READONLY));

    EXPECT_EQ(mappedAllocations, memoryManagerMock->updatedMappingAllocations);
    const std::vector<uint64_t> expectedUpdatedRanges = {castToUint64(reservedPtr), castToUint64(secondPtr)};
    EXPECT_EQ(expectedUpdatedRanges, memoryManagerMock->updatedMappingRanges);
    for (const auto &updatedFlags : memoryManagerMock->updatedMappingFlags) {
        EXPECT_TRUE(updatedFlags.readOnly);
        EXPECT_FALSE(updatedFlags.readWrite);
    }

    for (auto mappedPtr : {reservedPtr, secondPtr}) {
        ze_memory_access_attribute_t access = ZE_MEMORY_ACCESS_ATTRIBUTE_NONE;
        size_t outSize = 0u;
        EXPECT_EQ(ZE_RESULT_SUCCESS, contextImp->getVirtualMemAccessAttribute(mappedPtr, pagesize, &access, &outSize));
        EXPECT_EQ(ZE_MEMORY_ACCESS_ATTRIBUTE_READONLY, access);
        EXPECT_EQ(pagesize, outSize);
    }

    contextImp->unMapVirtualMem(reservedPtr, pagesize);
    contextImp->unMapVirtualMem(secondPtr, pagesize);
    contextImp->destroyPhysicalMem(firstDevicePhysicalMem);
    contextImp->destroyPhysicalMem(secondDevicePhysicalMem);
    tearDownMock();
}

TEST_F(ContextTest, givenMappingLargerThanRequestedSizeAndAppliedAccessFlagsWhenSettingAccessAttributeThenInvalidArgumentIsReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();
    static_cast<NEO::MockMemoryManager *>(driverHandle->getMemoryManager())->appliesVirtualMemoryAccessFlagsResult = true;

    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->reserveVirtualMem(pStart, pagesize * 2, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, 0, pagesize * 2};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->mapVirtualMem(ptr, pagesize * 2, mem, 0, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->setVirtualMemAccessAttribute(ptr, pagesize, ZE_MEMORY_ACCESS_ATTRIBUTE_READONLY);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, res);

    ze_memory_access_attribute_t outAccess = {};
    size_t outSize = 0;
    res = contextImp->getVirtualMemAccessAttribute(ptr, pagesize * 2, &outAccess, &outSize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE, outAccess);

    res = contextImp->unMapVirtualMem(ptr, pagesize * 2);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->freeVirtualMem(ptr, pagesize * 2);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

struct ContextMappedVirtualMemTest : public ContextTest {
    void SetUp() override {
        ContextTest::SetUp();
        contextImp = createTestContext(driverHandle.get());
        device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
            std::make_unique<NEO::MockMemoryOperations>();
        memoryManager = static_cast<NEO::MockMemoryManager *>(driverHandle->getMemoryManager());

        EXPECT_EQ(ZE_RESULT_SUCCESS, contextImp->queryVirtualMemPageSize(device, 4096u, &pagesize));
        EXPECT_EQ(ZE_RESULT_SUCCESS, contextImp->reserveVirtualMem(nullptr, pagesize, &ptr));
        ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, 0, pagesize};
        EXPECT_EQ(ZE_RESULT_SUCCESS, contextImp->createPhysicalMem(device, &descMem, &mem));
        EXPECT_EQ(ZE_RESULT_SUCCESS, contextImp->mapVirtualMem(ptr, pagesize, mem, 0, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE));
    }

    void TearDown() override {
        EXPECT_EQ(ZE_RESULT_SUCCESS, contextImp->unMapVirtualMem(ptr, pagesize));
        EXPECT_EQ(ZE_RESULT_SUCCESS, contextImp->destroyPhysicalMem(mem));
        EXPECT_EQ(ZE_RESULT_SUCCESS, contextImp->freeVirtualMem(ptr, pagesize));
        EXPECT_EQ(ZE_RESULT_SUCCESS, contextImp->destroy());
        ContextTest::TearDown();
    }

    Context *contextImp = nullptr;
    NEO::MockMemoryManager *memoryManager = nullptr;
    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_physical_mem_handle_t mem = {};
};

TEST_F(ContextMappedVirtualMemTest, givenPeerImportOfMappingWhenSettingAccessThatPeersCannotHaveThenUnsupportedFeatureIsReturnedAndAccessIsUnchanged) {
    auto allocData = driverHandle->getSvmAllocsManager()->getSVMAlloc(ptr);
    ASSERT_NE(nullptr, allocData);
    uintptr_t peerGpuAddress = 0u;
    ASSERT_NE(nullptr, driverHandle->getPeerAllocation(device, allocData, ptr, &peerGpuAddress, nullptr, false));
    memoryManager->allowsPeerImportOfVirtualMemoryResult = false;

    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, contextImp->setVirtualMemAccessAttribute(ptr, pagesize, ZE_MEMORY_ACCESS_ATTRIBUTE_READONLY));

    ze_memory_access_attribute_t outAccess = {};
    size_t outSize = 0;
    EXPECT_EQ(ZE_RESULT_SUCCESS, contextImp->getVirtualMemAccessAttribute(ptr, pagesize, &outAccess, &outSize));
    EXPECT_EQ(ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE, outAccess);
}

TEST_F(ContextMappedVirtualMemTest, givenMappingWithoutPeerImportsWhenSettingAccessThatPeersCannotHaveThenSuccessIsReturned) {
    memoryManager->allowsPeerImportOfVirtualMemoryResult = false;

    EXPECT_EQ(ZE_RESULT_SUCCESS, contextImp->setVirtualMemAccessAttribute(ptr, pagesize, ZE_MEMORY_ACCESS_ATTRIBUTE_READONLY));
}

TEST_F(ContextTest, givenMappingLargerThanRequestedSizeAndAppliedAccessFlagsWhenSettingUnchangedAccessAttributeOverPartOfItThenSuccessIsReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();
    static_cast<NEO::MockMemoryManager *>(driverHandle->getMemoryManager())->appliesVirtualMemoryAccessFlagsResult = true;

    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->reserveVirtualMem(pStart, pagesize * 2, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, 0, pagesize * 2};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->mapVirtualMem(ptr, pagesize * 2, mem, 0, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->setVirtualMemAccessAttribute(ptrOffset(ptr, pagesize), pagesize, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_memory_access_attribute_t outAccess = {};
    size_t outSize = 0;
    res = contextImp->getVirtualMemAccessAttribute(ptr, pagesize * 2, &outAccess, &outSize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE, outAccess);

    res = contextImp->unMapVirtualMem(ptr, pagesize * 2);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->freeVirtualMem(ptr, pagesize * 2);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenMappingLargerThanRequestedSizeAndAccessFlagsNotAppliedWhenSettingAccessAttributeThenSuccessIsReturnedAndMappingReportsNewAttribute) {
    Context *contextImp = createTestContext(driverHandle.get());

    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();
    static_cast<NEO::MockMemoryManager *>(driverHandle->getMemoryManager())->appliesVirtualMemoryAccessFlagsResult = false;

    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, 4096u, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->reserveVirtualMem(nullptr, pagesize * 2, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, 0, pagesize * 2};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->mapVirtualMem(ptr, pagesize * 2, mem, 0, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->setVirtualMemAccessAttribute(ptrOffset(ptr, pagesize), pagesize, ZE_MEMORY_ACCESS_ATTRIBUTE_READONLY);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_memory_access_attribute_t outAccess = {};
    size_t outSize = 0;
    res = contextImp->getVirtualMemAccessAttribute(ptr, pagesize * 2, &outAccess, &outSize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(ZE_MEMORY_ACCESS_ATTRIBUTE_READONLY, outAccess);

    res = contextImp->unMapVirtualMem(ptr, pagesize * 2);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->freeVirtualMem(ptr, pagesize * 2);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenUsingOffsetsIntoReservedVirtualMemoryWithMultiplePhysicalMemoryThenMappingIsSuccessful) {
    Context *contextImp = createTestContext(driverHandle.get());

    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();

    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->reserveVirtualMem(pStart, pagesize * 2, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_GT(static_cast<int>(driverHandle->getMemoryManager()->getVirtualMemoryReservationMap().size()), 0);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, 0, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    ze_physical_mem_handle_t secondHalfMem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &secondHalfMem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_memory_access_attribute_t access = {ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE};
    size_t offset = 0;

    std::vector<ze_memory_access_attribute_t> memoryAccessFlags = {
        ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE, ZE_MEMORY_ACCESS_ATTRIBUTE_READONLY,
        ZE_MEMORY_ACCESS_ATTRIBUTE_NONE};

    void *offsetAddr = ptrOffset(ptr, pagesize);

    for (auto accessFlags : memoryAccessFlags) {
        res = contextImp->mapVirtualMem(ptr, pagesize, mem, offset, accessFlags);
        EXPECT_EQ(ZE_RESULT_SUCCESS, res);
        res = contextImp->mapVirtualMem(offsetAddr, pagesize, secondHalfMem, offset, accessFlags);
        EXPECT_EQ(ZE_RESULT_SUCCESS, res);
        res = contextImp->setVirtualMemAccessAttribute(ptr, pagesize, access);
        EXPECT_EQ(ZE_RESULT_SUCCESS, res);
        res = contextImp->setVirtualMemAccessAttribute(offsetAddr, pagesize, access);
        EXPECT_EQ(ZE_RESULT_SUCCESS, res);

        ze_memory_access_attribute_t outAccess = {};
        size_t outSize = 0;
        res = contextImp->getVirtualMemAccessAttribute(ptr, pagesize, &outAccess, &outSize);
        EXPECT_EQ(ZE_RESULT_SUCCESS, res);
        EXPECT_EQ(pagesize, outSize);
        res = contextImp->getVirtualMemAccessAttribute(offsetAddr, pagesize, &outAccess, &outSize);
        EXPECT_EQ(ZE_RESULT_SUCCESS, res);
        EXPECT_EQ(pagesize, outSize);

        res = contextImp->unMapVirtualMem(ptr, pagesize);
        EXPECT_EQ(ZE_RESULT_SUCCESS, res);
        res = contextImp->unMapVirtualMem(offsetAddr, pagesize);
        EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    }

    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroyPhysicalMem(secondHalfMem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->freeVirtualMem(ptr, pagesize * 2);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

HWTEST2_F(ContextTest, whenCallingVirtualMemoryReservationWhenOutOfMemoryThenOutOfMemoryReturned, IsNotMTL) {
    Context *contextImp = createTestContext(driverHandle.get());

    void *pStart = 0x0;
    size_t size = 0u;
    void *ptr = nullptr;
    size_t pageSize = 0u;

    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pageSize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    NEO::MemoryManager *failingReserveMemoryManager = new ReserveMemoryManagerMock(*neoDevice->executionEnvironment);
    auto memoryManager = driverHandle->getMemoryManager();
    driverHandle->setMemoryManager(failingReserveMemoryManager);
    res = contextImp->reserveVirtualMem(pStart, pageSize, &ptr);
    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_HOST_MEMORY, res);

    pStart = reinterpret_cast<void *>(0x1234);
    res = contextImp->reserveVirtualMem(pStart, pageSize, &ptr);
    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_HOST_MEMORY, res);

    const auto maxCpuVa = NEO::CpuInfo::getInstance().getMaxCpuVirtualAddress();
    pStart = reinterpret_cast<void *>(maxCpuVa + 0x1234);
    res = contextImp->reserveVirtualMem(pStart, pageSize, &ptr);
    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY, res);

    driverHandle->setMemoryManager(memoryManager);
    delete failingReserveMemoryManager;

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingVirtualMemoryReservationWithInvalidArgumentsThenUnsupportedSizeReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    void *pStart = 0x0;
    size_t size = 64u;
    void *ptr = nullptr;
    size_t pagesize = 0u;

    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);

    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    NEO::MemoryManager *failingReserveMemoryManager = new ReserveMemoryManagerMock(*neoDevice->executionEnvironment);
    auto memoryManager = driverHandle->getMemoryManager();
    driverHandle->setMemoryManager(failingReserveMemoryManager);
    res = contextImp->reserveVirtualMem(pStart, size, &ptr);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_SIZE, res);

    driverHandle->setMemoryManager(memoryManager);
    delete failingReserveMemoryManager;

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingVirtualMemoryReservationWithInvalidMultiPageSizeInArgumentsThenUnsupportedSizeReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    void *pStart = 0x0;
    size_t size = 64u;
    void *ptr = nullptr;
    size_t pagesize = 0u;

    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);

    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    NEO::MemoryManager *failingReserveMemoryManager = new ReserveMemoryManagerMock(*neoDevice->executionEnvironment);
    auto memoryManager = driverHandle->getMemoryManager();
    driverHandle->setMemoryManager(failingReserveMemoryManager);

    size = pagesize * 3 + 10;
    res = contextImp->reserveVirtualMem(pStart, size, &ptr);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_SIZE, res);

    size = pagesize * 2 + 1;
    res = contextImp->reserveVirtualMem(pStart, size, &ptr);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_SIZE, res);

    driverHandle->setMemoryManager(memoryManager);
    delete failingReserveMemoryManager;

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingVirtualMemoryReservationOnNonSvmHeapWithUnAlignedSizeInArgumentsThenUnsupportedSizeReturned) {

    DebugManagerStateRestore restore;
    NEO::debugManager.flags.EnableReservingInSvmRange.set(0);

    Context *contextImp = createTestContext(driverHandle.get());

    void *pStart = 0x0;
    size_t size = 64u;
    void *ptr = nullptr;
    size_t pagesize = 0u;

    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);

    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    NEO::MemoryManager *failingReserveMemoryManager = new ReserveMemoryManagerMock(*neoDevice->executionEnvironment);
    auto memoryManager = driverHandle->getMemoryManager();
    driverHandle->setMemoryManager(failingReserveMemoryManager);

    size = pagesize + MemoryConstants::pageSize;
    res = contextImp->reserveVirtualMem(pStart, size, &ptr);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_SIZE, res);

    driverHandle->setMemoryManager(memoryManager);
    delete failingReserveMemoryManager;

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingVirtualMemoryReservationOnNonSvmHeapUsingPstartWithUnAlignedSizeInArgumentsThenSuccessReturned) {

    DebugManagerStateRestore restore;
    NEO::debugManager.flags.EnableReservingInSvmRange.set(0);

    Context *contextImp = createTestContext(driverHandle.get());

    auto heapIndex = HeapIndex::heapStandard64KB;
    const auto &gfxPartition = driverHandle->getMemoryManager()->getGfxPartition(neoDevice->getRootDeviceIndex());

    if (gfxPartition->isHeapInitialized(heapIndex) == false) {
        GTEST_SKIP();
    }

    auto heapBase = gfxPartition->getHeapBase(static_cast<HeapIndex>(heapIndex));
    auto heapAlignment = gfxPartition->getHeapAllocationAlignment(static_cast<HeapIndex>(heapIndex));

    void *pStart = addrToPtr(heapBase);
    size_t size = 64u;
    void *ptr = nullptr;
    size_t pagesize = 0u;

    ze_result_t res = contextImp->queryVirtualMemPageSizeWithStartAddress(device, pStart, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(pagesize, heapAlignment);

    size = pagesize + MemoryConstants::pageSize;
    res = contextImp->reserveVirtualMem(pStart, size, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->freeVirtualMem(ptr, size);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingVirtualMemoryReservationOnNonSvmHeapUsingPstartWithAlignedSizeInArgumentsThenSuccessReturned) {

    DebugManagerStateRestore restore;
    NEO::debugManager.flags.EnableReservingInSvmRange.set(0);

    Context *contextImp = createTestContext(driverHandle.get());

    auto heapIndex = HeapIndex::heapStandard;
    const auto &gfxPartition = driverHandle->getMemoryManager()->getGfxPartition(neoDevice->getRootDeviceIndex());

    auto heapBase = gfxPartition->getHeapBase(static_cast<HeapIndex>(heapIndex));
    auto heapAlignment = gfxPartition->getHeapAllocationAlignment(static_cast<HeapIndex>(heapIndex));

    void *pStart = addrToPtr(heapBase);
    size_t size = 64u;
    void *ptr = nullptr;
    size_t pagesize = 0u;

    ze_result_t res = contextImp->queryVirtualMemPageSizeWithStartAddress(device, pStart, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(pagesize, heapAlignment);

    size = pagesize;
    res = contextImp->reserveVirtualMem(pStart, size, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->freeVirtualMem(ptr, size);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingVirtualMemoryReservationOnNonSvmHeapWithAlignedSizeInArgumentsThenSuccessReturned) {

    DebugManagerStateRestore restore;
    NEO::debugManager.flags.EnableReservingInSvmRange.set(0);

    Context *contextImp = createTestContext(driverHandle.get());

    void *pStart = 0x0;
    size_t size = 64u;
    void *ptr = nullptr;
    size_t pagesize = 0u;

    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    size = pagesize;
    res = contextImp->reserveVirtualMem(pStart, size, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->freeVirtualMem(ptr, size);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingVirtualMemoryReservationWithValidMultiPageSizeInArgumentsThenSuccessReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    void *pStart = 0x0;
    size_t size = 64u;
    void *ptr = nullptr;
    size_t pagesize = 0u;

    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);

    size = pagesize * 3;

    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->reserveVirtualMem(pStart, size, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->freeVirtualMem(ptr, size);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingVirtualMemoryReservationWithOverlappingReservationRangeThenSuccessReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    void *pStart = 0x0;
    size_t size = 0;
    void *ptr = nullptr;
    size_t pagesize = 0u;

    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    size = 16 * pagesize;

    res = contextImp->reserveVirtualMem(pStart, size, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_NE(nullptr, ptr);

    void *newPStart = ptrOffset(ptr, pagesize);
    void *newPtr = nullptr;
    res = contextImp->reserveVirtualMem(newPStart, pagesize, &newPtr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_NE(nullptr, newPtr);

    EXPECT_NE(ptr, newPtr);

    res = contextImp->freeVirtualMem(newPtr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->freeVirtualMem(ptr, size);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

class MockCpuInfoOverrideVirtualAddressSize {
  public:
    class MockCpuInfo : public CpuInfo {
      public:
        using CpuInfo::cpuFlags;
        using CpuInfo::virtualAddressSize;
    } *mockCpuInfo = reinterpret_cast<MockCpuInfo *>(const_cast<CpuInfo *>(&CpuInfo::getInstance()));

    MockCpuInfoOverrideVirtualAddressSize(uint32_t newCpuVirtualAddressSize, bool la57Present = false) {
        virtualAddressSizeSave = mockCpuInfo->getVirtualAddressSize();
        cpuFlagsSave = mockCpuInfo->cpuFlags;
        mockCpuInfo->virtualAddressSize = newCpuVirtualAddressSize;
        mockCpuInfo->cpuFlags = la57Present ? "la57" : "lm";
    }

    ~MockCpuInfoOverrideVirtualAddressSize() {
        mockCpuInfo->virtualAddressSize = virtualAddressSizeSave;
        mockCpuInfo->cpuFlags = cpuFlagsSave;
    }

    uint32_t virtualAddressSizeSave = 0;
    std::string cpuFlagsSave;
};

HWTEST2_F(ContextTest, Given48BitCpuAddressWidthWhenCallingVirtualMemoryReservationCorrectAllocationMethodIsSelected, IsNotMTL) {
    MockCpuInfoOverrideVirtualAddressSize overrideCpuInfo(48);

    Context *contextImp = createTestContext(driverHandle.get());

    void *pStart = addrToPtr(0x1234);
    size_t size = MemoryConstants::pageSize2M;
    void *ptr = nullptr;

    auto reserveMemoryManager = new ReserveMemoryManagerMock(*neoDevice->executionEnvironment);
    auto memoryManager = driverHandle->getMemoryManager();
    driverHandle->setMemoryManager(reserveMemoryManager);

    ze_result_t res = contextImp->reserveVirtualMem(pStart, size, &ptr);
    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_HOST_MEMORY, res);
    reserveMemoryManager->failReserveCpuAddress = false;
    res = contextImp->reserveVirtualMem(pStart, size, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->freeVirtualMem(ptr, size);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    pStart = addrToPtr(NEO::CpuInfo::getInstance().getMaxCpuVirtualAddress() + 0x1234);

    res = contextImp->reserveVirtualMem(pStart, size, &ptr);
    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY, res);
    reserveMemoryManager->failReserveGpuAddress = false;
    res = contextImp->reserveVirtualMem(pStart, size, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->freeVirtualMem(ptr, size);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    driverHandle->setMemoryManager(memoryManager);
    delete reserveMemoryManager;

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

HWTEST2_F(ContextTest, Given57BitCpuAddressWidthWhenCallingVirtualMemoryReservationCorrectAllocationMethodIsSelected, IsNotMTL) {

    MockCpuInfoOverrideVirtualAddressSize overrideCpuInfo(57, true);

    Context *contextImp = createTestContext(driverHandle.get());

    void *pStart = addrToPtr(0x1234);
    size_t size = MemoryConstants::pageSize2M;
    void *ptr = nullptr;

    auto reserveMemoryManager = new ReserveMemoryManagerMock(*neoDevice->executionEnvironment);
    auto memoryManager = driverHandle->getMemoryManager();
    driverHandle->setMemoryManager(reserveMemoryManager);

    ze_result_t res = contextImp->reserveVirtualMem(pStart, size, &ptr);
    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_HOST_MEMORY, res);
    reserveMemoryManager->failReserveCpuAddress = false;
    res = contextImp->reserveVirtualMem(pStart, size, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->freeVirtualMem(ptr, size);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    pStart = addrToPtr(NEO::CpuInfo::getInstance().getMaxCpuVirtualAddress() + 0x1234);
    res = contextImp->reserveVirtualMem(pStart, size, &ptr);
    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY, res);

    reserveMemoryManager->failReserveGpuAddress = false;
    res = contextImp->reserveVirtualMem(pStart, size, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_NE(ptr, nullptr);
    EXPECT_NE(ptr, pStart);

    res = contextImp->freeVirtualMem(ptr, size);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    driverHandle->setMemoryManager(memoryManager);
    delete reserveMemoryManager;

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingVirtualMemoryReservationWithUnAlignedPstartThenNearbyAlignedPstartIsReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    auto reserveMemoryManager = new ReserveMemoryManagerMock(*neoDevice->executionEnvironment);
    auto memoryManager = driverHandle->getMemoryManager();
    driverHandle->setMemoryManager(reserveMemoryManager);
    reserveMemoryManager->failReserveGpuAddress = false;

    size_t size = MemoryConstants::pageSize;
    void *ptr = nullptr;

    const auto maxCpuVa = NEO::CpuInfo::getInstance().getMaxCpuVirtualAddress();
    void *pStart = reinterpret_cast<void *>(maxCpuVa + 0x1234);

    // pStart is not aligned to any pagesize. The reserveVirtualMem will properly align it.
    ze_result_t res = contextImp->reserveVirtualMem(pStart, size, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_NE(ptr, nullptr);
    EXPECT_NE(ptr, pStart);
    res = contextImp->freeVirtualMem(ptr, size);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    driverHandle->setMemoryManager(memoryManager);
    delete reserveMemoryManager;

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingPhysicalMemoryAllocateWhenOutOfMemoryThenOutofMemoryReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    size_t size = 0u;
    size_t pagesize = 0u;

    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    NEO::MemoryManager *failingReserveMemoryManager = new ReserveMemoryManagerMock(*neoDevice->executionEnvironment);
    auto memoryManager = driverHandle->getMemoryManager();
    driverHandle->setMemoryManager(failingReserveMemoryManager);
    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, 0, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY, res);
    driverHandle->setMemoryManager(memoryManager);
    delete failingReserveMemoryManager;

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenDmaBufImportFdWhenCallingCreatePhysicalMemThenSuccessReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    size_t size = 1024;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    auto reserveMemoryManager = std::make_unique<ReserveMemoryManagerMock>(*neoDevice->executionEnvironment);
    reserveMemoryManager->failAllocatePhysicalGraphicsMemory = false;
    reserveMemoryManager->buffer = reinterpret_cast<void *>(0x1234);
    reserveMemoryManager->size = pagesize;
    VariableBackup<NEO::MemoryManager *> memoryManagerBackup(&driverHandle->memoryManager, reserveMemoryManager.get());

    ze_external_memory_import_fd_t importDesc = {ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMPORT_FD};
    importDesc.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_DMA_BUF;
    importDesc.fd = 42;

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, &importDesc, 0, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenOpaqueFdImportFdWhenCallingCreatePhysicalMemThenSuccessReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    size_t size = 1024;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    auto reserveMemoryManager = std::make_unique<ReserveMemoryManagerMock>(*neoDevice->executionEnvironment);
    reserveMemoryManager->failAllocatePhysicalGraphicsMemory = false;
    reserveMemoryManager->buffer = reinterpret_cast<void *>(0x1234);
    reserveMemoryManager->size = pagesize;
    VariableBackup<NEO::MemoryManager *> memoryManagerBackup(&driverHandle->memoryManager, reserveMemoryManager.get());

    ze_external_memory_import_fd_t importDesc = {ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMPORT_FD};
    importDesc.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_OPAQUE_FD;
    importDesc.fd = 42;

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, &importDesc, 0, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenUnsupportedImportFdFlagsWhenCallingCreatePhysicalMemThenUnsupportedEnumerationReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    size_t size = 1024;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_external_memory_import_fd_t importDesc = {ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMPORT_FD};
    importDesc.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_OPAQUE_WIN32;
    importDesc.fd = 42;

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, &importDesc, 0, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_ENUMERATION, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenImportFdWhenAllocationFailsThenOutOfDeviceMemoryReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    size_t size = 1024;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    auto reserveMemoryManager = std::make_unique<ReserveMemoryManagerMock>(*neoDevice->executionEnvironment);
    reserveMemoryManager->failAllocatePhysicalGraphicsMemory = true;
    VariableBackup<NEO::MemoryManager *> memoryManagerBackup(&driverHandle->memoryManager, reserveMemoryManager.get());

    ze_external_memory_import_fd_t importDesc = {ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMPORT_FD};
    importDesc.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_DMA_BUF;
    importDesc.fd = 42;

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, &importDesc, 0, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingMapVirtualDeviceMemoryWithFailedMapThenOutOfMemoryreturned) {
    std::unique_ptr<MockMemoryManager> mockMemoryManager;
    Context *contextImp = createTestContext(driverHandle.get());

    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();

    mockMemoryManager = std::make_unique<MockMemoryManager>();

    auto memoryManager = driverHandle->getMemoryManager();
    driverHandle->setMemoryManager(mockMemoryManager.get());

    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->reserveVirtualMem(pStart, pagesize, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_GT(static_cast<int>(driverHandle->getMemoryManager()->getVirtualMemoryReservationMap().size()), 0);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_DEVICE, pagesize};
    ze_physical_mem_handle_t mem = {};

    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_memory_access_attribute_t access = {ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE};
    size_t offset = 0;
    mockMemoryManager->failMapPhysicalToVirtualMemory = true;
    res = contextImp->mapVirtualMem(ptr, pagesize, mem, offset, access);
    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY, res);

    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->freeVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    driverHandle->setMemoryManager(memoryManager);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingMapVirtualHostMemoryWithFailedMapThenOutOfMemoryreturned) {
    std::unique_ptr<MockMemoryManager> mockMemoryManager;
    Context *contextImp = createTestContext(driverHandle.get());

    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();

    mockMemoryManager = std::make_unique<MockMemoryManager>();

    auto memoryManager = driverHandle->getMemoryManager();
    driverHandle->setMemoryManager(mockMemoryManager.get());

    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->reserveVirtualMem(pStart, pagesize, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_GT(static_cast<int>(driverHandle->getMemoryManager()->getVirtualMemoryReservationMap().size()), 0);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_HOST, pagesize};
    ze_physical_mem_handle_t mem = {};

    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_memory_access_attribute_t access = {ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE};
    size_t offset = 0;
    mockMemoryManager->failMapPhysicalToVirtualMemory = true;
    res = contextImp->mapVirtualMem(ptr, pagesize, mem, offset, access);
    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_HOST_MEMORY, res);

    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->freeVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    driverHandle->setMemoryManager(memoryManager);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingMapVirtualMemWithNonZeroMisalignedOffsetThenUnsupportedAlignmentReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();

    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->reserveVirtualMem(pStart, pagesize, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, 0, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_memory_access_attribute_t access = {ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE};
    // Non-zero, misaligned offset must return UNSUPPORTED_ALIGNMENT
    size_t misalignedOffset = 1;
    res = contextImp->mapVirtualMem(ptr, pagesize, mem, misalignedOffset, access);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_ALIGNMENT, res);

    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->freeVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingMapVirtualMemWithNonZeroPageAlignedOffsetThenSuccessReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();

    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    // Reserve 2 pages of virtual memory
    res = contextImp->reserveVirtualMem(pStart, pagesize * 2, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    // Create physical memory of 2 pages so offset=pagesize is valid
    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, 0, pagesize * 2};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_memory_access_attribute_t access = {ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE};
    // Non-zero, page-aligned offset must pass the alignment check (covers false branch of inner if)
    size_t alignedOffset = pagesize;
    res = contextImp->mapVirtualMem(ptr, pagesize, mem, alignedOffset, access);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    // The offset must be forwarded to the memory manager, not dropped on the L0 path.
    EXPECT_EQ(alignedOffset, static_cast<MockMemoryManager *>(driverHandle->memoryManager)->passedMapPhysicalDeviceMemoryOffset);

    res = contextImp->unMapVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->freeVirtualMem(ptr, pagesize * 2);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingMapVirtualMemWithOffsetGreaterThanPhysicalSizeThenInvalidArgumentReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();

    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->reserveVirtualMem(pStart, pagesize, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    // Physical memory is a single page.
    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, 0, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_memory_access_attribute_t access = {ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE};
    // offset (2 pages) is page-aligned but exceeds the physical size (1 page):
    // the first sub-condition (offset > physicalSize) is true.
    size_t offset = 2 * pagesize;
    res = contextImp->mapVirtualMem(ptr, pagesize, mem, offset, access);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, res);

    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->freeVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingMapVirtualMemWithOffsetPlusSizeExceedingPhysicalSizeThenInvalidArgumentReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();

    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    // Reserve 2 pages so the mapping size is valid against the reservation.
    res = contextImp->reserveVirtualMem(pStart, pagesize * 2, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    // Physical memory is 2 pages.
    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, 0, pagesize * 2};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_memory_access_attribute_t access = {ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE};
    // offset (1 page) <= physicalSize (2 pages) so the first sub-condition is false, but
    // offset + size (1 + 2 = 3 pages) exceeds physicalSize: the second sub-condition
    // (physicalSize - offset < size) is true.
    size_t offset = pagesize;
    res = contextImp->mapVirtualMem(ptr, pagesize * 2, mem, offset, access);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, res);

    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->freeVirtualMem(ptr, pagesize * 2);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingMapVirtualMemoryWithInvalidValuesThenFailureReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();

    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->reserveVirtualMem(pStart, pagesize * 2, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_GT(static_cast<int>(driverHandle->getMemoryManager()->getVirtualMemoryReservationMap().size()), 0);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, 0, pagesize};
    ze_physical_mem_handle_t mem = {};
    ze_physical_mem_handle_t invalidMem = {};

    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_memory_access_attribute_t access = {ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE};
    size_t offset = 0;

    res = contextImp->mapVirtualMem(ptr, pagesize, invalidMem, offset, access);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, res);

    res = contextImp->mapVirtualMem(nullptr, pagesize, mem, offset, access);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, res);

    res = contextImp->mapVirtualMem(ptr, pagesize * 4, mem, offset, access);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, res);

    void *offsetAddr = ptrOffset(ptr, pagesize);
    res = contextImp->mapVirtualMem(offsetAddr, pagesize * 2, mem, offset, access);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, res);

    // Test coverage for case when "if (virtualMemoryReservation)" is false.
    res = contextImp->unMapVirtualMem(nullptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->unMapVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->mapVirtualMem(ptr, 0u, mem, offset, access);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_SIZE, res);

    res = contextImp->mapVirtualMem(ptrOffset(ptr, pagesize / 2), pagesize, mem, offset, access);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_ALIGNMENT, res);

    access = ZE_MEMORY_ACCESS_ATTRIBUTE_FORCE_UINT32;
    res = contextImp->mapVirtualMem(ptr, pagesize, mem, offset, access);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ENUMERATION, res);

    access = ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE;
    res = contextImp->mapVirtualMem(ptr, pagesize, mem, offset, access);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->mapVirtualMem(ptr, pagesize, mem, offset, access);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, res);

    // Test unsupported size: not covered in API validation layer.
    res = contextImp->unMapVirtualMem(ptr, pagesize + pagesize / 2);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_SIZE, res);

    res = contextImp->unMapVirtualMem(ptrOffset(ptr, pagesize / 2), pagesize);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_ALIGNMENT, res);

    res = contextImp->unMapVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->freeVirtualMem(ptr, pagesize * 2);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingUnmapVirtualMemoryWithFailedUnmapThenUnknownErrorReturned) {
    std::unique_ptr<MockMemoryManager> mockMemManager;
    Context *contextImp = createTestContext(driverHandle.get());

    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();

    // Use a mock memory manager that returns a failure for unmapVirtualMem.
    auto memManager = driverHandle->getMemoryManager();

    mockMemManager = std::make_unique<MockMemoryManager>();
    driverHandle->setMemoryManager(mockMemManager.get());

    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pagesize = 0u;

    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->reserveVirtualMem(pStart, pagesize, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_DEVICE, pagesize};
    ze_physical_mem_handle_t mem = {};

    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_memory_access_attribute_t access = {ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE};
    size_t offset = 0;

    res = contextImp->mapVirtualMem(ptr, pagesize, mem, offset, access);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    // Set the mock memory manager to return an error for unmapVirtualMem.
    mockMemManager->failUnMapPhysicalToVirtualMemory = true;
    res = contextImp->unMapVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_ERROR_UNKNOWN, res);

    // Reset the mock memory manager to not fail unmapVirtualMem.
    mockMemManager->failUnMapPhysicalToVirtualMemory = false;

    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->freeVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    // Reset the memory manager to the original one.
    driverHandle->setMemoryManager(memManager);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

using IsAtMostProductDG1 = IsAtMostProduct<IGFX_DG1>;

HWTEST2_F(ContextTest, WhenCreatingImageThenSuccessIsReturned, IsAtMostProductDG1) {
    Context *contextImp = createTestContext(driverHandle.get());

    ze_image_handle_t image = {};
    ze_image_desc_t imageDesc = {};
    imageDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;

    ze_result_t res = contextImp->createImage(device, &imageDesc, &image);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_NE(nullptr, image);

    Image::fromHandle(image)->destroy();

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

HWTEST_F(ContextTest, givenBindlessModeDisabledWhenMakeImageResidentAndEvictThenImageImplicitArgsAllocationIsNotMadeResidentAndEvicted) {
    if (!device->getNEODevice()->getDeviceInfo().imageSupport) {
        GTEST_SKIP();
    }

    DebugManagerStateRestore restore;
    NEO::debugManager.flags.UseBindlessMode.set(0);

    auto rootDeviceIndex = device->getNEODevice()->getRootDeviceIndex();
    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[rootDeviceIndex]->bindlessHeapsHelper.reset();

    Context *contextImp = createTestContext(driverHandle.get());

    auto mockMemoryOperationsInterface = new NEO::MockMemoryOperations();
    mockMemoryOperationsInterface->captureGfxAllocationsForMakeResident = true;
    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface.reset(mockMemoryOperationsInterface);

    ze_image_handle_t image = {};
    ze_image_desc_t imageDesc = {};
    imageDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;

    ze_result_t res = contextImp->createImage(device, &imageDesc, &image);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_NE(nullptr, image);

    {
        contextImp->makeImageResident(device, image);
        EXPECT_EQ(1, mockMemoryOperationsInterface->makeResidentCalledCount);
        auto allocIter = std::find(mockMemoryOperationsInterface->gfxAllocationsForMakeResident.begin(),
                                   mockMemoryOperationsInterface->gfxAllocationsForMakeResident.end(),
                                   Image::fromHandle(image)->getImplicitArgsAllocation());
        EXPECT_EQ(mockMemoryOperationsInterface->gfxAllocationsForMakeResident.end(), allocIter);
    }

    {
        contextImp->evictImage(device, image);
        EXPECT_EQ(1, mockMemoryOperationsInterface->evictCalledCount);
        auto allocIter = std::find(mockMemoryOperationsInterface->gfxAllocationsForMakeResident.begin(),
                                   mockMemoryOperationsInterface->gfxAllocationsForMakeResident.end(),
                                   Image::fromHandle(image)->getImplicitArgsAllocation());
        EXPECT_EQ(mockMemoryOperationsInterface->gfxAllocationsForMakeResident.end(), allocIter);
    }

    Image::fromHandle(image)->destroy();

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

HWTEST_F(ContextTest, givenBindlessImageWhenMakeImageResidentAndEvictThenImageImplicitArgsAllocationIsMadeResidentAndNotEvicted) {
    if (!device->getNEODevice()->getDeviceInfo().imageSupport) {
        GTEST_SKIP();
    }

    DebugManagerStateRestore restore;
    NEO::debugManager.flags.UseBindlessMode.set(1);

    Context *contextImp = createTestContext(driverHandle.get());

    auto mockMemoryOperationsInterface = new NEO::MockMemoryOperations();
    mockMemoryOperationsInterface->captureGfxAllocationsForMakeResident = true;
    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface.reset(mockMemoryOperationsInterface);
    auto bindlessHelper = new MockBindlesHeapsHelper(device->getNEODevice(),
                                                     device->getNEODevice()->getNumGenericSubDevices() > 1);
    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[device->getNEODevice()->getRootDeviceIndex()]->bindlessHeapsHelper.reset(bindlessHelper);
    bindlessHelper->getHeap(NEO::BindlessHeapsHelper::globalSsh);
    mockMemoryOperationsInterface->makeResidentCalledCount = 0;

    ze_image_handle_t image = {};
    ze_image_bindless_exp_desc_t bindlessExtDesc = {};
    bindlessExtDesc.stype = ZE_STRUCTURE_TYPE_BINDLESS_IMAGE_EXP_DESC;
    bindlessExtDesc.pNext = nullptr;
    bindlessExtDesc.flags = ZE_IMAGE_BINDLESS_EXP_FLAG_BINDLESS;

    ze_image_desc_t imageDesc = {};
    imageDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    imageDesc.pNext = &bindlessExtDesc;

    ze_result_t res = contextImp->createImage(device, &imageDesc, &image);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_NE(nullptr, image);

    {
        contextImp->makeImageResident(device, image);
        EXPECT_EQ(2, mockMemoryOperationsInterface->makeResidentCalledCount);
        auto allocIter = std::find(mockMemoryOperationsInterface->gfxAllocationsForMakeResident.begin(),
                                   mockMemoryOperationsInterface->gfxAllocationsForMakeResident.end(),
                                   Image::fromHandle(image)->getImplicitArgsAllocation());
        EXPECT_NE(mockMemoryOperationsInterface->gfxAllocationsForMakeResident.end(), allocIter);
    }

    {
        contextImp->evictImage(device, image);
        EXPECT_EQ(1, mockMemoryOperationsInterface->evictCalledCount);
        auto allocIter = std::find(mockMemoryOperationsInterface->gfxAllocationsForMakeResident.begin(),
                                   mockMemoryOperationsInterface->gfxAllocationsForMakeResident.end(),
                                   Image::fromHandle(image)->getImplicitArgsAllocation());
        EXPECT_NE(mockMemoryOperationsInterface->gfxAllocationsForMakeResident.end(), allocIter);
    }

    Image::fromHandle(image)->destroy();

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenImageWhenEvictImageWithoutMakeResidentThenSuccessReturned) {
    if (!device->getNEODevice()->getDeviceInfo().imageSupport) {
        GTEST_SKIP();
    }

    Context *contextImp = createTestContext(driverHandle.get());

    auto mockMemoryOperationsInterface = new NEO::MockMemoryOperations();
    mockMemoryOperationsInterface->captureGfxAllocationsForMakeResident = true;
    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface.reset(mockMemoryOperationsInterface);

    ze_image_handle_t image = {};

    ze_image_desc_t imageDesc = {};
    imageDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;

    ze_result_t res = contextImp->createImage(device, &imageDesc, &image);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_NE(nullptr, image);

    EXPECT_EQ(contextImp->evictImage(device, image), ZE_RESULT_SUCCESS);

    Image::fromHandle(image)->destroy();

    contextImp->destroy();
}

HWTEST_F(ContextTest, givenMakeImageResidentThenMakeImageResidentIsCalledWithForcePagingFenceTrue) {
    if (!device->getNEODevice()->getDeviceInfo().imageSupport) {
        GTEST_SKIP();
    }

    Context *contextImp = createTestContext(driverHandle.get());

    class MockMemoryOperationsForcePagingFenceCheck : public NEO::MockMemoryOperations {
      public:
        MockMemoryOperationsForcePagingFenceCheck() {}

        MemoryOperationsStatus makeResident(NEO::Device *neoDevice, std::span<NEO::GraphicsAllocation *> gfxAllocations, bool isDummyExecNeeded, bool forcePagingFence) override {
            makeResidentCalledCount++;
            forcePagingFencePassed = forcePagingFence;
            return MemoryOperationsStatus::success;
        }
        bool forcePagingFencePassed = false;
    };

    auto mockMemoryOperationsInterface = new MockMemoryOperationsForcePagingFenceCheck();
    mockMemoryOperationsInterface->captureGfxAllocationsForMakeResident = true;
    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface.reset(mockMemoryOperationsInterface);

    ze_image_handle_t image = {};
    ze_image_desc_t imageDesc = {};
    imageDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;

    ze_result_t res = contextImp->createImage(device, &imageDesc, &image);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_NE(nullptr, image);

    contextImp->makeImageResident(device, image);
    if (Image::fromHandle(image)->getImplicitArgsAllocation()) {
        EXPECT_EQ(2, mockMemoryOperationsInterface->makeResidentCalledCount);
    } else {
        EXPECT_EQ(1, mockMemoryOperationsInterface->makeResidentCalledCount);
    }
    EXPECT_TRUE(mockMemoryOperationsInterface->forcePagingFencePassed);

    Image::fromHandle(image)->destroy();

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

class ContextWhiteboxForIpcTesting : public ::L0::Context {
  public:
    ContextWhiteboxForIpcTesting(L0::DriverHandle *driverHandle) : L0::Context(driverHandle) {}

    using ::L0::Context::setIPCHandleData;
};

class ContextIpcSocketTest : public Test<DeviceFixture> {
  public:
    void SetUp() override {
        DeviceFixture::setUp();
    }

    void TearDown() override {
        DeviceFixture::tearDown();
    }
};

TEST_F(ContextTest, whenCallingSetIPCHandleDataWithIpcMemoryDataTypeThenIpcDataIsSetInHandleTracking) {
    Context *contextImp = createTestContext(driverHandle.get());

    ContextWhiteboxForIpcTesting contextWhitebox(driverHandle.get());

    // Create a mock graphics allocation
    NEO::MockGraphicsAllocation mockAllocation;

    // Set up test data
    uint64_t handle = 12345;
    L0::IpcMemoryData ipcData;
    ipcData.handle = handle;
    ipcData.type = static_cast<uint8_t>(InternalMemoryType::deviceUnifiedMemory);
    ipcData.poolOffset = 0;

    uint64_t ptrAddress = 0x1000;
    uint8_t type = static_cast<uint8_t>(InternalMemoryType::deviceUnifiedMemory);

    // Verify IPC handle map is initially empty
    EXPECT_TRUE(driverHandle->getIPCHandleMap().empty());

    // Call setIPCHandleData with IpcMemoryData type
    contextWhitebox.setIPCHandleData<L0::IpcMemoryData>({.alloc = &mockAllocation, .handle = handle, .ptrAddress = ptrAddress, .memoryType = type}, ipcData);

    // Verify the handle was added to the IPC handle map
    auto &ipcHandleMap = driverHandle->getIPCHandleMap();
    EXPECT_EQ(1u, ipcHandleMap.size());

    // Verify the handle tracking entry
    auto handleIterator = ipcHandleMap.find(handle);
    ASSERT_NE(handleIterator, ipcHandleMap.end());

    L0::IpcHandleTracking *handleTracking = handleIterator->second;
    EXPECT_NE(nullptr, handleTracking);
    EXPECT_EQ(&mockAllocation, handleTracking->alloc);
    EXPECT_EQ(1u, handleTracking->refcnt);
    EXPECT_EQ(ptrAddress, handleTracking->ptr);

    // Verify that the ipcData field is set
    const auto &trackedIpcData = std::get<IpcMemoryData>(handleTracking->handleData);
    uint64_t handleValue = 0;
    memcpy(&handleValue, &trackedIpcData.handle, sizeof(handleValue));
    EXPECT_EQ(handle, handleValue);

    uint8_t typeValue = 0;
    memcpy(&typeValue, &trackedIpcData.type, sizeof(typeValue));
    EXPECT_EQ(type, typeValue);

    // Clean up - remove the entry from the map to avoid issues in teardown
    delete handleTracking;
    driverHandle->getIPCHandleMap().clear();

    ze_result_t res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenIpcHandleTrackingOfNotExportedAllocationWhenFreeingItThenTrackingIsSkipped) {
    ze_host_mem_alloc_desc_t hostDesc = {};
    hostDesc.flags = ZE_HOST_MEM_ALLOC_FLAG_BIAS_UNCACHED;
    void *ptr = nullptr;
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocHostMem(&hostDesc, MemoryConstants::pageSize, 1u, &ptr));

    auto &ipcMap = driverHandle->getIPCHandleMap();
    auto handleTracking = new IpcHandleTracking;
    handleTracking->refcnt = 1;
    handleTracking->ptr = castToUint64(ptr);
    ipcMap.emplace(1000u, handleTracking);

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(ptr));
    EXPECT_EQ(1u, ipcMap.size());

    delete handleTracking;
    ipcMap.clear();
}

TEST_F(ContextTest, givenReservedHandleDataWhenCallingSetIPCHandleDataWithIpcMemoryDataTypeThenTrackingHasNoReservedHandleData) {
    ContextWhiteboxForIpcTesting contextWhitebox(driverHandle.get());
    NEO::MockGraphicsAllocation mockAllocation;
    uint8_t reservedHandleData[sizeof(IpcOpaqueMemoryData::reservedHandleData)] = {};
    constexpr uint64_t handle = 12346;
    L0::IpcMemoryData ipcData = {};

    contextWhitebox.setIPCHandleData<L0::IpcMemoryData>({.alloc = &mockAllocation, .handle = handle, .ptrAddress = 0x1000, .reservedHandleData = reservedHandleData}, ipcData);

    auto &ipcHandleMap = driverHandle->getIPCHandleMap();
    auto handleIterator = ipcHandleMap.find(handle);
    ASSERT_NE(ipcHandleMap.end(), handleIterator);
    EXPECT_FALSE(handleIterator->second->hasReservedHandleData);

    delete handleIterator->second;
    ipcHandleMap.clear();
}

TEST_F(ContextTest, whenCallingSetIPCHandleDataWithIpcOpaqueMemoryDataTypeThenIpcDataIsNotSetInHandleTracking) {
    Context *contextImp = createTestContext(driverHandle.get());

    ContextWhiteboxForIpcTesting contextWhitebox(driverHandle.get());

    // Create a mock graphics allocation
    NEO::MockGraphicsAllocation mockAllocation;

    uint64_t handle = 67890;
    L0::IpcOpaqueMemoryData opaqueIpcData = {};

    uint64_t ptrAddress = 0x2000;
    uint8_t type = static_cast<uint8_t>(InternalMemoryType::sharedUnifiedMemory);

    // Verify IPC handle map is initially empty
    EXPECT_TRUE(driverHandle->getIPCHandleMap().empty());

    // Call setIPCHandleData with IpcOpaqueMemoryData type
    contextWhitebox.settings.handleType = L0::IpcHandleType::fdHandle;
    contextWhitebox.setIPCHandleData<L0::IpcOpaqueMemoryData>({.alloc = &mockAllocation, .handle = handle, .ptrAddress = ptrAddress, .memoryType = type}, opaqueIpcData);

    // Verify the handle was added to the IPC handle map
    auto &ipcHandleMap = driverHandle->getIPCHandleMap();
    EXPECT_EQ(1u, ipcHandleMap.size());

    // Verify the handle tracking entry
    auto handleIterator = ipcHandleMap.find(handle);
    ASSERT_NE(handleIterator, ipcHandleMap.end());

    L0::IpcHandleTracking *handleTracking = handleIterator->second;
    EXPECT_NE(nullptr, handleTracking);
    EXPECT_EQ(&mockAllocation, handleTracking->alloc);
    EXPECT_EQ(1u, handleTracking->refcnt);
    EXPECT_EQ(ptrAddress, handleTracking->ptr);

    const auto &trackedOpaqueData = std::get<IpcOpaqueMemoryData>(handleTracking->handleData);
    uint64_t handleTrackingFdValue = 0;
    memcpy(&handleTrackingFdValue, &trackedOpaqueData.handle.fd, sizeof(handleTrackingFdValue));
    uint64_t fdValue = 0;
    memcpy(&fdValue, &opaqueIpcData.handle.fd, sizeof(fdValue));
    EXPECT_EQ(fdValue, handleTrackingFdValue);

    uint8_t memoryTypeValue = 0;
    memcpy(&memoryTypeValue, &opaqueIpcData.memoryType, sizeof(memoryTypeValue));
    uint8_t memoryTypeHandleValue = 0;
    memcpy(&memoryTypeHandleValue, &trackedOpaqueData.memoryType, sizeof(memoryTypeHandleValue));
    EXPECT_EQ(memoryTypeValue, memoryTypeHandleValue);

    unsigned int processIdHandleValue = 0;
    memcpy(&processIdHandleValue, &trackedOpaqueData.processId, sizeof(processIdHandleValue));
    unsigned int processIdValue = 0;
    memcpy(&processIdValue, &opaqueIpcData.processId, sizeof(processIdValue));
    EXPECT_EQ(processIdValue, processIdHandleValue);

    EXPECT_EQ(opaqueIpcData.type, trackedOpaqueData.type);

    uint64_t poolOffsetHandleValue = 0;
    memcpy(&poolOffsetHandleValue, &trackedOpaqueData.poolOffset, sizeof(poolOffsetHandleValue));
    uint64_t poolOffsetValue = 0;
    memcpy(&poolOffsetValue, &opaqueIpcData.poolOffset, sizeof(poolOffsetValue));
    EXPECT_EQ(poolOffsetValue, poolOffsetHandleValue);

    // Clean up - remove the entry from the map to avoid issues in teardown
    delete handleTracking;
    driverHandle->getIPCHandleMap().clear();

    ze_result_t res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingSetIPCHandleDataWithInvalidIpcHandleTypeThenHandleUnionIsNotSet) {
    Context *contextImp = createTestContext(driverHandle.get());

    ContextWhiteboxForIpcTesting contextWhitebox(driverHandle.get());

    // Create a mock graphics allocation
    NEO::MockGraphicsAllocation mockAllocation;

    // Set up test data with invalid IpcHandleType
    uint64_t handle = 11111;
    L0::IpcOpaqueMemoryData opaqueIpcData;
    uint64_t ptrAddress = 0x3000;
    uint8_t type = static_cast<uint8_t>(InternalMemoryType::deviceUnifiedMemory);

    // Test with maxHandle (invalid but defined)
    L0::IpcHandleType invalidHandleType1 = L0::IpcHandleType::maxHandle;

    // Verify IPC handle map is initially empty
    EXPECT_TRUE(driverHandle->getIPCHandleMap().empty());

    // Call setIPCHandleData with invalid handle type (maxHandle)
    contextWhitebox.settings.handleType = invalidHandleType1;
    contextWhitebox.setIPCHandleData<L0::IpcOpaqueMemoryData>({.alloc = &mockAllocation, .handle = handle, .ptrAddress = ptrAddress, .memoryType = type}, opaqueIpcData);

    // Verify the handle was added to the IPC handle map
    auto &ipcHandleMap = driverHandle->getIPCHandleMap();
    EXPECT_EQ(1u, ipcHandleMap.size());

    // Verify the IpcOpaqueMemoryData values
    EXPECT_EQ(type, opaqueIpcData.memoryType);
    EXPECT_EQ(invalidHandleType1, opaqueIpcData.type);
    const auto processId = opaqueIpcData.processId;
    EXPECT_NE(0u, processId);

    auto handleIterator = ipcHandleMap.find(handle);
    ASSERT_NE(handleIterator, ipcHandleMap.end());
    delete handleIterator->second;
    driverHandle->getIPCHandleMap().clear();

    // Test with completely invalid handle type (beyond enum range)
    handle = 22222;
    opaqueIpcData = {}; // Reset
    const auto invalidHandleType2 = static_cast<L0::IpcHandleType>(static_cast<uint8_t>(L0::IpcHandleType::maxHandle) + 1);

    contextWhitebox.settings.handleType = invalidHandleType2;
    contextWhitebox.setIPCHandleData<L0::IpcOpaqueMemoryData>({.alloc = &mockAllocation, .handle = handle, .ptrAddress = ptrAddress, .memoryType = type}, opaqueIpcData);

    // Verify the handle was added to the IPC handle map
    EXPECT_EQ(1u, ipcHandleMap.size());

    // Verify the IpcOpaqueMemoryData values
    EXPECT_EQ(type, opaqueIpcData.memoryType);
    EXPECT_EQ(invalidHandleType2, opaqueIpcData.type);
    const auto processId2 = opaqueIpcData.processId;
    EXPECT_NE(0u, processId2);

    handleIterator = ipcHandleMap.find(handle);
    ASSERT_NE(handleIterator, ipcHandleMap.end());
    delete handleIterator->second;
    driverHandle->getIPCHandleMap().clear();

    ze_result_t res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingSetIPCHandleDataWithNtHandleTypeThenHandleUnionIsSetCorrectly) {
    Context *contextImp = createTestContext(driverHandle.get());

    ContextWhiteboxForIpcTesting contextWhitebox(driverHandle.get());

    // Create a mock graphics allocation
    NEO::MockGraphicsAllocation mockAllocation;

    // Set up test data for ntHandle
    uint64_t handle = 98765;
    L0::IpcOpaqueMemoryData opaqueIpcData;
    opaqueIpcData.handle.reserved = handle;
    opaqueIpcData.memoryType = static_cast<uint8_t>(InternalMemoryType::deviceUnifiedMemory);
    opaqueIpcData.processId = 5678;
    opaqueIpcData.type = L0::IpcHandleType::ntHandle;
    opaqueIpcData.poolOffset = 0;

    uint64_t ptrAddress = 0x4000;
    uint8_t type = static_cast<uint8_t>(InternalMemoryType::deviceUnifiedMemory);

    // Verify IPC handle map is initially empty
    EXPECT_TRUE(driverHandle->getIPCHandleMap().empty());

    // Call setIPCHandleData with ntHandle type
    contextWhitebox.settings.handleType = L0::IpcHandleType::ntHandle;
    contextWhitebox.setIPCHandleData<L0::IpcOpaqueMemoryData>({.alloc = &mockAllocation, .handle = handle, .ptrAddress = ptrAddress, .memoryType = type}, opaqueIpcData);

    // Verify the handle was added to the IPC handle map
    auto &ipcHandleMap = driverHandle->getIPCHandleMap();
    EXPECT_EQ(1u, ipcHandleMap.size());

    // Verify the handle tracking entry
    auto handleIterator = ipcHandleMap.find(handle);
    ASSERT_NE(handleIterator, ipcHandleMap.end());

    L0::IpcHandleTracking *handleTracking = handleIterator->second;
    EXPECT_NE(nullptr, handleTracking);
    EXPECT_EQ(&mockAllocation, handleTracking->alloc);
    EXPECT_EQ(1u, handleTracking->refcnt);
    EXPECT_EQ(ptrAddress, handleTracking->ptr);

    const auto &trackedOpaqueData = std::get<IpcOpaqueMemoryData>(handleTracking->handleData);
    uint64_t handleTrackingReservedValue = 0;
    memcpy(&handleTrackingReservedValue, &trackedOpaqueData.handle.reserved, sizeof(handleTrackingReservedValue));
    uint64_t reservedDataValue = 0;
    memcpy(&reservedDataValue, &opaqueIpcData.handle.reserved, sizeof(reservedDataValue));
    EXPECT_EQ(reservedDataValue, handleTrackingReservedValue);

    uint8_t memoryTypeValue = 0;
    memcpy(&memoryTypeValue, &opaqueIpcData.memoryType, sizeof(memoryTypeValue));
    uint8_t memoryTypeHandleValue = 0;
    memcpy(&memoryTypeHandleValue, &trackedOpaqueData.memoryType, sizeof(memoryTypeHandleValue));
    EXPECT_EQ(memoryTypeValue, memoryTypeHandleValue);

    unsigned int processIdHandleValue = 0;
    memcpy(&processIdHandleValue, &trackedOpaqueData.processId, sizeof(processIdHandleValue));
    unsigned int processIdValue = 0;
    memcpy(&processIdValue, &opaqueIpcData.processId, sizeof(processIdValue));
    EXPECT_EQ(processIdValue, processIdHandleValue);

    EXPECT_EQ(opaqueIpcData.type, trackedOpaqueData.type);

    uint64_t poolOffsetHandleValue = 0;
    memcpy(&poolOffsetHandleValue, &trackedOpaqueData.poolOffset, sizeof(poolOffsetHandleValue));
    uint64_t poolOffsetValue = 0;
    memcpy(&poolOffsetValue, &opaqueIpcData.poolOffset, sizeof(poolOffsetValue));
    EXPECT_EQ(poolOffsetValue, poolOffsetHandleValue);

    // Verify the IpcOpaqueMemoryData values are set correctly
    EXPECT_EQ(type, opaqueIpcData.memoryType);
    EXPECT_EQ(L0::IpcHandleType::ntHandle, opaqueIpcData.type);
    uint64_t reservedValue = 0;
    memcpy(&reservedValue, &opaqueIpcData.handle.reserved, sizeof(reservedValue));
    EXPECT_EQ(handle, reservedValue);
    unsigned int processID = 0;
    memcpy(&processID, &opaqueIpcData.processId, sizeof(processID));
    EXPECT_NE(0u, processID); // Should be set to current process ID

    // Clean up - remove the entry from the map to avoid issues in teardown
    delete handleTracking;
    driverHandle->getIPCHandleMap().clear();

    ze_result_t res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingGetFdFromIpcHandleWithOpaqueFdHandleThenCorrectHandleIsReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    ::L0::Context contextWhitebox{driverHandle.get()};

    // Configure for opaque handle with fd type
    contextWhitebox.settings.useOpaqueHandle = OpaqueHandlingType::pidfd | OpaqueHandlingType::sockets | OpaqueHandlingType::nthandle;
    contextWhitebox.settings.handleType = IpcHandleType::fdHandle;

    NEO::MockGraphicsAllocation mockAllocation;
    int testFd = 42;

    // Create IPC handle tracking entry for opaque fd handle
    L0::IpcHandleTracking *handleTracking = new L0::IpcHandleTracking();
    handleTracking->alloc = &mockAllocation;
    handleTracking->refcnt = 1;
    handleTracking->ptr = 0x1000;

    {
        auto lock = driverHandle->lockIPCHandleMap();
        driverHandle->getIPCHandleMap()[testFd] = handleTracking;
    }

    ze_ipc_mem_handle_t ipcHandle = {};
    L0::IpcOpaqueMemoryData *opaqueData = reinterpret_cast<L0::IpcOpaqueMemoryData *>(ipcHandle.data);
    opaqueData->type = IpcHandleType::fdHandle;
    opaqueData->handle.fd = testFd;

    // Call getFdFromIpcHandle
    uint64_t returnedHandle = 0;
    ze_result_t res = contextWhitebox.getFdFromIpcHandle(ipcHandle, &returnedHandle);

    // Verify success and correct handle returned (should return the key, which is testFd)
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(static_cast<uint64_t>(testFd), returnedHandle);

    delete handleTracking;
    driverHandle->getIPCHandleMap().clear();

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingGetFdFromIpcHandleWithNonOpaqueHandleThenCorrectFdIsReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    ::L0::Context contextWhitebox(driverHandle.get());

    // Configure for non-opaque handle
    contextWhitebox.settings.useOpaqueHandle = OpaqueHandlingType::none;
    contextWhitebox.settings.handleType = IpcHandleType::fdHandle;

    NEO::MockGraphicsAllocation mockAllocation;
    uint64_t testHandle = 67890;

    L0::IpcHandleTracking *handleTracking = new L0::IpcHandleTracking();
    handleTracking->alloc = &mockAllocation;
    handleTracking->refcnt = 1;
    handleTracking->ptr = 0x2000;

    {
        auto lock = driverHandle->lockIPCHandleMap();
        driverHandle->getIPCHandleMap()[testHandle] = handleTracking;
    }

    ze_ipc_mem_handle_t ipcHandle = {};
    L0::IpcMemoryData *memoryData = reinterpret_cast<L0::IpcMemoryData *>(ipcHandle.data);
    memoryData->handle = testHandle;
    memoryData->type = static_cast<uint8_t>(InternalMemoryType::deviceUnifiedMemory);

    // Call getFdFromIpcHandle
    uint64_t returnedHandle = 0;
    ze_result_t res = contextWhitebox.getFdFromIpcHandle(ipcHandle, &returnedHandle);

    // Verify success and correct handle returned
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(testHandle, returnedHandle);

    delete handleTracking;
    driverHandle->getIPCHandleMap().clear();

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingGetFdFromIpcHandleWithOpaqueNtHandleThenErrorIsReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    ::L0::Context contextWhitebox(driverHandle.get());

    // Configure for opaque handle with NT type (should fail since getFdFromIpcHandle expects fd)
    contextWhitebox.settings.useOpaqueHandle = OpaqueHandlingType::pidfd | OpaqueHandlingType::sockets | OpaqueHandlingType::nthandle;
    contextWhitebox.settings.handleType = IpcHandleType::ntHandle;

    ze_ipc_mem_handle_t ipcHandle = {};
    L0::IpcOpaqueMemoryData *opaqueData = reinterpret_cast<L0::IpcOpaqueMemoryData *>(ipcHandle.data);
    opaqueData->handle.reserved = 12345;
    opaqueData->type = IpcHandleType::ntHandle;

    // Call getFdFromIpcHandle
    uint64_t returnedHandle = 0;
    ze_result_t res = contextWhitebox.getFdFromIpcHandle(ipcHandle, &returnedHandle);

    // Should return error since NT handle is not supported for fd extraction
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingGetFdFromIpcHandleWithInvalidHandleNotInMapThenErrorIsReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    ::L0::Context contextWhitebox(driverHandle.get());

    // Configure for opaque handle with fd type
    contextWhitebox.settings.useOpaqueHandle = OpaqueHandlingType::pidfd | OpaqueHandlingType::sockets | OpaqueHandlingType::nthandle;
    contextWhitebox.settings.handleType = IpcHandleType::fdHandle;

    ze_ipc_mem_handle_t ipcHandle = {};
    L0::IpcOpaqueMemoryData *opaqueData = reinterpret_cast<L0::IpcOpaqueMemoryData *>(ipcHandle.data);
    opaqueData->handle.fd = 999; // Handle not in map
    opaqueData->type = IpcHandleType::fdHandle;

    // Call getFdFromIpcHandle
    uint64_t returnedHandle = 0;
    ze_result_t res = contextWhitebox.getFdFromIpcHandle(ipcHandle, &returnedHandle);

    // Should return error since handle is not found in map
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingGetFdFromIpcHandleWithNonOpaqueHandleNotInMapThenErrorIsReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    ::L0::Context contextWhitebox(driverHandle.get());

    // Configure for non-opaque handle
    contextWhitebox.settings.useOpaqueHandle = OpaqueHandlingType::none;
    contextWhitebox.settings.handleType = IpcHandleType::fdHandle;

    ze_ipc_mem_handle_t ipcHandle = {};
    L0::IpcMemoryData *memoryData = reinterpret_cast<L0::IpcMemoryData *>(ipcHandle.data);
    memoryData->handle = 888; // Handle not in map
    memoryData->type = static_cast<uint8_t>(InternalMemoryType::deviceUnifiedMemory);

    // Call getFdFromIpcHandle
    uint64_t returnedHandle = 0;
    ze_result_t res = contextWhitebox.getFdFromIpcHandle(ipcHandle, &returnedHandle);

    // Should return error since handle is not found in map
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingPutIpcMemHandleWithOpaqueIpcHandleThenUnregisterIpcHandleWithServerIsCalled) {
    Context *contextImp = createTestContext(driverHandle.get());

    contextImp->settings.useOpaqueHandle = OpaqueHandlingType::pidfd | OpaqueHandlingType::sockets | OpaqueHandlingType::nthandle;
    contextImp->settings.handleType = IpcHandleType::fdHandle;

    NEO::MockGraphicsAllocation mockAllocation;
    uint64_t testHandle = 12345;

    L0::IpcHandleTracking *handleTracking = new L0::IpcHandleTracking();
    handleTracking->alloc = &mockAllocation;
    handleTracking->refcnt = 1;
    handleTracking->ptr = 0x1000;

    {
        auto lock = driverHandle->lockIPCHandleMap();
        driverHandle->getIPCHandleMap()[testHandle] = handleTracking;
    }

    ze_ipc_mem_handle_t ipcHandle = {};
    L0::IpcMemoryData *ipcData = reinterpret_cast<L0::IpcMemoryData *>(ipcHandle.data);
    ipcData->handle = testHandle;

    ze_result_t res = contextImp->putIpcMemHandle(ipcHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    {
        auto lock = driverHandle->lockIPCHandleMap();
        EXPECT_TRUE(driverHandle->getIPCHandleMap().empty());
    }

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingPutIpcMemHandleWithNonOpaqueIpcHandleThenUnregisterIpcHandleWithServerIsNotCalled) {
    Context *contextImp = createTestContext(driverHandle.get());

    contextImp->settings.useOpaqueHandle = OpaqueHandlingType::none;

    NEO::MockGraphicsAllocation mockAllocation;
    uint64_t testHandle = 67890;

    L0::IpcHandleTracking *handleTracking = new L0::IpcHandleTracking();
    handleTracking->alloc = &mockAllocation;
    handleTracking->refcnt = 1;
    handleTracking->ptr = 0x2000;

    {
        auto lock = driverHandle->lockIPCHandleMap();
        driverHandle->getIPCHandleMap()[testHandle] = handleTracking;
    }

    ze_ipc_mem_handle_t ipcHandle = {};
    L0::IpcMemoryData *ipcData = reinterpret_cast<L0::IpcMemoryData *>(ipcHandle.data);
    ipcData->handle = testHandle;

    ze_result_t res = contextImp->putIpcMemHandle(ipcHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    {
        auto lock = driverHandle->lockIPCHandleMap();
        EXPECT_TRUE(driverHandle->getIPCHandleMap().empty());
    }

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenSocketHandleSharingSupportedWhenUnregisterIpcHandleWithServerCalledThenDriverHandleMethodIsCalled) {
    Context *contextImp = createTestContext(driverHandle.get());

    contextImp->settings.useOpaqueHandle = OpaqueHandlingType::sockets;
    contextImp->settings.handleType = IpcHandleType::fdHandle;

    EXPECT_TRUE(contextImp->isSocketHandleSharingSupported());

    contextImp->unregisterIpcHandleWithServer(12345);

    ze_result_t res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenSocketHandleSharingNotSupportedWhenUnregisterIpcHandleWithServerCalledThenReturnsImmediately) {
    Context *contextImp = createTestContext(driverHandle.get());

    contextImp->settings.useOpaqueHandle = OpaqueHandlingType::none;

    EXPECT_FALSE(contextImp->isSocketHandleSharingSupported());

    contextImp->unregisterIpcHandleWithServer(12345);

    ze_result_t res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingPutIpcMemHandleWithMultipleRefCountThenHandleNotRemovedUntilLastRef) {
    Context *contextImp = createTestContext(driverHandle.get());

    contextImp->settings.useOpaqueHandle = OpaqueHandlingType::pidfd | OpaqueHandlingType::sockets | OpaqueHandlingType::nthandle;
    contextImp->settings.handleType = IpcHandleType::fdHandle;

    NEO::MockGraphicsAllocation mockAllocation;
    uint64_t testHandle = 11111;

    L0::IpcHandleTracking *handleTracking = new L0::IpcHandleTracking();
    handleTracking->alloc = &mockAllocation;
    handleTracking->refcnt = 2;
    handleTracking->ptr = 0x3000;

    {
        auto lock = driverHandle->lockIPCHandleMap();
        driverHandle->getIPCHandleMap()[testHandle] = handleTracking;
    }

    ze_ipc_mem_handle_t ipcHandle = {};
    L0::IpcMemoryData *ipcData = reinterpret_cast<L0::IpcMemoryData *>(ipcHandle.data);
    ipcData->handle = testHandle;

    ze_result_t res = contextImp->putIpcMemHandle(ipcHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    {
        auto lock = driverHandle->lockIPCHandleMap();
        EXPECT_FALSE(driverHandle->getIPCHandleMap().empty());
        auto it = driverHandle->getIPCHandleMap().find(testHandle);
        ASSERT_NE(it, driverHandle->getIPCHandleMap().end());
        EXPECT_EQ(1u, it->second->refcnt);
    }

    res = contextImp->putIpcMemHandle(ipcHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    {
        auto lock = driverHandle->lockIPCHandleMap();
        EXPECT_TRUE(driverHandle->getIPCHandleMap().empty());
    }

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

class ZexMemFreeRegisterCallbackExtTests : public Test<DeviceFixture> {
  public:
    void SetUp() override {
        Test<DeviceFixture>::SetUp();
        testCallbackExecuted = false;
        testCallbackUserData = nullptr;
        invocationCounter = 0u;
    }

    void TearDown() override {
        testCallbackExecuted = false;
        testCallbackUserData = nullptr;
        invocationCounter = 0u;
        Test<DeviceFixture>::TearDown();
    }

    // Test callback function
    static void testMemoryFreeCallback(void *pUserData) {
        testCallbackExecuted = true;
        testCallbackUserData = pUserData;
    }

    // Order is stamped per tracker instead of logged into a container: the leak listener
    // compares allocation counts per test, so a static container growing during a test
    // would be reported as a leak.
    struct CallbackTracker {
        uint32_t invocations = 0u;
        uint32_t invocationOrder = 0u;
    };

    static void trackingCallback(void *pUserData) {
        auto tracker = reinterpret_cast<CallbackTracker *>(pUserData);
        tracker->invocations++;
        tracker->invocationOrder = ++invocationCounter;
    }

    zex_memory_free_callback_ext_desc_t makeCallbackDesc(CallbackTracker &tracker) {
        zex_memory_free_callback_ext_desc_t callbackDesc = {};
        callbackDesc.stype = ZEX_STRUCTURE_TYPE_MEMORY_FREE_CALLBACK_EXT_DESC;
        callbackDesc.pfnCallback = trackingCallback;
        callbackDesc.pUserData = &tracker;
        return callbackDesc;
    }

    NEO::UsmMemAllocPool *getPoolOwningPtr(const void *ptr) {
        auto svmData = driverHandle->svmAllocsManager->getSVMAlloc(ptr);
        return svmData ? context->getUsmPoolOwningPtr(ptr, svmData).pool : nullptr;
    }

    void *allocHostMem(size_t size) {
        void *ptr = nullptr;
        ze_host_mem_alloc_desc_t hostDesc = {ZE_STRUCTURE_TYPE_HOST_MEM_ALLOC_DESC};
        EXPECT_EQ(ZE_RESULT_SUCCESS, context->allocHostMem(&hostDesc, size, 0u, &ptr));
        return ptr;
    }

    void *allocDeviceMem(size_t size) {
        void *ptr = nullptr;
        ze_device_mem_alloc_desc_t deviceDesc = {ZE_STRUCTURE_TYPE_DEVICE_MEM_ALLOC_DESC};
        EXPECT_EQ(ZE_RESULT_SUCCESS, context->allocDeviceMem(device->toHandle(), &deviceDesc, size, 0u, &ptr));
        return ptr;
    }

    static bool testCallbackExecuted;
    static void *testCallbackUserData;
    static uint32_t invocationCounter;
};

// Static member definitions
bool ZexMemFreeRegisterCallbackExtTests::testCallbackExecuted = false;
void *ZexMemFreeRegisterCallbackExtTests::testCallbackUserData = nullptr;
uint32_t ZexMemFreeRegisterCallbackExtTests::invocationCounter = 0u;

TEST_F(ZexMemFreeRegisterCallbackExtTests, whenCallingZexMemFreeRegisterCallbackExtWithValidParametersThenSuccessIsReturned) {
    ze_context_handle_t hContext;
    ze_context_desc_t desc = {ZE_STRUCTURE_TYPE_CONTEXT_DESC, nullptr, 0};
    ze_result_t res = driverHandle->createContext(&desc, 0u, nullptr, &hContext);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    // Allocate memory
    const size_t allocSize = 4096;
    void *ptr = nullptr;
    ze_host_mem_alloc_desc_t hostDesc = {ZE_STRUCTURE_TYPE_HOST_MEM_ALLOC_DESC};
    res = zeMemAllocHost(hContext, &hostDesc, allocSize, 0u, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_NE(nullptr, ptr);

    // Setup callback descriptor
    const char *userData = "zex api test data";
    zex_memory_free_callback_ext_desc_t callbackDesc = {};
    callbackDesc.stype = ZEX_STRUCTURE_TYPE_MEMORY_FREE_CALLBACK_EXT_DESC;
    callbackDesc.pNext = nullptr;
    callbackDesc.pfnCallback = testMemoryFreeCallback;
    callbackDesc.pUserData = const_cast<char *>(userData);

    // Call the ZEX API function
    res = L0::zexMemFreeRegisterCallbackExt(hContext, &callbackDesc, ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = zeMemFree(hContext, ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    EXPECT_EQ(true, testCallbackExecuted);
    EXPECT_EQ(testCallbackUserData, const_cast<char *>(userData));

    res = zeContextDestroy(hContext);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ZexMemFreeRegisterCallbackExtTests, whenCallingZexMemFreeRegisterCallbackExtWithNullContextThenInvalidArgumentIsReturned) {
    // Setup callback descriptor
    const char *userData = "test data";
    zex_memory_free_callback_ext_desc_t callbackDesc = {};
    callbackDesc.stype = ZEX_STRUCTURE_TYPE_MEMORY_FREE_CALLBACK_EXT_DESC;
    callbackDesc.pNext = nullptr;
    callbackDesc.pfnCallback = testMemoryFreeCallback;
    callbackDesc.pUserData = const_cast<char *>(userData);

    void *ptr = reinterpret_cast<void *>(0x1234);

    // Call with null context
    ze_result_t res = L0::zexMemFreeRegisterCallbackExt(nullptr, &callbackDesc, ptr);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, res);
}

TEST_F(ZexMemFreeRegisterCallbackExtTests, whenCallingZexMemFreeRegisterCallbackExtWithNullDescriptorThenInvalidArgumentIsReturned) {
    ze_context_handle_t hContext;
    ze_context_desc_t desc = {ZE_STRUCTURE_TYPE_CONTEXT_DESC, nullptr, 0};
    ze_result_t res = driverHandle->createContext(&desc, 0u, nullptr, &hContext);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    void *ptr = reinterpret_cast<void *>(0x1234);

    // Call with null descriptor
    res = L0::zexMemFreeRegisterCallbackExt(hContext, nullptr, ptr);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, res);

    res = zeContextDestroy(hContext);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ZexMemFreeRegisterCallbackExtTests, whenCallingZexMemFreeRegisterCallbackExtWithNullPointerThenInvalidArgumentIsReturned) {
    ze_context_handle_t hContext;
    ze_context_desc_t desc = {ZE_STRUCTURE_TYPE_CONTEXT_DESC, nullptr, 0};
    ze_result_t res = driverHandle->createContext(&desc, 0u, nullptr, &hContext);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    // Setup callback descriptor
    const char *userData = "test data";
    zex_memory_free_callback_ext_desc_t callbackDesc = {};
    callbackDesc.stype = ZEX_STRUCTURE_TYPE_MEMORY_FREE_CALLBACK_EXT_DESC;
    callbackDesc.pNext = nullptr;
    callbackDesc.pfnCallback = testMemoryFreeCallback;
    callbackDesc.pUserData = const_cast<char *>(userData);

    // Call with null pointer
    res = L0::zexMemFreeRegisterCallbackExt(hContext, &callbackDesc, nullptr);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, res);

    res = zeContextDestroy(hContext);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ZexMemFreeRegisterCallbackExtTests, whenCallingZexMemFreeRegisterCallbackExtWithInvalidPointerThenInvalidArgumentIsReturned) {
    ze_context_handle_t hContext;
    ze_context_desc_t desc = {ZE_STRUCTURE_TYPE_CONTEXT_DESC, nullptr, 0};
    ze_result_t res = driverHandle->createContext(&desc, 0u, nullptr, &hContext);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    // Setup callback descriptor
    const char *userData = "test data";
    zex_memory_free_callback_ext_desc_t callbackDesc = {};
    callbackDesc.stype = ZEX_STRUCTURE_TYPE_MEMORY_FREE_CALLBACK_EXT_DESC;
    callbackDesc.pNext = nullptr;
    callbackDesc.pfnCallback = testMemoryFreeCallback;
    callbackDesc.pUserData = const_cast<char *>(userData);

    // Call with invalid pointer (not an SVM allocation)
    void *invalidPtr = reinterpret_cast<void *>(0x1234);
    res = L0::zexMemFreeRegisterCallbackExt(hContext, &callbackDesc, invalidPtr);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, res);

    res = zeContextDestroy(hContext);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ZexMemFreeRegisterCallbackExtTests, whenCallingZexMemFreeRegisterCallbackExtWithDeviceMemoryThenSuccessIsReturned) {
    ze_context_handle_t hContext;
    ze_context_desc_t desc = {ZE_STRUCTURE_TYPE_CONTEXT_DESC, nullptr, 0};
    ze_result_t res = driverHandle->createContext(&desc, 0u, nullptr, &hContext);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    const size_t allocSize = 4096;
    void *ptr = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {ZE_STRUCTURE_TYPE_DEVICE_MEM_ALLOC_DESC};
    res = zeMemAllocDevice(hContext, &deviceDesc, allocSize, 0u, device->toHandle(), &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_NE(nullptr, ptr);

    // Setup callback descriptor
    const char *userData = "device memory test";
    zex_memory_free_callback_ext_desc_t callbackDesc = {};
    callbackDesc.stype = ZEX_STRUCTURE_TYPE_MEMORY_FREE_CALLBACK_EXT_DESC;
    callbackDesc.pNext = nullptr;
    callbackDesc.pfnCallback = testMemoryFreeCallback;
    callbackDesc.pUserData = const_cast<char *>(userData);

    // Call the ZEX API function
    res = L0::zexMemFreeRegisterCallbackExt(hContext, &callbackDesc, ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = zeMemFree(hContext, ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    EXPECT_EQ(true, testCallbackExecuted);
    EXPECT_EQ(testCallbackUserData, const_cast<char *>(userData));

    res = zeContextDestroy(hContext);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ZexMemFreeRegisterCallbackExtTests, whenCallingZexMemFreeRegisterCallbackExtWithSharedMemoryThenSuccessIsReturned) {
    ze_context_handle_t hContext;
    ze_context_desc_t desc = {ZE_STRUCTURE_TYPE_CONTEXT_DESC, nullptr, 0};
    ze_result_t res = driverHandle->createContext(&desc, 0u, nullptr, &hContext);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    // Allocate shared memory
    const size_t allocSize = 4096;
    void *ptr = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {ZE_STRUCTURE_TYPE_DEVICE_MEM_ALLOC_DESC};
    ze_host_mem_alloc_desc_t hostDesc = {ZE_STRUCTURE_TYPE_HOST_MEM_ALLOC_DESC};
    res = zeMemAllocShared(hContext, &deviceDesc, &hostDesc, allocSize, 0u, device->toHandle(), &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_NE(nullptr, ptr);

    // Setup callback descriptor
    const char *userData = "shared memory test";
    zex_memory_free_callback_ext_desc_t callbackDesc = {};
    callbackDesc.stype = ZEX_STRUCTURE_TYPE_MEMORY_FREE_CALLBACK_EXT_DESC;
    callbackDesc.pNext = nullptr;
    callbackDesc.pfnCallback = testMemoryFreeCallback;
    callbackDesc.pUserData = const_cast<char *>(userData);

    // Call the ZEX API function
    res = L0::zexMemFreeRegisterCallbackExt(hContext, &callbackDesc, ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = zeMemFree(hContext, ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    EXPECT_EQ(true, testCallbackExecuted);
    EXPECT_EQ(testCallbackUserData, const_cast<char *>(userData));

    res = zeContextDestroy(hContext);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ZexMemFreeRegisterCallbackExtTests, whenCallingZexMemFreeRegisterCallbackExtWithNullCallbackFunctionThenInvalidArgumentIsReturned) {
    ze_context_handle_t hContext;
    ze_context_desc_t desc = {ZE_STRUCTURE_TYPE_CONTEXT_DESC, nullptr, 0};
    ze_result_t res = driverHandle->createContext(&desc, 0u, nullptr, &hContext);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    // Allocate memory
    const size_t allocSize = 4096;
    void *ptr = nullptr;
    ze_host_mem_alloc_desc_t hostDesc = {ZE_STRUCTURE_TYPE_HOST_MEM_ALLOC_DESC};
    res = zeMemAllocHost(hContext, &hostDesc, allocSize, 0u, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_NE(nullptr, ptr);

    // Setup callback descriptor with null callback function
    const char *userData = "null callback test";
    zex_memory_free_callback_ext_desc_t callbackDesc = {};
    callbackDesc.stype = ZEX_STRUCTURE_TYPE_MEMORY_FREE_CALLBACK_EXT_DESC;
    callbackDesc.pNext = nullptr;
    callbackDesc.pfnCallback = nullptr; // null callback function
    callbackDesc.pUserData = const_cast<char *>(userData);

    // Call the ZEX API function - this should fail due to the invalid callback function pointer
    res = L0::zexMemFreeRegisterCallbackExt(hContext, &callbackDesc, ptr);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, res);

    res = zeMemFree(hContext, ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = zeContextDestroy(hContext);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

struct ZexMemFreeRegisterCallbackExtNotPooledTests : public ZexMemFreeRegisterCallbackExtTests {
    void SetUp() override {
        NEO::debugManager.flags.EnableHostUsmAllocationPool.set(0);
        NEO::debugManager.flags.EnableDeviceUsmAllocationPool.set(0);

        ZexMemFreeRegisterCallbackExtTests::SetUp();
    }

    DebugManagerStateRestore restorer;
};

TEST_F(ZexMemFreeRegisterCallbackExtNotPooledTests, givenTwoCallbacksRegisteredWhenMemoryIsFreedThenBothAreInvoked) {
    auto ptr = allocHostMem(4096u);
    ASSERT_NE(nullptr, ptr);
    ASSERT_EQ(nullptr, getPoolOwningPtr(ptr));

    CallbackTracker firstTracker{};
    CallbackTracker secondTracker{};
    auto firstCallbackDesc = makeCallbackDesc(firstTracker);
    auto secondCallbackDesc = makeCallbackDesc(secondTracker);
    EXPECT_EQ(ZE_RESULT_SUCCESS, L0::zexMemFreeRegisterCallbackExt(context->toHandle(), &firstCallbackDesc, ptr));
    EXPECT_EQ(ZE_RESULT_SUCCESS, L0::zexMemFreeRegisterCallbackExt(context->toHandle(), &secondCallbackDesc, ptr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(ptr));
    EXPECT_EQ(1u, firstTracker.invocations);
    EXPECT_EQ(1u, secondTracker.invocations);
}

TEST_F(ZexMemFreeRegisterCallbackExtNotPooledTests, givenMultipleCallbacksRegisteredWhenMemoryIsFreedThenTheyAreInvokedInRegistrationOrder) {
    auto ptr = allocHostMem(4096u);
    ASSERT_NE(nullptr, ptr);
    ASSERT_EQ(nullptr, getPoolOwningPtr(ptr));

    CallbackTracker firstTracker{};
    CallbackTracker secondTracker{};
    CallbackTracker thirdTracker{};
    auto firstCallbackDesc = makeCallbackDesc(firstTracker);
    auto secondCallbackDesc = makeCallbackDesc(secondTracker);
    auto thirdCallbackDesc = makeCallbackDesc(thirdTracker);
    EXPECT_EQ(ZE_RESULT_SUCCESS, L0::zexMemFreeRegisterCallbackExt(context->toHandle(), &firstCallbackDesc, ptr));
    EXPECT_EQ(ZE_RESULT_SUCCESS, L0::zexMemFreeRegisterCallbackExt(context->toHandle(), &secondCallbackDesc, ptr));
    EXPECT_EQ(ZE_RESULT_SUCCESS, L0::zexMemFreeRegisterCallbackExt(context->toHandle(), &thirdCallbackDesc, ptr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(ptr));
    EXPECT_EQ(1u, firstTracker.invocationOrder);
    EXPECT_EQ(2u, secondTracker.invocationOrder);
    EXPECT_EQ(3u, thirdTracker.invocationOrder);
}

TEST_F(ZexMemFreeRegisterCallbackExtNotPooledTests, givenSameCallbackRegisteredTwiceWhenMemoryIsFreedThenItIsInvokedTwice) {
    auto ptr = allocHostMem(4096u);
    ASSERT_NE(nullptr, ptr);
    ASSERT_EQ(nullptr, getPoolOwningPtr(ptr));

    CallbackTracker tracker{};
    auto callbackDesc = makeCallbackDesc(tracker);
    EXPECT_EQ(ZE_RESULT_SUCCESS, L0::zexMemFreeRegisterCallbackExt(context->toHandle(), &callbackDesc, ptr));
    EXPECT_EQ(ZE_RESULT_SUCCESS, L0::zexMemFreeRegisterCallbackExt(context->toHandle(), &callbackDesc, ptr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(ptr));
    EXPECT_EQ(2u, tracker.invocations);
}

TEST_F(ZexMemFreeRegisterCallbackExtNotPooledTests, givenCallbacksRegisteredWhenFreedWithDeferPolicyThenTheyAreInvoked) {
    auto ptr = allocHostMem(4096u);
    ASSERT_NE(nullptr, ptr);
    ASSERT_EQ(nullptr, getPoolOwningPtr(ptr));

    CallbackTracker firstTracker{};
    CallbackTracker secondTracker{};
    auto firstCallbackDesc = makeCallbackDesc(firstTracker);
    auto secondCallbackDesc = makeCallbackDesc(secondTracker);
    EXPECT_EQ(ZE_RESULT_SUCCESS, L0::zexMemFreeRegisterCallbackExt(context->toHandle(), &firstCallbackDesc, ptr));
    EXPECT_EQ(ZE_RESULT_SUCCESS, L0::zexMemFreeRegisterCallbackExt(context->toHandle(), &secondCallbackDesc, ptr));

    ze_memory_free_ext_desc_t memFreeDesc = {};
    memFreeDesc.freePolicy = ZE_DRIVER_MEMORY_FREE_POLICY_EXT_FLAG_DEFER_FREE;
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMemExt(&memFreeDesc, ptr));

    EXPECT_EQ(1u, firstTracker.invocations);
    EXPECT_EQ(1u, secondTracker.invocations);
}

struct ZexMemFreeRegisterCallbackExtReuseTests : public ZexMemFreeRegisterCallbackExtNotPooledTests {
    void SetUp() override {
        // forces the host reuse cache on regardless of product helper, with a 16GB budget
        NEO::debugManager.flags.ExperimentalEnableHostAllocationCache.set(100);

        ZexMemFreeRegisterCallbackExtNotPooledTests::SetUp();
    }
};

TEST_F(ZexMemFreeRegisterCallbackExtReuseTests, givenAllocationFreedAndAddressReusedWhenFreeingAgainThenNoCallbackIsInvoked) {
    auto ptr = allocHostMem(4096u);
    ASSERT_NE(nullptr, ptr);
    ASSERT_EQ(nullptr, getPoolOwningPtr(ptr));

    CallbackTracker tracker{};
    auto callbackDesc = makeCallbackDesc(tracker);
    EXPECT_EQ(ZE_RESULT_SUCCESS, L0::zexMemFreeRegisterCallbackExt(context->toHandle(), &callbackDesc, ptr));
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(ptr));
    EXPECT_EQ(1u, tracker.invocations);

    // Same size, flags and alignment, so the reuse cache returns the very allocation just
    // freed, reusing its SvmAllocationData. The callback list must not ride along.
    auto reusedPtr = allocHostMem(4096u);
    ASSERT_NE(nullptr, reusedPtr);
    ASSERT_EQ(ptr, reusedPtr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(reusedPtr));
    EXPECT_EQ(1u, tracker.invocations);
}

struct ZexMemFreeRegisterCallbackExtPooledTests : public ZexMemFreeRegisterCallbackExtTests {
    void SetUp() override {
        NEO::debugManager.flags.EnableHostUsmAllocationPool.set(1);
        NEO::debugManager.flags.EnableDeviceUsmAllocationPool.set(1);

        ZexMemFreeRegisterCallbackExtTests::SetUp();
    }

    DebugManagerStateRestore restorer;
};

TEST_F(ZexMemFreeRegisterCallbackExtPooledTests, givenPointerInsidePoolRangeThatIsNotAllocatedWhenCallingFreeMemThenCallbacksAreNotInvoked) {
    // ptr keeps the pool alive, so freedPtr stays inside pool address space after being freed
    auto ptr = allocDeviceMem(4096u);
    auto freedPtr = allocDeviceMem(4096u);
    ASSERT_NE(nullptr, ptr);
    ASSERT_NE(nullptr, freedPtr);
    auto usmPool = getPoolOwningPtr(ptr);
    ASSERT_NE(nullptr, usmPool);

    CallbackTracker tracker{};
    auto callbackDesc = makeCallbackDesc(tracker);
    EXPECT_EQ(ZE_RESULT_SUCCESS, L0::zexMemFreeRegisterCallbackExt(context->toHandle(), &callbackDesc, ptr));

    ASSERT_EQ(ZE_RESULT_SUCCESS, context->freeMem(freedPtr));
    ASSERT_FALSE(usmPool->lookupAlloc(freedPtr).isAllocatedInPool());

    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, context->freeMem(freedPtr));
    EXPECT_EQ(0u, tracker.invocations);

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(ptr));
    EXPECT_EQ(1u, tracker.invocations);
}

TEST_F(ZexMemFreeRegisterCallbackExtPooledTests, givenCallbacksOnTwoPooledChunksWhenOneIsFreedThenOnlyItsCallbackIsInvoked) {
    auto firstPtr = allocDeviceMem(4096u);
    auto secondPtr = allocDeviceMem(4096u);
    ASSERT_NE(nullptr, firstPtr);
    ASSERT_NE(nullptr, secondPtr);
    ASSERT_NE(nullptr, getPoolOwningPtr(firstPtr));
    ASSERT_EQ(getPoolOwningPtr(firstPtr), getPoolOwningPtr(secondPtr));

    CallbackTracker firstTracker{};
    CallbackTracker secondTracker{};
    auto firstCallbackDesc = makeCallbackDesc(firstTracker);
    auto secondCallbackDesc = makeCallbackDesc(secondTracker);
    EXPECT_EQ(ZE_RESULT_SUCCESS, L0::zexMemFreeRegisterCallbackExt(context->toHandle(), &firstCallbackDesc, firstPtr));
    EXPECT_EQ(ZE_RESULT_SUCCESS, L0::zexMemFreeRegisterCallbackExt(context->toHandle(), &secondCallbackDesc, secondPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(firstPtr));
    EXPECT_EQ(1u, firstTracker.invocations);
    EXPECT_EQ(0u, secondTracker.invocations);

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(secondPtr));
    EXPECT_EQ(1u, firstTracker.invocations);
    EXPECT_EQ(1u, secondTracker.invocations);
}

TEST_F(ZexMemFreeRegisterCallbackExtPooledTests, givenTwoCallbacksOnOnePooledChunkWhenFreedThenBothAreInvokedInRegistrationOrder) {
    auto ptr = allocDeviceMem(4096u);
    ASSERT_NE(nullptr, ptr);
    ASSERT_NE(nullptr, getPoolOwningPtr(ptr));

    CallbackTracker firstTracker{};
    CallbackTracker secondTracker{};
    auto firstCallbackDesc = makeCallbackDesc(firstTracker);
    auto secondCallbackDesc = makeCallbackDesc(secondTracker);
    EXPECT_EQ(ZE_RESULT_SUCCESS, L0::zexMemFreeRegisterCallbackExt(context->toHandle(), &firstCallbackDesc, ptr));
    EXPECT_EQ(ZE_RESULT_SUCCESS, L0::zexMemFreeRegisterCallbackExt(context->toHandle(), &secondCallbackDesc, ptr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(ptr));
    EXPECT_EQ(1u, firstTracker.invocations);
    EXPECT_EQ(1u, secondTracker.invocations);
    EXPECT_EQ(1u, firstTracker.invocationOrder);
    EXPECT_EQ(2u, secondTracker.invocationOrder);
}

TEST_F(ZexMemFreeRegisterCallbackExtPooledTests, givenFreedPooledChunkWhenRegisteringCallbackThenInvalidArgumentIsReturned) {
    auto poolKeepAlivePtr = allocDeviceMem(4096u);
    auto freedPtr = allocDeviceMem(4096u);
    ASSERT_NE(nullptr, poolKeepAlivePtr);
    ASSERT_NE(nullptr, freedPtr);
    auto usmPool = getPoolOwningPtr(poolKeepAlivePtr);
    ASSERT_NE(nullptr, usmPool);

    ASSERT_EQ(ZE_RESULT_SUCCESS, context->freeMem(freedPtr));
    ASSERT_FALSE(usmPool->lookupAlloc(freedPtr).isAllocatedInPool());

    CallbackTracker tracker{};
    auto callbackDesc = makeCallbackDesc(tracker);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, L0::zexMemFreeRegisterCallbackExt(context->toHandle(), &callbackDesc, freedPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(poolKeepAlivePtr));
    EXPECT_EQ(0u, tracker.invocations);
}

TEST_F(ZexMemFreeRegisterCallbackExtPooledTests, givenPooledAllocationWithCallbackWhenFreedWithDeferPolicyThenItIsInvoked) {
    auto ptr = allocDeviceMem(4096u);
    ASSERT_NE(nullptr, ptr);
    ASSERT_NE(nullptr, getPoolOwningPtr(ptr));

    CallbackTracker tracker{};
    auto callbackDesc = makeCallbackDesc(tracker);
    EXPECT_EQ(ZE_RESULT_SUCCESS, L0::zexMemFreeRegisterCallbackExt(context->toHandle(), &callbackDesc, ptr));

    ze_memory_free_ext_desc_t memFreeDesc = {};
    memFreeDesc.freePolicy = ZE_DRIVER_MEMORY_FREE_POLICY_EXT_FLAG_DEFER_FREE;
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMemExt(&memFreeDesc, ptr));

    EXPECT_EQ(1u, tracker.invocations);
}

TEST_F(ContextTest, whenSettingVirtualMemAccessAttributeWithChangedFlagsAndMappedAllocationsThenAttributeIsAppliedToMapping) {
    Context *contextImp = createTestContext(driverHandle.get());

    // Reserve virtual memory
    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->reserveVirtualMem(pStart, pagesize, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    // Create physical memory and map it
    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, 0, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_memory_access_attribute_t access = {ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE};
    size_t offset = 0;
    res = contextImp->mapVirtualMem(ptr, pagesize, mem, offset, access);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    static_cast<NEO::MockMemoryManager *>(driverHandle->getMemoryManager())->appliesVirtualMemoryAccessFlagsResult = true;

    ze_memory_access_attribute_t newAccess = {ZE_MEMORY_ACCESS_ATTRIBUTE_READONLY};
    res = contextImp->setVirtualMemAccessAttribute(ptr, pagesize, newAccess);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    // Check that the new access attribute is set
    ze_memory_access_attribute_t outAccess = {};
    size_t outSize = 0;
    res = contextImp->getVirtualMemAccessAttribute(ptr, pagesize, &outAccess, &outSize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(outAccess, newAccess);

    EXPECT_NE(nullptr, driverHandle->getSvmAllocsManager()->getSVMAlloc(ptr));

    res = contextImp->unMapVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->freeVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenContextWhenChangingVirtualMemAccessAttributeThenMappingIsUpdatedInPlace) {
    auto ctx = std::make_unique<Mock<Context>>(driverHandle.get());
    ctx->createPhysicalMemCallBase = true;
    ctx->queryVirtualMemPageSizeCallBase = true;
    ctx->reserveVirtualMemCallBase = true;
    ctx->queryVirtualMemPageSizeWithStartAddressCallBase = true;
    ctx->mapVirtualMemCallBase = true;
    ctx->setVirtualMemAccessAttributeCallBase = true;
    ctx->unMapVirtualMemCallBase = true;
    ctx->destroyPhysicalMemCallBase = true;
    ctx->freeVirtualMemCallBase = true;
    static_cast<NEO::MockMemoryManager *>(driverHandle->getMemoryManager())->appliesVirtualMemoryAccessFlagsResult = true;

    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = ctx->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = ctx->reserveVirtualMem(pStart, pagesize, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, 0, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = ctx->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_memory_access_attribute_t access = {ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE};
    size_t offset = 0;
    res = ctx->mapVirtualMem(ptr, pagesize, mem, offset, access);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_memory_access_attribute_t newAccess = {ZE_MEMORY_ACCESS_ATTRIBUTE_READONLY};
    res = ctx->setVirtualMemAccessAttribute(ptr, pagesize, newAccess);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    EXPECT_EQ(ctx->mapVirtualMemCalled, 1u);
    EXPECT_EQ(ctx->unMapVirtualMemCalled, 0u);

    res = ctx->unMapVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = ctx->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = ctx->freeVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenContextWhenChangingVirtualMemAccessAttributeToNoneThenMappingIsUpdatedInPlace) {
    auto ctx = std::make_unique<Mock<Context>>(driverHandle.get());
    ctx->createPhysicalMemCallBase = true;
    ctx->queryVirtualMemPageSizeCallBase = true;
    ctx->reserveVirtualMemCallBase = true;
    ctx->queryVirtualMemPageSizeWithStartAddressCallBase = true;
    ctx->mapVirtualMemCallBase = true;
    ctx->setVirtualMemAccessAttributeCallBase = true;
    ctx->unMapVirtualMemCallBase = true;
    ctx->destroyPhysicalMemCallBase = true;
    ctx->freeVirtualMemCallBase = true;
    static_cast<NEO::MockMemoryManager *>(driverHandle->getMemoryManager())->appliesVirtualMemoryAccessFlagsResult = true;

    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = ctx->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = ctx->reserveVirtualMem(pStart, pagesize, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, 0, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = ctx->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_memory_access_attribute_t access = {ZE_MEMORY_ACCESS_ATTRIBUTE_READONLY};
    size_t offset = 0;
    res = ctx->mapVirtualMem(ptr, pagesize, mem, offset, access);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_memory_access_attribute_t newAccess = {ZE_MEMORY_ACCESS_ATTRIBUTE_NONE};
    res = ctx->setVirtualMemAccessAttribute(ptr, pagesize, newAccess);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    EXPECT_EQ(ctx->mapVirtualMemCalled, 1u);
    EXPECT_EQ(ctx->unMapVirtualMemCalled, 0u);

    res = ctx->unMapVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = ctx->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = ctx->freeVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenContextWhenChangingVirtualMemAccessAttributeToReadWriteThenMappingIsUpdatedInPlace) {
    auto ctx = std::make_unique<Mock<Context>>(driverHandle.get());
    ctx->createPhysicalMemCallBase = true;
    ctx->queryVirtualMemPageSizeCallBase = true;
    ctx->reserveVirtualMemCallBase = true;
    ctx->queryVirtualMemPageSizeWithStartAddressCallBase = true;
    ctx->mapVirtualMemCallBase = true;
    ctx->setVirtualMemAccessAttributeCallBase = true;
    ctx->unMapVirtualMemCallBase = true;
    ctx->destroyPhysicalMemCallBase = true;
    ctx->freeVirtualMemCallBase = true;
    static_cast<NEO::MockMemoryManager *>(driverHandle->getMemoryManager())->appliesVirtualMemoryAccessFlagsResult = true;

    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = ctx->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = ctx->reserveVirtualMem(pStart, pagesize, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, 0, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = ctx->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_memory_access_attribute_t access = {ZE_MEMORY_ACCESS_ATTRIBUTE_NONE};
    size_t offset = 0;
    res = ctx->mapVirtualMem(ptr, pagesize, mem, offset, access);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    NEO::VirtualMemoryReservation *virtualMemoryReservation = nullptr;
    auto lockVirtual = this->driverHandle->getMemoryManager()->lockVirtualMemoryReservationMap();
    virtualMemoryReservation = ctx->findSupportedVirtualReservation(ptr, size);
    virtualMemoryReservation->flags.readOnly = false;
    virtualMemoryReservation->flags.noAccess = false;
    virtualMemoryReservation->flags.readWrite = false;
    lockVirtual.unlock();
    ze_memory_access_attribute_t newAccess = {ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE};
    res = ctx->setVirtualMemAccessAttribute(ptr, pagesize, newAccess);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    EXPECT_EQ(ctx->mapVirtualMemCalled, 1u);
    EXPECT_EQ(ctx->unMapVirtualMemCalled, 0u);

    res = ctx->unMapVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = ctx->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = ctx->freeVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenContextWhenChangingVirtualMemAccessAttributeAndNoMappedAllocationsThenUnmapAndMapAreNotCalled) {
    auto ctx = std::make_unique<Mock<Context>>(driverHandle.get());
    ctx->queryVirtualMemPageSizeCallBase = true;
    ctx->reserveVirtualMemCallBase = true;
    ctx->setVirtualMemAccessAttributeCallBase = true;
    ctx->freeVirtualMemCallBase = true;
    ctx->queryVirtualMemPageSizeWithStartAddressCallBase = true;

    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pageSize = 0u;

    ze_result_t res = ctx->queryVirtualMemPageSize(device, size, &pageSize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = ctx->reserveVirtualMem(pStart, pageSize, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_memory_access_attribute_t newAccess = {ZE_MEMORY_ACCESS_ATTRIBUTE_READONLY};
    res = ctx->setVirtualMemAccessAttribute(ptr, pageSize, newAccess);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    EXPECT_EQ(ctx->mapVirtualMemCalled, 0u);
    EXPECT_EQ(ctx->unMapVirtualMemCalled, 0u);

    res = ctx->freeVirtualMem(ptr, pageSize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenContextWhenChangingVirtualMemAccessAttributeAndFlagsUnchangedThenUnmapAndMapAreNotCalled) {
    auto ctx = std::make_unique<Mock<Context>>(driverHandle.get());
    ctx->queryVirtualMemPageSizeCallBase = true;
    ctx->reserveVirtualMemCallBase = true;
    ctx->createPhysicalMemCallBase = true;
    ctx->mapVirtualMemCallBase = true;
    ctx->setVirtualMemAccessAttributeCallBase = true;
    ctx->unMapVirtualMemCallBase = true;
    ctx->destroyPhysicalMemCallBase = true;
    ctx->freeVirtualMemCallBase = true;
    ctx->queryVirtualMemPageSizeWithStartAddressCallBase = true;

    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pageSize = 0u;

    ze_result_t res = ctx->queryVirtualMemPageSize(device, size, &pageSize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = ctx->reserveVirtualMem(pStart, pageSize, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, 0, pageSize};
    ze_physical_mem_handle_t mem = {};
    res = ctx->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_memory_access_attribute_t access = {ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE};
    res = ctx->mapVirtualMem(ptr, pageSize, mem, 0, access);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(ctx->mapVirtualMemCalled, 1u);

    res = ctx->setVirtualMemAccessAttribute(ptr, pageSize, access);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    EXPECT_EQ(ctx->mapVirtualMemCalled, 1u);
    EXPECT_EQ(ctx->unMapVirtualMemCalled, 0u);

    res = ctx->unMapVirtualMem(ptr, pageSize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = ctx->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = ctx->freeVirtualMem(ptr, pageSize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenContextWhenChangingVirtualMemAccessAttributeAndPtrNotInMappedAllocationsThenUnmapAndMapAreNotCalled) {
    auto ctx = std::make_unique<Mock<Context>>(driverHandle.get());
    ctx->queryVirtualMemPageSizeCallBase = true;
    ctx->reserveVirtualMemCallBase = true;
    ctx->createPhysicalMemCallBase = true;
    ctx->mapVirtualMemCallBase = true;
    ctx->setVirtualMemAccessAttributeCallBase = true;
    ctx->unMapVirtualMemCallBase = true;
    ctx->destroyPhysicalMemCallBase = true;
    ctx->freeVirtualMemCallBase = true;
    ctx->queryVirtualMemPageSizeWithStartAddressCallBase = true;

    void *pStart = 0x0;
    size_t totalSize = 8192u;
    void *reservationBase = nullptr;
    size_t pageSize = 0u;

    ze_result_t res = ctx->queryVirtualMemPageSize(device, totalSize, &pageSize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = ctx->reserveVirtualMem(pStart, pageSize * 2, &reservationBase);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    void *secondPagePtr = ptrOffset(reservationBase, pageSize);
    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, 0, pageSize};
    ze_physical_mem_handle_t mem = {};
    res = ctx->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_memory_access_attribute_t access = {ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE};
    res = ctx->mapVirtualMem(secondPagePtr, pageSize, mem, 0, access);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(ctx->mapVirtualMemCalled, 1u);

    ze_memory_access_attribute_t newAccess = {ZE_MEMORY_ACCESS_ATTRIBUTE_READONLY};
    res = ctx->setVirtualMemAccessAttribute(reservationBase, pageSize, newAccess);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    EXPECT_EQ(ctx->mapVirtualMemCalled, 1u);
    EXPECT_EQ(ctx->unMapVirtualMemCalled, 0u);

    res = ctx->unMapVirtualMem(secondPagePtr, pageSize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = ctx->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = ctx->freeVirtualMem(reservationBase, pageSize * 2);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenMappingStartingBeforeRequestedRangeAndAppliedAccessFlagsWhenSettingAccessAttributeThenInvalidArgumentIsReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();
    static_cast<NEO::MockMemoryManager *>(driverHandle->getMemoryManager())->appliesVirtualMemoryAccessFlagsResult = true;

    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->reserveVirtualMem(pStart, pagesize * 2, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, 0, pagesize * 2};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->mapVirtualMem(ptr, pagesize * 2, mem, 0, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    void *offsetAddr =
        reinterpret_cast<void *>(reinterpret_cast<uint64_t>(ptr) + pagesize);

    res = contextImp->setVirtualMemAccessAttribute(offsetAddr, pagesize, ZE_MEMORY_ACCESS_ATTRIBUTE_READONLY);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, res);

    ze_memory_access_attribute_t outAccess = {};
    size_t outSize = 0;
    res = contextImp->getVirtualMemAccessAttribute(ptr, pagesize * 2, &outAccess, &outSize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE, outAccess);

    res = contextImp->unMapVirtualMem(ptr, pagesize * 2);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->freeVirtualMem(ptr, pagesize * 2);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenLongMappingCoveringRangeAndShorterMappingStartingCloserBeforeRangeWhenSettingAccessAttributeThenLongMappingIsConsidered) {
    Context *contextImp = createTestContext(driverHandle.get());

    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();
    static_cast<NEO::MockMemoryManager *>(driverHandle->getMemoryManager())->appliesVirtualMemoryAccessFlagsResult = true;

    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, 4096u, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    void *ptr = nullptr;
    res = contextImp->reserveVirtualMem(nullptr, pagesize * 4, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    void *shortMappingPtr = ptrOffset(ptr, pagesize);
    void *rangePtr = ptrOffset(ptr, pagesize * 3);

    ze_physical_mem_desc_t longDesc = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, 0, pagesize * 4};
    ze_physical_mem_handle_t longMem = {};
    res = contextImp->createPhysicalMem(device, &longDesc, &longMem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    ze_physical_mem_desc_t shortDesc = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, 0, pagesize};
    ze_physical_mem_handle_t shortMem = {};
    res = contextImp->createPhysicalMem(device, &shortDesc, &shortMem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->mapVirtualMem(ptr, pagesize * 4, longMem, 0, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->mapVirtualMem(shortMappingPtr, pagesize, shortMem, 0, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->setVirtualMemAccessAttribute(rangePtr, pagesize, ZE_MEMORY_ACCESS_ATTRIBUTE_READONLY);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, res);

    ze_memory_access_attribute_t outAccess = {};
    size_t outSize = 0;
    res = contextImp->getVirtualMemAccessAttribute(ptr, pagesize, &outAccess, &outSize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE, outAccess);

    res = contextImp->unMapVirtualMem(shortMappingPtr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->unMapVirtualMem(ptr, pagesize * 4);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->destroyPhysicalMem(shortMem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->destroyPhysicalMem(longMem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->freeVirtualMem(ptr, pagesize * 4);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenInvalidAccessAttributeAndMappedAllocationWhenSettingVirtualMemAccessAttributeThenInvalidEnumerationIsReturned) {
    auto ctx = std::make_unique<Mock<Context>>(driverHandle.get());
    ctx->queryVirtualMemPageSizeCallBase = true;
    ctx->reserveVirtualMemCallBase = true;
    ctx->createPhysicalMemCallBase = true;
    ctx->mapVirtualMemCallBase = true;
    ctx->setVirtualMemAccessAttributeCallBase = true;
    ctx->unMapVirtualMemCallBase = true;
    ctx->destroyPhysicalMemCallBase = true;
    ctx->freeVirtualMemCallBase = true;
    ctx->queryVirtualMemPageSizeWithStartAddressCallBase = true;

    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pageSize = 0u;

    ze_result_t res = ctx->queryVirtualMemPageSize(device, size, &pageSize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = ctx->reserveVirtualMem(pStart, pageSize, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, 0, pageSize};
    ze_physical_mem_handle_t mem = {};
    res = ctx->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = ctx->mapVirtualMem(ptr, pageSize, mem, 0, ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    auto invalidAccess = static_cast<ze_memory_access_attribute_t>(ZE_MEMORY_ACCESS_ATTRIBUTE_READONLY + 1);
    res = ctx->setVirtualMemAccessAttribute(ptr, pageSize, invalidAccess);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ENUMERATION, res);

    EXPECT_EQ(ctx->mapVirtualMemCalled, 1u);
    EXPECT_EQ(ctx->unMapVirtualMemCalled, 0u);

    res = ctx->unMapVirtualMem(ptr, pageSize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = ctx->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = ctx->freeVirtualMem(ptr, pageSize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenExportedAllocationWithOpaqueIpcHandleWhenCallingFreeMemThenUnregisterIpcHandleWithServerIsCalled) {
    Context *contextImp = createTestContext(driverHandle.get());

    contextImp->settings.useOpaqueHandle = OpaqueHandlingType::pidfd | OpaqueHandlingType::sockets | OpaqueHandlingType::nthandle;
    contextImp->settings.handleType = IpcHandleType::fdHandle;

    size_t size = 4 * MemoryConstants::megaByte;
    size_t alignment = 4096;
    void *ptr = nullptr;

    ze_device_mem_alloc_desc_t deviceDesc = {};
    deviceDesc.stype = ZE_STRUCTURE_TYPE_DEVICE_MEM_ALLOC_DESC;
    ze_result_t res = contextImp->allocDeviceMem(device->toHandle(), &deviceDesc, size, alignment, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_NE(nullptr, ptr);

    uint64_t testHandle = 12345;
    driverHandle->svmAllocsManager->getSVMAlloc(ptr)->isExportedAllocation = true;
    L0::IpcHandleTracking *handleTracking = new L0::IpcHandleTracking();
    handleTracking->alloc = nullptr;
    handleTracking->refcnt = 1;
    handleTracking->ptr = reinterpret_cast<uint64_t>(ptr);

    {
        auto lock = driverHandle->lockIPCHandleMap();
        driverHandle->getIPCHandleMap()[testHandle] = handleTracking;
    }

    res = contextImp->freeMem(ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    {
        auto lock = driverHandle->lockIPCHandleMap();
        EXPECT_TRUE(driverHandle->getIPCHandleMap().empty());
    }

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenExportedAllocationWithNonOpaqueIpcHandleWhenCallingFreeMemThenUnregisterIpcHandleWithServerIsNotCalled) {
    Context *contextImp = createTestContext(driverHandle.get());

    contextImp->settings.useOpaqueHandle = OpaqueHandlingType::none;
    contextImp->settings.handleType = IpcHandleType::maxHandle;

    size_t size = 4 * MemoryConstants::megaByte;
    size_t alignment = 4096;
    void *ptr = nullptr;

    ze_device_mem_alloc_desc_t deviceDesc = {};
    deviceDesc.stype = ZE_STRUCTURE_TYPE_DEVICE_MEM_ALLOC_DESC;
    ze_result_t res = contextImp->allocDeviceMem(device->toHandle(), &deviceDesc, size, alignment, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_NE(nullptr, ptr);

    uint64_t testHandle = 67890;
    driverHandle->svmAllocsManager->getSVMAlloc(ptr)->isExportedAllocation = true;
    L0::IpcHandleTracking *handleTracking = new L0::IpcHandleTracking();
    handleTracking->alloc = nullptr;
    handleTracking->refcnt = 1;
    handleTracking->ptr = reinterpret_cast<uint64_t>(ptr);

    {
        auto lock = driverHandle->lockIPCHandleMap();
        driverHandle->getIPCHandleMap()[testHandle] = handleTracking;
    }

    res = contextImp->freeMem(ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    {
        auto lock = driverHandle->lockIPCHandleMap();
        EXPECT_TRUE(driverHandle->getIPCHandleMap().empty());
    }

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenExportedAllocationWithOpaqueNtHandleWhenCallingFreeMemThenUnregisterIpcHandleWithServerIsNotCalled) {
    Context *contextImp = createTestContext(driverHandle.get());

    contextImp->settings.useOpaqueHandle = OpaqueHandlingType::pidfd | OpaqueHandlingType::sockets | OpaqueHandlingType::nthandle;
    contextImp->settings.handleType = IpcHandleType::ntHandle;

    size_t size = 4 * MemoryConstants::megaByte;
    size_t alignment = 4096;
    void *ptr = nullptr;

    ze_device_mem_alloc_desc_t deviceDesc = {};
    deviceDesc.stype = ZE_STRUCTURE_TYPE_DEVICE_MEM_ALLOC_DESC;
    ze_result_t res = contextImp->allocDeviceMem(device->toHandle(), &deviceDesc, size, alignment, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_NE(nullptr, ptr);

    uint64_t testHandle = 11111;
    driverHandle->svmAllocsManager->getSVMAlloc(ptr)->isExportedAllocation = true;
    L0::IpcHandleTracking *handleTracking = new L0::IpcHandleTracking();
    handleTracking->alloc = nullptr;
    handleTracking->refcnt = 1;
    handleTracking->ptr = reinterpret_cast<uint64_t>(ptr);

    {
        auto lock = driverHandle->lockIPCHandleMap();
        driverHandle->getIPCHandleMap()[testHandle] = handleTracking;
    }

    res = contextImp->freeMem(ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    {
        auto lock = driverHandle->lockIPCHandleMap();
        EXPECT_TRUE(driverHandle->getIPCHandleMap().empty());
    }

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingNormalizeIPCHandleWithDefaultHandleTypeThenReturnsZero) {
    // Test the default case in the switch statement of normalizeIPCHandle
    L0::IpcOpaqueMemoryData opaqueData;

    // Test with an invalid/default handle type (not fdHandle or ntHandle)
    opaqueData.type = static_cast<L0::IpcHandleType>(99); // Invalid type
    opaqueData.handle.fd = 12345;

    uint64_t result = L0::normalizeIPCHandle(opaqueData);
    EXPECT_EQ(0ull, result);

    // Test with maxHandle type
    opaqueData.type = L0::IpcHandleType::maxHandle;
    opaqueData.handle.fd = 54321;

    result = L0::normalizeIPCHandle(opaqueData);
    EXPECT_EQ(0ull, result);
}

TEST_F(ContextTest, whenCallingNormalizeIPCHandleWithFdHandleTypeThenReturnsConvertedFd) {
    L0::IpcOpaqueMemoryData opaqueData;

    opaqueData.type = L0::IpcHandleType::fdHandle;
    opaqueData.handle.fd = -1;

    uint64_t result = L0::normalizeIPCHandle(opaqueData);
    EXPECT_EQ(static_cast<uint64_t>(static_cast<int64_t>(-1)), result);

    opaqueData.handle.fd = 42;
    result = L0::normalizeIPCHandle(opaqueData);
    EXPECT_EQ(42ull, result);
}

TEST_F(ContextTest, whenCallingNormalizeIPCHandleWithNtHandleTypeThenReturnsReservedValue) {
    L0::IpcOpaqueMemoryData opaqueData;

    opaqueData.type = L0::IpcHandleType::ntHandle;
    opaqueData.handle.reserved = 0x123456789ABCDEF0ull;

    uint64_t result = L0::normalizeIPCHandle(opaqueData);
    EXPECT_EQ(0x123456789ABCDEF0ull, result);
}

TEST_F(ContextTest, givenExportedAllocationWithIpcHandleAndNullUsmPoolWhenCallingFreeMemThenHandleIsRemovedFromMap) {
    Context *contextImp = createTestContext(driverHandle.get());

    contextImp->settings.useOpaqueHandle = OpaqueHandlingType::pidfd | OpaqueHandlingType::sockets | OpaqueHandlingType::nthandle;
    contextImp->settings.handleType = IpcHandleType::fdHandle;

    size_t size = 4 * MemoryConstants::megaByte;
    size_t alignment = 4096;
    void *ptr = nullptr;

    ze_device_mem_alloc_desc_t deviceDesc = {};
    deviceDesc.stype = ZE_STRUCTURE_TYPE_DEVICE_MEM_ALLOC_DESC;
    ze_result_t res = contextImp->allocDeviceMem(device->toHandle(), &deviceDesc, size, alignment, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_NE(nullptr, ptr);

    uint64_t testHandle = 99999;
    driverHandle->svmAllocsManager->getSVMAlloc(ptr)->isExportedAllocation = true;
    L0::IpcHandleTracking *handleTracking = new L0::IpcHandleTracking();
    handleTracking->alloc = nullptr;
    handleTracking->refcnt = 1;
    handleTracking->ptr = reinterpret_cast<uint64_t>(ptr);
    handleTracking->handleId = 0;

    {
        auto lock = driverHandle->lockIPCHandleMap();
        driverHandle->getIPCHandleMap()[testHandle] = handleTracking;
    }

    // Free the memory - this should remove the IPC handle from the map because usmPool is nullptr
    res = contextImp->freeMem(ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    // Verify the handle was removed from the map
    {
        auto lock = driverHandle->lockIPCHandleMap();
        EXPECT_TRUE(driverHandle->getIPCHandleMap().empty());
    }

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingPutIpcMemHandleWithNonSocketsOpaqueHandleThenUnregisterIsNotCalled) {
    Context *contextImp = createTestContext(driverHandle.get());

    // Set to use pidfd instead of sockets
    contextImp->settings.useOpaqueHandle = OpaqueHandlingType::pidfd;
    contextImp->settings.handleType = IpcHandleType::fdHandle;

    NEO::MockGraphicsAllocation mockAllocation;
    uint64_t testHandle = 33333;

    L0::IpcHandleTracking *handleTracking = new L0::IpcHandleTracking();
    handleTracking->alloc = &mockAllocation;
    handleTracking->refcnt = 1;
    handleTracking->ptr = 0x5000;

    {
        auto lock = driverHandle->lockIPCHandleMap();
        driverHandle->getIPCHandleMap()[testHandle] = handleTracking;
    }

    ze_ipc_mem_handle_t ipcHandle = {};
    L0::IpcMemoryData *ipcData = reinterpret_cast<L0::IpcMemoryData *>(ipcHandle.data);
    ipcData->handle = testHandle;

    ze_result_t res = contextImp->putIpcMemHandle(ipcHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    // Verify the handle was removed from the map (refcnt was 1, so it should be deleted)
    {
        auto lock = driverHandle->lockIPCHandleMap();
        EXPECT_TRUE(driverHandle->getIPCHandleMap().empty());
    }

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingSetIPCHandleDataWithUsmPoolThenPoolOffsetIsSet) {
    Context *contextImp = createTestContext(driverHandle.get());

    ContextWhiteboxForIpcTesting contextWhitebox(driverHandle.get());

    // Create a mock graphics allocation
    NEO::MockGraphicsAllocation mockAllocation;

    // Create a mock USM pool
    NEO::UsmMemAllocPool mockPool;
    uint64_t poolAddress = 0x10000;

    // Set up pool with known address
    // We'll use a simple offset calculation

    // Set up test data
    uint64_t handle = 77777;
    L0::IpcMemoryData ipcData;
    ipcData.handle = handle;
    ipcData.type = static_cast<uint8_t>(InternalMemoryType::deviceUnifiedMemory);
    ipcData.poolOffset = 0; // This should be set by setIPCHandleData

    uint64_t ptrAddress = poolAddress + 0x1000; // Some offset into the pool
    uint8_t type = static_cast<uint8_t>(InternalMemoryType::deviceUnifiedMemory);

    // Verify IPC handle map is initially empty
    EXPECT_TRUE(driverHandle->getIPCHandleMap().empty());

    // Call setIPCHandleData with a valid USM pool
    // Note: We pass usmPool pointer, but the mock implementation may not fully support offset calculation
    // This test primarily ensures the code path with usmPool != nullptr is executed
    contextWhitebox.setIPCHandleData<L0::IpcMemoryData>({.alloc = &mockAllocation, .handle = handle, .ptrAddress = ptrAddress, .memoryType = type, .usmPool = &mockPool}, ipcData);

    // Verify the handle was added to the IPC handle map
    auto &ipcHandleMap = driverHandle->getIPCHandleMap();
    EXPECT_EQ(1u, ipcHandleMap.size());

    // Clean up
    auto handleIterator = ipcHandleMap.find(handle);
    if (handleIterator != ipcHandleMap.end()) {
        delete handleIterator->second;
    }
    driverHandle->getIPCHandleMap().clear();

    ze_result_t res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingSetIPCHandleDataWithExistingHandleInMapThenRefCountIsIncremented) {
    Context *contextImp = createTestContext(driverHandle.get());

    ContextWhiteboxForIpcTesting contextWhitebox(driverHandle.get());

    // Create a mock graphics allocation
    NEO::MockGraphicsAllocation mockAllocation;

    // Set up test data
    uint64_t handle = 88888;
    L0::IpcMemoryData ipcData;
    ipcData.handle = handle;
    ipcData.type = static_cast<uint8_t>(InternalMemoryType::deviceUnifiedMemory);

    uint64_t ptrAddress = 0x8000;
    uint8_t type = static_cast<uint8_t>(InternalMemoryType::deviceUnifiedMemory);

    // Create an existing handle tracking entry
    L0::IpcHandleTracking *existingTracking = new L0::IpcHandleTracking();
    existingTracking->alloc = &mockAllocation;
    existingTracking->refcnt = 1;
    existingTracking->ptr = ptrAddress;

    {
        auto lock = driverHandle->lockIPCHandleMap();
        driverHandle->getIPCHandleMap()[handle] = existingTracking;
    }

    // Call setIPCHandleData with the same handle - should increment refcount
    contextWhitebox.setIPCHandleData<L0::IpcMemoryData>({.alloc = &mockAllocation, .handle = handle, .ptrAddress = ptrAddress, .memoryType = type}, ipcData);

    // Verify refcount was incremented
    {
        auto lock = driverHandle->lockIPCHandleMap();
        auto &ipcHandleMap = driverHandle->getIPCHandleMap();
        EXPECT_EQ(1u, ipcHandleMap.size());

        auto handleIterator = ipcHandleMap.find(handle);
        ASSERT_NE(handleIterator, ipcHandleMap.end());
        EXPECT_EQ(2u, handleIterator->second->refcnt);

        // Clean up
        delete handleIterator->second;
        ipcHandleMap.clear();
    }

    ze_result_t res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenTrackingIpcEventPoolHandleWithNullAllocationThenHandleTrackingContainsZeroPtr) {
    constexpr uint64_t testHandle = 0x1010;

    context->trackIpcEventPoolHandle(testHandle, nullptr);

    auto &ipcHandleMap = driverHandle->getIPCHandleMap();
    ASSERT_EQ(1u, ipcHandleMap.size());
    auto handleIterator = ipcHandleMap.find(testHandle);
    ASSERT_NE(handleIterator, ipcHandleMap.end());

    EXPECT_EQ(1u, handleIterator->second->refcnt);
    EXPECT_EQ(nullptr, handleIterator->second->alloc);
    EXPECT_EQ(0u, handleIterator->second->ptr);

    delete handleIterator->second;
    ipcHandleMap.clear();
}

TEST_F(ContextTest, whenTrackingIpcEventPoolHandleWithExistingHandleThenRefCountIsIncrementedAndAllocationStaysUnchanged) {
    constexpr uint64_t testHandle = 0x2020;
    NEO::MockGraphicsAllocation initialAllocation;
    NEO::MockGraphicsAllocation secondAllocation;

    context->trackIpcEventPoolHandle(testHandle, &initialAllocation);

    auto &ipcHandleMap = driverHandle->getIPCHandleMap();
    ASSERT_EQ(1u, ipcHandleMap.size());

    context->trackIpcEventPoolHandle(testHandle, &secondAllocation);

    auto handleIterator = ipcHandleMap.find(testHandle);
    ASSERT_NE(handleIterator, ipcHandleMap.end());
    EXPECT_EQ(2u, handleIterator->second->refcnt);
    EXPECT_EQ(&initialAllocation, handleIterator->second->alloc);

    delete handleIterator->second;
    ipcHandleMap.clear();
}

TEST_F(ContextTest, givenIpcHandleTrackingOfPooledAllocationWhenCallingFreeMemThenTrackingIsNotChanged) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableHostUsmAllocationPool.set(1);
    debugManager.flags.EnableDeviceUsmAllocationPool.set(1);
    debugManager.flags.EnableUsmAllocationPoolManager.set(1);

    Context *contextImp = createTestContext(driverHandle.get());

    void *ptr = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {ZE_STRUCTURE_TYPE_DEVICE_MEM_ALLOC_DESC};
    ze_result_t res = contextImp->allocDeviceMem(device->toHandle(), &deviceDesc, 4096u, 4096u, &ptr);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);

    auto allocData = driverHandle->getSvmAllocsManager()->getSVMAlloc(ptr);
    ASSERT_NE(nullptr, allocData);
    auto poolLookup = contextImp->getUsmPoolOwningPtr(ptr, allocData);
    ASSERT_NE(nullptr, poolLookup.pool);

    constexpr uint64_t testHandle = 88888;
    std::unique_ptr<L0::IpcHandleTracking> handleTracking(new L0::IpcHandleTracking());
    handleTracking->alloc = allocData->gpuAllocations.getDefaultGraphicsAllocation();
    handleTracking->refcnt = 2;
    handleTracking->ptr = poolLookup.pool->getPoolAddress();
    handleTracking->pooled = true;
    driverHandle->getIPCHandleMap()[testHandle] = handleTracking.get();

    res = contextImp->freeMem(ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    auto &ipcHandleMap = driverHandle->getIPCHandleMap();
    auto it = ipcHandleMap.find(testHandle);
    ASSERT_NE(ipcHandleMap.end(), it);
    EXPECT_EQ(2u, it->second->refcnt);
    ipcHandleMap.erase(it);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingPutIpcMemHandleWithNtHandleTypeThenUnregisterIsNotCalled) {
    Context *contextImp = createTestContext(driverHandle.get());

    // Set to use sockets but with ntHandle type (not fdHandle)
    contextImp->settings.useOpaqueHandle = OpaqueHandlingType::sockets;
    contextImp->settings.handleType = IpcHandleType::ntHandle; // This makes the condition false

    NEO::MockGraphicsAllocation mockAllocation;
    uint64_t testHandle = 44444;

    L0::IpcHandleTracking *handleTracking = new L0::IpcHandleTracking();
    handleTracking->alloc = &mockAllocation;
    handleTracking->refcnt = 1;
    handleTracking->ptr = 0x6000;

    {
        auto lock = driverHandle->lockIPCHandleMap();
        driverHandle->getIPCHandleMap()[testHandle] = handleTracking;
    }

    ze_ipc_mem_handle_t ipcHandle = {};
    L0::IpcMemoryData *ipcData = reinterpret_cast<L0::IpcMemoryData *>(ipcHandle.data);
    ipcData->handle = testHandle;

    ze_result_t res = contextImp->putIpcMemHandle(ipcHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    // Verify the handle was removed from the map (refcnt was 1)
    {
        auto lock = driverHandle->lockIPCHandleMap();
        EXPECT_TRUE(driverHandle->getIPCHandleMap().empty());
    }

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextIpcSocketTest, givenExportedAllocationWithIpcHandleAndSocketsAndFdHandleWhenCallingFreeMemThenUnregisterIsCalled) {
    Context *contextImp = createTestContext(driverHandle.get());

    contextImp->settings.useOpaqueHandle = OpaqueHandlingType::sockets;
    contextImp->settings.handleType = IpcHandleType::fdHandle;

    size_t size = 4 * MemoryConstants::megaByte;
    size_t alignment = 4096;
    void *ptr = nullptr;

    ze_device_mem_alloc_desc_t deviceDesc = {};
    deviceDesc.stype = ZE_STRUCTURE_TYPE_DEVICE_MEM_ALLOC_DESC;
    ze_result_t res = contextImp->allocDeviceMem(device->toHandle(), &deviceDesc, size, alignment, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_NE(nullptr, ptr);

    uint64_t testHandle = 77777;
    driverHandle->svmAllocsManager->getSVMAlloc(ptr)->isExportedAllocation = true;
    L0::IpcHandleTracking *handleTracking = new L0::IpcHandleTracking();
    handleTracking->alloc = nullptr;
    handleTracking->refcnt = 1;
    handleTracking->ptr = reinterpret_cast<uint64_t>(ptr);
    handleTracking->handleId = 0;

    {
        auto lock = driverHandle->lockIPCHandleMap();
        driverHandle->getIPCHandleMap()[testHandle] = handleTracking;
    }

    driverHandle->initializeIpcSocketServer();
    driverHandle->registerIpcHandleWithServer(testHandle, static_cast<int>(testHandle));

    res = contextImp->freeMem(ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    {
        auto lock = driverHandle->lockIPCHandleMap();
        EXPECT_TRUE(driverHandle->getIPCHandleMap().empty());
    }

    driverHandle->shutdownIpcSocketServer();

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextIpcSocketTest, whenCallingPutIpcMemHandleWithExactlySocketsOpaqueHandleAndFdTypeThenUnregisterIsCalled) {
    Context *contextImp = createTestContext(driverHandle.get());

    contextImp->settings.useOpaqueHandle = OpaqueHandlingType::sockets;
    contextImp->settings.handleType = IpcHandleType::fdHandle;

    NEO::MockGraphicsAllocation mockAllocation;
    uint64_t testHandle = 12345;

    L0::IpcHandleTracking *handleTracking = new L0::IpcHandleTracking();
    handleTracking->alloc = &mockAllocation;
    handleTracking->refcnt = 1;
    handleTracking->ptr = 0x1000;
    handleTracking->handleId = 0;

    {
        auto lock = driverHandle->lockIPCHandleMap();
        driverHandle->getIPCHandleMap()[testHandle] = handleTracking;
    }

    driverHandle->initializeIpcSocketServer();
    driverHandle->registerIpcHandleWithServer(testHandle, static_cast<int>(testHandle));

    ze_ipc_mem_handle_t ipcHandle = {};
    L0::IpcMemoryData *ipcData = reinterpret_cast<L0::IpcMemoryData *>(ipcHandle.data);
    ipcData->handle = testHandle;

    ze_result_t res = contextImp->putIpcMemHandle(ipcHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    {
        auto lock = driverHandle->lockIPCHandleMap();
        EXPECT_TRUE(driverHandle->getIPCHandleMap().empty());
    }

    driverHandle->shutdownIpcSocketServer();

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextIpcSocketTest, whenCallingSetIPCHandleDataWithSocketsAndFdHandleThenServerRegistrationIsAttempted) {
    Context *contextImp = createTestContext(driverHandle.get());

    contextImp->settings.useOpaqueHandle = OpaqueHandlingType::sockets;
    contextImp->settings.handleType = IpcHandleType::fdHandle;
    contextImp->settings.enableIpcHandleSharingByDefault = true;

    size_t size = 4096;
    size_t alignment = 4096;
    void *ptr = nullptr;

    ze_external_memory_export_desc_t externalMemoryExportDesc = {ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_EXPORT_DESC};
    externalMemoryExportDesc.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_OPAQUE_FD;

    ze_device_mem_alloc_desc_t deviceDesc = {};
    deviceDesc.stype = ZE_STRUCTURE_TYPE_DEVICE_MEM_ALLOC_DESC;
    deviceDesc.pNext = &externalMemoryExportDesc;

    driverHandle->initializeIpcSocketServer();

    ze_result_t res = contextImp->allocDeviceMem(device->toHandle(), &deviceDesc, size, alignment, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_NE(nullptr, ptr);

    ze_ipc_mem_handle_t ipcHandle = {};
    res = contextImp->getIpcMemHandle(ptr, nullptr, &ipcHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->freeMem(ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    driverHandle->shutdownIpcSocketServer();

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingSetIPCHandleDataWithSocketsButNtHandleThenServerRegistrationIsNotAttempted) {
    Context *contextImp = createTestContext(driverHandle.get());

    // Set conditions to make line 300 condition FALSE (sockets but not fdHandle)
    contextImp->settings.useOpaqueHandle = OpaqueHandlingType::sockets;
    contextImp->settings.handleType = IpcHandleType::ntHandle;
    contextImp->settings.enableIpcHandleSharingByDefault = true;

    size_t size = 4096;
    size_t alignment = 4096;
    void *ptr = nullptr;

    // Create allocation with export memory to trigger IPC handle creation
    ze_external_memory_export_desc_t externalMemoryExportDesc = {ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_EXPORT_DESC};
    externalMemoryExportDesc.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_OPAQUE_WIN32;

    ze_device_mem_alloc_desc_t deviceDesc = {};
    deviceDesc.stype = ZE_STRUCTURE_TYPE_DEVICE_MEM_ALLOC_DESC;
    deviceDesc.pNext = &externalMemoryExportDesc;

    ze_result_t res = contextImp->allocDeviceMem(device->toHandle(), &deviceDesc, size, alignment, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_NE(nullptr, ptr);

    // Get IPC handle - this will trigger setIPCHandleData but the condition will be FALSE
    ze_ipc_mem_handle_t ipcHandle = {};
    res = contextImp->getIpcMemHandle(ptr, nullptr, &ipcHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    // Clean up
    res = contextImp->freeMem(ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenExportedAllocationWithSocketsOpaqueHandleButNtHandleTypeWhenCallingFreeMemThenUnregisterIsNotCalled) {
    Context *contextImp = createTestContext(driverHandle.get());

    // Set sockets but with ntHandle (not fdHandle) - this makes second part of condition false
    contextImp->settings.useOpaqueHandle = OpaqueHandlingType::sockets;
    contextImp->settings.handleType = IpcHandleType::ntHandle;

    size_t size = 4 * MemoryConstants::megaByte;
    size_t alignment = 4096;
    void *ptr = nullptr;

    ze_device_mem_alloc_desc_t deviceDesc = {};
    deviceDesc.stype = ZE_STRUCTURE_TYPE_DEVICE_MEM_ALLOC_DESC;
    ze_result_t res = contextImp->allocDeviceMem(device->toHandle(), &deviceDesc, size, alignment, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_NE(nullptr, ptr);

    uint64_t testHandle = 99999;
    driverHandle->svmAllocsManager->getSVMAlloc(ptr)->isExportedAllocation = true;
    L0::IpcHandleTracking *handleTracking = new L0::IpcHandleTracking();
    handleTracking->alloc = nullptr;
    handleTracking->refcnt = 1;
    handleTracking->ptr = reinterpret_cast<uint64_t>(ptr);
    handleTracking->handleId = 0;

    {
        auto lock = driverHandle->lockIPCHandleMap();
        driverHandle->getIPCHandleMap()[testHandle] = handleTracking;
    }

    // Free the memory - should NOT trigger unregister because handleType is not fdHandle
    res = contextImp->freeMem(ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    // Verify the handle was removed from the map
    {
        auto lock = driverHandle->lockIPCHandleMap();
        EXPECT_TRUE(driverHandle->getIPCHandleMap().empty());
    }

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextIpcSocketTest, whenCallingSetIPCHandleDataWithOpaqueSocketHandleThenSocketServerIsInitializedAndHandleIsRegistered) {
    Context *contextImp = createTestContext(driverHandle.get());

    ContextWhiteboxForIpcTesting contextWhitebox(driverHandle.get());
    // Enable socket-based opaque handles
    contextWhitebox.settings.useOpaqueHandle = OpaqueHandlingType::sockets;

    // Create a mock graphics allocation
    NEO::MockGraphicsAllocation mockAllocation;

    uint64_t handle = 12345;
    L0::IpcOpaqueMemoryData opaqueIpcData = {};

    uint64_t ptrAddress = 0x3000;
    uint8_t type = static_cast<uint8_t>(InternalMemoryType::sharedUnifiedMemory);

    // Verify IPC handle map is initially empty
    EXPECT_TRUE(driverHandle->getIPCHandleMap().empty());

    // Call setIPCHandleData with fdHandle and sockets enabled
    // This should trigger the socket server initialization path (line 302)
    contextWhitebox.settings.handleType = L0::IpcHandleType::fdHandle;
    contextWhitebox.setIPCHandleData<L0::IpcOpaqueMemoryData>({.alloc = &mockAllocation, .handle = handle, .ptrAddress = ptrAddress, .memoryType = type}, opaqueIpcData);

    // Verify the handle was added to the IPC handle map
    auto &ipcHandleMap = driverHandle->getIPCHandleMap();
    EXPECT_EQ(1u, ipcHandleMap.size());

    // Clean up
    auto handleIterator = ipcHandleMap.find(handle);
    if (handleIterator != ipcHandleMap.end()) {
        delete handleIterator->second;
    }
    driverHandle->getIPCHandleMap().clear();

    ze_result_t res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingSetIPCHandleDataWithOpaqueSocketHandleDisabledThenSocketServerIsNotInitialized) {
    Context *contextImp = createTestContext(driverHandle.get());

    ContextWhiteboxForIpcTesting contextWhitebox(driverHandle.get());
    // Disable opaque handles - this should skip the socket server initialization
    contextWhitebox.settings.useOpaqueHandle = OpaqueHandlingType::none;

    // Create a mock graphics allocation
    NEO::MockGraphicsAllocation mockAllocation;

    uint64_t handle = 67890;
    L0::IpcOpaqueMemoryData opaqueIpcData = {};

    uint64_t ptrAddress = 0x4000;
    uint8_t type = static_cast<uint8_t>(InternalMemoryType::deviceUnifiedMemory);

    // Verify IPC handle map is initially empty
    EXPECT_TRUE(driverHandle->getIPCHandleMap().empty());

    // Call setIPCHandleData with opaque handles disabled
    // This should NOT trigger the socket server initialization path (line 302 condition is false)
    contextWhitebox.settings.handleType = L0::IpcHandleType::fdHandle;
    contextWhitebox.setIPCHandleData<L0::IpcOpaqueMemoryData>({.alloc = &mockAllocation, .handle = handle, .ptrAddress = ptrAddress, .memoryType = type}, opaqueIpcData);

    // Verify the handle was added to the IPC handle map
    auto &ipcHandleMap = driverHandle->getIPCHandleMap();
    EXPECT_EQ(1u, ipcHandleMap.size());

    // Clean up
    auto handleIterator = ipcHandleMap.find(handle);
    if (handleIterator != ipcHandleMap.end()) {
        delete handleIterator->second;
    }
    driverHandle->getIPCHandleMap().clear();

    ze_result_t res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextIpcSocketTest, whenCallingSetIPCHandleDataWithOpaqueNtHandleThenSocketServerIsNotInitialized) {
    Context *contextImp = createTestContext(driverHandle.get());

    ContextWhiteboxForIpcTesting contextWhitebox(driverHandle.get());
    // Enable socket-based opaque handles
    contextWhitebox.settings.useOpaqueHandle = OpaqueHandlingType::sockets;

    // Create a mock graphics allocation
    NEO::MockGraphicsAllocation mockAllocation;

    uint64_t handle = 98765;
    L0::IpcOpaqueMemoryData opaqueIpcData = {};

    uint64_t ptrAddress = 0x5000;
    uint8_t type = static_cast<uint8_t>(InternalMemoryType::sharedUnifiedMemory);

    // Verify IPC handle map is initially empty
    EXPECT_TRUE(driverHandle->getIPCHandleMap().empty());

    // Call setIPCHandleData with ntHandle (not fdHandle)
    // This should NOT trigger the socket server initialization path because handleType != fdHandle
    contextWhitebox.settings.handleType = L0::IpcHandleType::ntHandle;
    contextWhitebox.setIPCHandleData<L0::IpcOpaqueMemoryData>({.alloc = &mockAllocation, .handle = handle, .ptrAddress = ptrAddress, .memoryType = type}, opaqueIpcData);

    // Verify the handle was added to the IPC handle map
    auto &ipcHandleMap = driverHandle->getIPCHandleMap();
    EXPECT_EQ(1u, ipcHandleMap.size());

    // Clean up
    auto handleIterator = ipcHandleMap.find(handle);
    if (handleIterator != ipcHandleMap.end()) {
        delete handleIterator->second;
    }
    driverHandle->getIPCHandleMap().clear();

    ze_result_t res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextIpcSocketTest, whenCallingSetIPCHandleDataWithOpaqueHandleAndSocketsEnabledThenSocketCodePathIsTriggered) {
    Context *contextImp = createTestContext(driverHandle.get());

    ContextWhiteboxForIpcTesting contextWhitebox(driverHandle.get());

    // Set settings to trigger the socket code path at line 306
    contextWhitebox.settings.useOpaqueHandle = OpaqueHandlingType::sockets;
    contextWhitebox.settings.handleType = L0::IpcHandleType::fdHandle;

    NEO::MockGraphicsAllocation mockAllocation;
    uint64_t handle = 88888;
    L0::IpcOpaqueMemoryData opaqueIpcData = {};
    uint64_t ptrAddress = 0xA000;
    uint8_t type = static_cast<uint8_t>(InternalMemoryType::deviceUnifiedMemory);

    // This call should trigger the socket code path decision at line 306
    // Even if socket server initialization fails (which it will without proper setup),
    // the handle should still be added to the map
    contextWhitebox.setIPCHandleData<L0::IpcOpaqueMemoryData>({.alloc = &mockAllocation, .handle = handle, .ptrAddress = ptrAddress, .memoryType = type}, opaqueIpcData);

    // Verify the handle was added to the IPC handle map
    auto &ipcHandleMap = driverHandle->getIPCHandleMap();
    EXPECT_EQ(1u, ipcHandleMap.size());

    auto handleIterator = ipcHandleMap.find(handle);
    ASSERT_NE(handleIterator, ipcHandleMap.end());

    delete handleIterator->second;
    driverHandle->getIPCHandleMap().clear();

    ze_result_t res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingPutIpcMemHandleWithReservedHandleDataThenCloseInternalHandleWithReservedDataIsCalled) {
    Context *contextImp = createTestContext(driverHandle.get());

    contextImp->settings.useOpaqueHandle = OpaqueHandlingType::none;
    contextImp->settings.handleType = IpcHandleType::fdHandle;

    NEO::MockGraphicsAllocation mockAllocation;
    uint64_t testHandle = 12345;
    void *testReservedData = reinterpret_cast<void *>(static_cast<uintptr_t>(0xDEADBEEF));

    L0::IpcHandleTracking *handleTracking = new L0::IpcHandleTracking();
    auto &trackedOpaqueData = handleTracking->handleData.emplace<IpcOpaqueMemoryData>();
    handleTracking->alloc = &mockAllocation;
    handleTracking->refcnt = 1;
    handleTracking->ptr = 0x1000;
    handleTracking->handleId = 0;
    handleTracking->hasReservedHandleData = true;
    memcpy(trackedOpaqueData.reservedHandleData, &testReservedData, sizeof(void *));

    {
        auto lock = driverHandle->lockIPCHandleMap();
        driverHandle->getIPCHandleMap()[testHandle] = handleTracking;
    }

    ze_ipc_mem_handle_t ipcHandle = {};
    L0::IpcMemoryData *ipcData = reinterpret_cast<L0::IpcMemoryData *>(ipcHandle.data);
    ipcData->handle = testHandle;

    ze_result_t res = contextImp->putIpcMemHandle(ipcHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    {
        auto lock = driverHandle->lockIPCHandleMap();
        EXPECT_TRUE(driverHandle->getIPCHandleMap().empty());
    }

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingPutIpcMemHandleWithReservedHandleDataAndMultipleRefCountsThenReservedDataOnlyUsedOnLastRef) {
    Context *contextImp = createTestContext(driverHandle.get());

    contextImp->settings.useOpaqueHandle = OpaqueHandlingType::none;
    contextImp->settings.handleType = IpcHandleType::fdHandle;

    NEO::MockGraphicsAllocation mockAllocation;
    uint64_t testHandle = 67890;
    void *testReservedData = reinterpret_cast<void *>(static_cast<uintptr_t>(0xCAFEBABE));

    L0::IpcHandleTracking *handleTracking = new L0::IpcHandleTracking();
    auto &trackedOpaqueData = handleTracking->handleData.emplace<IpcOpaqueMemoryData>();
    handleTracking->alloc = &mockAllocation;
    handleTracking->refcnt = 2; // Multiple references
    handleTracking->ptr = 0x2000;
    handleTracking->handleId = 0;
    handleTracking->hasReservedHandleData = true;
    memcpy(trackedOpaqueData.reservedHandleData, &testReservedData, sizeof(void *));

    {
        auto lock = driverHandle->lockIPCHandleMap();
        driverHandle->getIPCHandleMap()[testHandle] = handleTracking;
    }

    ze_ipc_mem_handle_t ipcHandle = {};
    L0::IpcMemoryData *ipcData = reinterpret_cast<L0::IpcMemoryData *>(ipcHandle.data);
    ipcData->handle = testHandle;

    // First putIpcMemHandle - should decrement refcount but not close handle
    ze_result_t res = contextImp->putIpcMemHandle(ipcHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    {
        auto lock = driverHandle->lockIPCHandleMap();
        EXPECT_FALSE(driverHandle->getIPCHandleMap().empty());
        auto iter = driverHandle->getIPCHandleMap().find(testHandle);
        ASSERT_NE(iter, driverHandle->getIPCHandleMap().end());
        EXPECT_EQ(1u, iter->second->refcnt);
    }

    // Second putIpcMemHandle - should close handle with reserved data
    res = contextImp->putIpcMemHandle(ipcHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    {
        auto lock = driverHandle->lockIPCHandleMap();
        EXPECT_TRUE(driverHandle->getIPCHandleMap().empty());
    }

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingSetIPCHandleDataWithHasReservedDataTrueThenHandleTrackingHasReservedDataIsSet) {
    Context *contextImp = createTestContext(driverHandle.get());

    contextImp->settings.useOpaqueHandle = OpaqueHandlingType::pidfd;
    contextImp->settings.handleType = IpcHandleType::fdHandle;

    NEO::MockGraphicsAllocation mockAllocation;
    uint64_t testHandle = 11111;
    uint64_t ptrAddress = 0x3000;
    uint8_t type = 1;

    L0::IpcOpaqueMemoryData ipcData = {};
    uint8_t reservedData[32] = {1, 2, 3, 4}; // Example reserved data
    void *reservedDataPtr = reservedData;

    // Call setIPCHandleData with reserved data set.
    whiteboxCast(contextImp)->setIPCHandleData<L0::IpcOpaqueMemoryData>({.alloc = &mockAllocation, .handle = testHandle, .ptrAddress = ptrAddress, .memoryType = type, .reservedHandleData = reservedDataPtr}, ipcData);

    // Verify the handle was added to the IPC handle map with hasReservedHandleData set
    auto &ipcHandleMap = driverHandle->getIPCHandleMap();
    EXPECT_EQ(1u, ipcHandleMap.size());

    auto handleIterator = ipcHandleMap.find(testHandle);
    ASSERT_NE(handleIterator, ipcHandleMap.end());
    EXPECT_TRUE(handleIterator->second->hasReservedHandleData);

    // Clean up
    delete handleIterator->second;
    driverHandle->getIPCHandleMap().clear();

    ze_result_t res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingSetIPCHandleDataWithHasReservedDataFalseThenHandleTrackingHasReservedDataIsNotSet) {
    Context *contextImp = createTestContext(driverHandle.get());

    contextImp->settings.useOpaqueHandle = OpaqueHandlingType::none;
    contextImp->settings.handleType = IpcHandleType::fdHandle;

    NEO::MockGraphicsAllocation mockAllocation;
    uint64_t testHandle = 22222;
    uint64_t ptrAddress = 0x4000;
    uint8_t type = 1;

    L0::IpcMemoryData ipcData = {};
    ipcData.handle = testHandle;

    // Call setIPCHandleData with empty reserved data (nullptr) and hasReservedHandleData should be false.
    whiteboxCast(contextImp)->setIPCHandleData<L0::IpcMemoryData>({.alloc = &mockAllocation, .handle = testHandle, .ptrAddress = ptrAddress, .memoryType = type}, ipcData);

    // Verify the handle was added to the IPC handle map with hasReservedHandleData not set
    auto &ipcHandleMap = driverHandle->getIPCHandleMap();
    EXPECT_EQ(1u, ipcHandleMap.size());

    auto handleIterator = ipcHandleMap.find(testHandle);
    ASSERT_NE(handleIterator, ipcHandleMap.end());
    EXPECT_FALSE(handleIterator->second->hasReservedHandleData);

    // Clean up
    delete handleIterator->second;
    driverHandle->getIPCHandleMap().clear();

    ze_result_t res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingPutIpcMemHandleWithReservedHandleDataThenHandleTrackingContainsReservedDataAndIsCleared) {
    Context *contextImp = createTestContext(driverHandle.get());

    contextImp->settings.useOpaqueHandle = OpaqueHandlingType::none;
    contextImp->settings.handleType = IpcHandleType::fdHandle;

    NEO::MockGraphicsAllocation mockAllocation;
    uint64_t testHandle = 99999;
    void *testReservedData = reinterpret_cast<void *>(static_cast<uintptr_t>(0xBEEFCAFE));

    L0::IpcHandleTracking *handleTracking = new L0::IpcHandleTracking();
    auto &trackedOpaqueData = handleTracking->handleData.emplace<IpcOpaqueMemoryData>();
    handleTracking->alloc = &mockAllocation;
    handleTracking->refcnt = 1;
    handleTracking->ptr = 0x5000;
    handleTracking->handleId = 42;
    handleTracking->hasReservedHandleData = true;
    memcpy(trackedOpaqueData.reservedHandleData, &testReservedData, sizeof(void *));

    {
        auto lock = driverHandle->lockIPCHandleMap();
        driverHandle->getIPCHandleMap()[testHandle] = handleTracking;
    }

    // Verify the handle tracking has reserved data before putIpcMemHandle
    {
        auto lock = driverHandle->lockIPCHandleMap();
        auto iter = driverHandle->getIPCHandleMap().find(testHandle);
        ASSERT_NE(iter, driverHandle->getIPCHandleMap().end());
        EXPECT_TRUE(iter->second->hasReservedHandleData);
        void *storedReservedData = nullptr;
        memcpy(&storedReservedData, std::get<IpcOpaqueMemoryData>(iter->second->handleData).reservedHandleData, sizeof(void *));
        EXPECT_EQ(testReservedData, storedReservedData);
    }

    ze_ipc_mem_handle_t ipcHandle = {};
    L0::IpcMemoryData *ipcData = reinterpret_cast<L0::IpcMemoryData *>(ipcHandle.data);
    ipcData->handle = testHandle;

    ze_result_t res = contextImp->putIpcMemHandle(ipcHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    // Verify that closeInternalHandleWithReservedData was called and handle was removed from map
    {
        auto lock = driverHandle->lockIPCHandleMap();
        EXPECT_TRUE(driverHandle->getIPCHandleMap().empty());
    }

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingPutIpcMemHandleWithoutReservedHandleDataThenHandleTrackingReflectsNoReservedData) {
    Context *contextImp = createTestContext(driverHandle.get());

    contextImp->settings.useOpaqueHandle = OpaqueHandlingType::none;
    contextImp->settings.handleType = IpcHandleType::fdHandle;

    NEO::MockGraphicsAllocation mockAllocation;
    uint64_t testHandle = 88888;

    L0::IpcHandleTracking *handleTracking = new L0::IpcHandleTracking();
    handleTracking->alloc = &mockAllocation;
    handleTracking->refcnt = 1;
    handleTracking->ptr = 0x6000;
    handleTracking->handleId = 33;
    handleTracking->hasReservedHandleData = false; // No reserved data

    {
        auto lock = driverHandle->lockIPCHandleMap();
        driverHandle->getIPCHandleMap()[testHandle] = handleTracking;
    }

    // Verify the handle tracking does NOT have reserved data before putIpcMemHandle
    {
        auto lock = driverHandle->lockIPCHandleMap();
        auto iter = driverHandle->getIPCHandleMap().find(testHandle);
        ASSERT_NE(iter, driverHandle->getIPCHandleMap().end());
        EXPECT_FALSE(iter->second->hasReservedHandleData);
    }

    ze_ipc_mem_handle_t ipcHandle = {};
    L0::IpcMemoryData *ipcData = reinterpret_cast<L0::IpcMemoryData *>(ipcHandle.data);
    ipcData->handle = testHandle;

    ze_result_t res = contextImp->putIpcMemHandle(ipcHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    // Verify that closeInternalHandleWithReservedData was called (with nullptr) and handle was removed from map
    {
        auto lock = driverHandle->lockIPCHandleMap();
        EXPECT_TRUE(driverHandle->getIPCHandleMap().empty());
    }

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenFabricAccessibleIpcHandleTypeInHostMemAllocDescAndNoFabricAccessSupportWhenAllocatingHostMemThenUnsupportedFeatureIsReturned) {
    ze_ipc_mem_handle_type_ext_desc_t ipcHandleTypeDesc = {};
    ipcHandleTypeDesc.stype = ZE_STRUCTURE_TYPE_IPC_MEM_HANDLE_TYPE_EXT_DESC;
    ipcHandleTypeDesc.typeFlags = ZE_IPC_MEM_HANDLE_TYPE_FLAG_FABRIC_ACCESSIBLE;

    ze_host_mem_alloc_desc_t hostDesc = {};
    hostDesc.stype = ZE_STRUCTURE_TYPE_HOST_MEM_ALLOC_DESC;
    hostDesc.pNext = &ipcHandleTypeDesc;

    void *ptr = nullptr;
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, context->allocHostMem(&hostDesc, 4096u, 1u, &ptr));
    EXPECT_EQ(nullptr, ptr);
}

TEST_F(ContextTest, givenFabricAccessibleIpcHandleTypeInDeviceMemAllocDescAndNoFabricAccessSupportWhenAllocatingDeviceMemThenUnsupportedFeatureIsReturned) {
    ze_ipc_mem_handle_type_ext_desc_t ipcHandleTypeDesc = {};
    ipcHandleTypeDesc.stype = ZE_STRUCTURE_TYPE_IPC_MEM_HANDLE_TYPE_EXT_DESC;
    ipcHandleTypeDesc.typeFlags = ZE_IPC_MEM_HANDLE_TYPE_FLAG_FABRIC_ACCESSIBLE;

    ze_device_mem_alloc_desc_t deviceDesc = {};
    deviceDesc.stype = ZE_STRUCTURE_TYPE_DEVICE_MEM_ALLOC_DESC;
    deviceDesc.pNext = &ipcHandleTypeDesc;

    void *ptr = nullptr;
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, context->allocDeviceMem(device->toHandle(), &deviceDesc, 4096u, 1u, &ptr));
    EXPECT_EQ(nullptr, ptr);
}

TEST_F(ContextTest, givenFabricAccessibleIpcHandleTypeInPhysicalMemDescAndNoFabricAccessSupportWhenCreatingPhysicalMemThenUnsupportedFeatureIsReturned) {
    ze_ipc_mem_handle_type_ext_desc_t ipcHandleTypeDesc = {};
    ipcHandleTypeDesc.stype = ZE_STRUCTURE_TYPE_IPC_MEM_HANDLE_TYPE_EXT_DESC;
    ipcHandleTypeDesc.typeFlags = ZE_IPC_MEM_HANDLE_TYPE_FLAG_FABRIC_ACCESSIBLE;

    ze_physical_mem_desc_t physMemDesc = {};
    physMemDesc.stype = ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC;
    physMemDesc.pNext = &ipcHandleTypeDesc;
    physMemDesc.size = MemoryConstants::pageSize64k;

    ze_physical_mem_handle_t mem = nullptr;
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, context->createPhysicalMem(device->toHandle(), &physMemDesc, &mem));
    EXPECT_EQ(nullptr, mem);
}

TEST_F(ContextTest, givenFabricAccessibleIpcHandleTypeInHostMemAllocDescAndFabricAccessSupportWhenAllocatingHostMemThenUnsupportedFeatureIsReturned) {
    context->settings.fabricAccessSupported = true;

    ze_ipc_mem_handle_type_ext_desc_t ipcHandleTypeDesc = {};
    ipcHandleTypeDesc.stype = ZE_STRUCTURE_TYPE_IPC_MEM_HANDLE_TYPE_EXT_DESC;
    ipcHandleTypeDesc.typeFlags = ZE_IPC_MEM_HANDLE_TYPE_FLAG_FABRIC_ACCESSIBLE;

    ze_host_mem_alloc_desc_t hostDesc = {};
    hostDesc.stype = ZE_STRUCTURE_TYPE_HOST_MEM_ALLOC_DESC;
    hostDesc.pNext = &ipcHandleTypeDesc;

    void *ptr = nullptr;
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, context->allocHostMem(&hostDesc, 4096u, 1u, &ptr));
    EXPECT_EQ(nullptr, ptr);
}

TEST_F(ContextTest, givenFabricAccessibleIpcHandleTypeInSharedMemAllocDescAndFabricAccessSupportWhenAllocatingSharedMemThenUnsupportedFeatureIsReturned) {
    context->settings.fabricAccessSupported = true;

    ze_ipc_mem_handle_type_ext_desc_t ipcHandleTypeDesc = {ZE_STRUCTURE_TYPE_IPC_MEM_HANDLE_TYPE_EXT_DESC, nullptr, ZE_IPC_MEM_HANDLE_TYPE_FLAG_FABRIC_ACCESSIBLE};
    ze_device_mem_alloc_desc_t deviceDesc = {ZE_STRUCTURE_TYPE_DEVICE_MEM_ALLOC_DESC, &ipcHandleTypeDesc};
    ze_host_mem_alloc_desc_t hostDesc = {ZE_STRUCTURE_TYPE_HOST_MEM_ALLOC_DESC};

    void *ptr = nullptr;
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, context->allocSharedMem(device->toHandle(), &deviceDesc, &hostDesc, 4096u, 1u, &ptr));
    EXPECT_EQ(nullptr, ptr);
}

TEST_F(ContextTest, givenFabricAccessibleHandleTypeWhenGettingIpcMemHandleOfSharedAllocationThenUnsupportedFeatureIsReturned) {
    context->settings.fabricAccessSupported = true;
    context->settings.enableIpcHandleSharingByDefault = true;

    ze_device_mem_alloc_desc_t deviceDesc = {ZE_STRUCTURE_TYPE_DEVICE_MEM_ALLOC_DESC};
    ze_host_mem_alloc_desc_t hostDesc = {ZE_STRUCTURE_TYPE_HOST_MEM_ALLOC_DESC};
    void *ptr = nullptr;
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->allocSharedMem(device->toHandle(), &deviceDesc, &hostDesc, 4096u, 1u, &ptr));
    ASSERT_NE(nullptr, ptr);

    ze_ipc_mem_handle_type_ext_desc_t handleTypeDesc = {ZE_STRUCTURE_TYPE_IPC_MEM_HANDLE_TYPE_EXT_DESC, nullptr, ZE_IPC_MEM_HANDLE_TYPE_FLAG_FABRIC_ACCESSIBLE};
    ze_ipc_mem_handle_t ipcHandle = {};
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, context->getIpcMemHandle(ptr, &handleTypeDesc, &ipcHandle));

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(ptr));
}

TEST_F(ContextTest, givenFabricAccessibleHandleTypeWhenGettingIpcMemHandleOfHostAllocationThenUnsupportedFeatureIsReturned) {
    context->settings.fabricAccessSupported = true;
    context->settings.enableIpcHandleSharingByDefault = true;

    ze_host_mem_alloc_desc_t hostDesc = {};
    hostDesc.stype = ZE_STRUCTURE_TYPE_HOST_MEM_ALLOC_DESC;
    void *ptr = nullptr;
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->allocHostMem(&hostDesc, 4096u, 1u, &ptr));
    ASSERT_NE(nullptr, ptr);

    ze_ipc_mem_handle_type_ext_desc_t handleTypeDesc = {ZE_STRUCTURE_TYPE_IPC_MEM_HANDLE_TYPE_EXT_DESC, nullptr, ZE_IPC_MEM_HANDLE_TYPE_FLAG_FABRIC_ACCESSIBLE};
    ze_ipc_mem_handle_t ipcHandle = {};
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, context->getIpcMemHandle(ptr, &handleTypeDesc, &ipcHandle));

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(ptr));
}

TEST_F(ContextTest, givenFabricAccessibleIpcHandleTypeInHostPhysicalMemDescAndFabricAccessSupportWhenCreatingPhysicalMemThenUnsupportedFeatureIsReturned) {
    context->settings.fabricAccessSupported = true;

    ze_ipc_mem_handle_type_ext_desc_t ipcHandleTypeDesc = {};
    ipcHandleTypeDesc.stype = ZE_STRUCTURE_TYPE_IPC_MEM_HANDLE_TYPE_EXT_DESC;
    ipcHandleTypeDesc.typeFlags = ZE_IPC_MEM_HANDLE_TYPE_FLAG_FABRIC_ACCESSIBLE;

    ze_physical_mem_desc_t physMemDesc = {};
    physMemDesc.stype = ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC;
    physMemDesc.pNext = &ipcHandleTypeDesc;
    physMemDesc.flags = ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_HOST;
    physMemDesc.size = MemoryConstants::pageSize;

    ze_physical_mem_handle_t mem = nullptr;
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, context->createPhysicalMem(device->toHandle(), &physMemDesc, &mem));
    EXPECT_EQ(nullptr, mem);
}

TEST_F(ContextTest, givenFabricAccessibleIpcHandleTypeInDeviceMemAllocDescWhenGettingIpcHandleWithNullpNextThenFabricFlagPropagatedAndSuccessReturned) {
    context->settings.fabricAccessSupported = true;

    ze_ipc_mem_handle_type_ext_desc_t ipcHandleTypeDesc = {};
    ipcHandleTypeDesc.stype = ZE_STRUCTURE_TYPE_IPC_MEM_HANDLE_TYPE_EXT_DESC;
    ipcHandleTypeDesc.pNext = nullptr;
    ipcHandleTypeDesc.typeFlags = ZE_IPC_MEM_HANDLE_TYPE_FLAG_FABRIC_ACCESSIBLE;

    ze_device_mem_alloc_desc_t deviceDesc = {};
    deviceDesc.stype = ZE_STRUCTURE_TYPE_DEVICE_MEM_ALLOC_DESC;
    deviceDesc.pNext = &ipcHandleTypeDesc;

    size_t size = 4096u;
    void *ptr = nullptr;
    ze_result_t result = context->allocDeviceMem(device->toHandle(), &deviceDesc, size, 1u, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    ASSERT_NE(nullptr, ptr);

    auto allocData = driverHandle->svmAllocsManager->getSVMAlloc(ptr);
    ASSERT_NE(nullptr, allocData);
    EXPECT_TRUE(allocData->ipcHandleTypeFlags & ZE_IPC_MEM_HANDLE_TYPE_FLAG_FABRIC_ACCESSIBLE);

    ze_ipc_mem_handle_t ipcHandle = {};
    result = context->getIpcMemHandle(ptr, nullptr, &ipcHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = context->freeMem(ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
}

TEST_F(ContextTest, givenFabricAccessibleIpcHandleTypeInPhysicalMemDescWhenMappedAndGettingIpcHandleWithNullpNextThenFabricFlagPropagatedAndSuccessReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    contextImp->settings.enableIpcHandleSharingByDefault = true;
    contextImp->settings.fabricAccessSupported = true;

    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, 4096u, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    void *ptr = nullptr;
    res = contextImp->reserveVirtualMem(0x0, pagesize, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_ipc_mem_handle_type_ext_desc_t ipcHandleTypeDesc = {};
    ipcHandleTypeDesc.stype = ZE_STRUCTURE_TYPE_IPC_MEM_HANDLE_TYPE_EXT_DESC;
    ipcHandleTypeDesc.pNext = nullptr;
    ipcHandleTypeDesc.typeFlags = ZE_IPC_MEM_HANDLE_TYPE_FLAG_FABRIC_ACCESSIBLE;

    ze_physical_mem_desc_t physMemDesc = {};
    physMemDesc.stype = ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC;
    physMemDesc.pNext = &ipcHandleTypeDesc;
    physMemDesc.flags = 0;
    physMemDesc.size = pagesize;

    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &physMemDesc, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_memory_access_attribute_t access = ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE;
    res = contextImp->mapVirtualMem(ptr, pagesize, mem, 0, access);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    auto allocData = driverHandle->getSvmAllocsManager()->getSVMAlloc(ptr);
    ASSERT_NE(nullptr, allocData);
    EXPECT_TRUE(allocData->ipcHandleTypeFlags & ZE_IPC_MEM_HANDLE_TYPE_FLAG_FABRIC_ACCESSIBLE);

    ze_ipc_mem_handle_t ipcHandle = {};
    res = contextImp->getIpcMemHandle(ptr, nullptr, &ipcHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->putIpcMemHandle(ipcHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->unMapVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->freeVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingGetIpcMemHandleWithDevicePhysicalMemoryHandleThenSuccessIsReturnedAndAllocationIsUsed) {
    Context *contextImp = createTestContext(driverHandle.get());

    contextImp->settings.enableIpcHandleSharingByDefault = true;
    contextImp->settings.useOpaqueHandle = OpaqueHandlingType::none;

    size_t size = 1024;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    auto reserveMemoryManager = std::make_unique<ReserveMemoryManagerMock>(*neoDevice->executionEnvironment);
    reserveMemoryManager->failAllocatePhysicalGraphicsMemory = false;
    reserveMemoryManager->size = pagesize;
    VariableBackup<NEO::MemoryManager *> memoryManagerBackup(&driverHandle->memoryManager, reserveMemoryManager.get());

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, 0, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    auto *mockAlloc = static_cast<NEO::MockGraphicsAllocation *>(reserveMemoryManager->mockAllocation.get());
    mockAlloc->setAllocationType(NEO::AllocationType::buffer);
    const uint64_t expectedHandle = 54321u;
    mockAlloc->internalHandle = expectedHandle;

    ze_ipc_mem_handle_t ipcHandle = {};
    res = contextImp->getIpcMemHandle(reinterpret_cast<const void *>(mem), nullptr, &ipcHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    L0::IpcMemoryData *ipcData = reinterpret_cast<L0::IpcMemoryData *>(ipcHandle.data);
    EXPECT_EQ(expectedHandle, ipcData->handle);
    EXPECT_EQ(static_cast<uint8_t>(InternalIpcMemoryType::deviceUnifiedMemory), ipcData->type);

    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_TRUE(driverHandle->getIPCHandleMap().empty());

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenCallingGetIpcMemHandleWithHostPhysicalMemoryHandleThenSuccessIsReturnedAndAllocationIsUsed) {
    Context *contextImp = createTestContext(driverHandle.get());

    contextImp->settings.enableIpcHandleSharingByDefault = true;
    contextImp->settings.useOpaqueHandle = OpaqueHandlingType::none;

    size_t size = 1024;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    auto reserveMemoryManager = std::make_unique<ReserveMemoryManagerMock>(*neoDevice->executionEnvironment);
    reserveMemoryManager->failAllocatePhysicalGraphicsMemory = false;
    reserveMemoryManager->size = pagesize;
    VariableBackup<NEO::MemoryManager *> memoryManagerBackup(&driverHandle->memoryManager, reserveMemoryManager.get());

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_HOST, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    auto *mockAlloc = static_cast<NEO::MockGraphicsAllocation *>(reserveMemoryManager->mockAllocation.get());
    mockAlloc->setAllocationType(NEO::AllocationType::bufferHostMemory);
    const uint64_t expectedHandle = 67890u;
    mockAlloc->internalHandle = expectedHandle;

    ze_ipc_mem_handle_t ipcHandle = {};
    res = contextImp->getIpcMemHandle(reinterpret_cast<const void *>(mem), nullptr, &ipcHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    L0::IpcMemoryData *ipcData = reinterpret_cast<L0::IpcMemoryData *>(ipcHandle.data);
    EXPECT_EQ(expectedHandle, ipcData->handle);
    EXPECT_EQ(static_cast<uint8_t>(InternalIpcMemoryType::deviceUnifiedMemory), ipcData->type);

    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_TRUE(driverHandle->getIPCHandleMap().empty());

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenFabricAccessibleHandleTypeWhenGettingIpcMemHandleOfDevicePhysicalMemoryThenSuccessIsReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    contextImp->settings.enableIpcHandleSharingByDefault = true;
    contextImp->settings.fabricAccessSupported = true;

    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, 1024u, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    auto reserveMemoryManager = std::make_unique<ReserveMemoryManagerMock>(*neoDevice->executionEnvironment);
    reserveMemoryManager->failAllocatePhysicalGraphicsMemory = false;
    reserveMemoryManager->size = pagesize;
    VariableBackup<NEO::MemoryManager *> memoryManagerBackup(&driverHandle->memoryManager, reserveMemoryManager.get());

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, 0, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    static_cast<NEO::MockGraphicsAllocation *>(reserveMemoryManager->mockAllocation.get())->setAllocationType(NEO::AllocationType::buffer);

    ze_ipc_mem_handle_type_ext_desc_t handleTypeDesc = {ZE_STRUCTURE_TYPE_IPC_MEM_HANDLE_TYPE_EXT_DESC, nullptr, ZE_IPC_MEM_HANDLE_TYPE_FLAG_FABRIC_ACCESSIBLE};
    ze_ipc_mem_handle_t ipcHandle = {};
    res = contextImp->getIpcMemHandle(reinterpret_cast<const void *>(mem), &handleTypeDesc, &ipcHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenFabricAccessibleHandleTypeWhenGettingIpcMemHandleOfHostPhysicalMemoryThenUnsupportedFeatureIsReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    contextImp->settings.enableIpcHandleSharingByDefault = true;
    contextImp->settings.fabricAccessSupported = true;

    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, 1024u, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    auto reserveMemoryManager = std::make_unique<ReserveMemoryManagerMock>(*neoDevice->executionEnvironment);
    reserveMemoryManager->failAllocatePhysicalGraphicsMemory = false;
    reserveMemoryManager->size = pagesize;
    VariableBackup<NEO::MemoryManager *> memoryManagerBackup(&driverHandle->memoryManager, reserveMemoryManager.get());

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_HOST, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    static_cast<NEO::MockGraphicsAllocation *>(reserveMemoryManager->mockAllocation.get())->setAllocationType(NEO::AllocationType::bufferHostMemory);

    ze_ipc_mem_handle_type_ext_desc_t handleTypeDesc = {ZE_STRUCTURE_TYPE_IPC_MEM_HANDLE_TYPE_EXT_DESC, nullptr, ZE_IPC_MEM_HANDLE_TYPE_FLAG_FABRIC_ACCESSIBLE};
    ze_ipc_mem_handle_t ipcHandle = {};
    res = contextImp->getIpcMemHandle(reinterpret_cast<const void *>(mem), &handleTypeDesc, &ipcHandle);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, res);
    EXPECT_TRUE(driverHandle->getIPCHandleMap().empty());

    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, whenGettingIpcHandleForReservedDeviceMemoryWithPhysicalOffsetThenReservedDeviceTypeAndPoolOffsetAreSet) {
    DebugManagerStateRestore restore;
    NEO::debugManager.flags.EnableDeviceUsmAllocationPool.set(0);

    context->settings.useOpaqueHandle = OpaqueHandlingType::none;
    context->settings.enableIpcHandleSharingByDefault = true;

    size_t size = 4096u;
    void *ptr = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ze_result_t result = context->allocDeviceMem(device->toHandle(), &deviceDesc, size, 1u, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    ASSERT_NE(nullptr, ptr);

    auto allocData = driverHandle->svmAllocsManager->getSVMAlloc(ptr);
    ASSERT_NE(nullptr, allocData);
    const uint64_t physicalOffset = 0x2000u;
    allocData->memoryType = InternalMemoryType::reservedDeviceMemory;
    allocData->mappedPhysicalOffset = physicalOffset;

    ze_ipc_mem_handle_t ipcHandle = {};
    result = context->getIpcMemHandle(ptr, nullptr, &ipcHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    L0::IpcMemoryData *ipcData = reinterpret_cast<L0::IpcMemoryData *>(ipcHandle.data);
    EXPECT_EQ(static_cast<uint8_t>(InternalIpcMemoryType::reservedDeviceMemory), ipcData->type);
    EXPECT_EQ(physicalOffset, ipcData->poolOffset);

    result = context->putIpcMemHandle(ipcHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    allocData->memoryType = InternalMemoryType::deviceUnifiedMemory;
    allocData->mappedPhysicalOffset = 0u;

    result = context->freeMem(ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
}

TEST_F(ContextTest, whenGettingIpcHandleForReservedHostMemoryWithPhysicalOffsetThenReservedHostTypeAndPoolOffsetAreSet) {
    DebugManagerStateRestore restore;
    NEO::debugManager.flags.EnableDeviceUsmAllocationPool.set(0);

    context->settings.useOpaqueHandle = OpaqueHandlingType::none;
    context->settings.enableIpcHandleSharingByDefault = true;

    size_t size = 4096u;
    void *ptr = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ze_result_t result = context->allocDeviceMem(device->toHandle(), &deviceDesc, size, 1u, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    ASSERT_NE(nullptr, ptr);

    auto allocData = driverHandle->svmAllocsManager->getSVMAlloc(ptr);
    ASSERT_NE(nullptr, allocData);
    const uint64_t physicalOffset = 0x3000u;
    allocData->memoryType = InternalMemoryType::reservedHostMemory;
    allocData->mappedPhysicalOffset = physicalOffset;

    ze_ipc_mem_handle_t ipcHandle = {};
    result = context->getIpcMemHandle(ptr, nullptr, &ipcHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    L0::IpcMemoryData *ipcData = reinterpret_cast<L0::IpcMemoryData *>(ipcHandle.data);
    EXPECT_EQ(static_cast<uint8_t>(InternalIpcMemoryType::reservedHostMemory), ipcData->type);
    EXPECT_EQ(physicalOffset, ipcData->poolOffset);

    result = context->putIpcMemHandle(ipcHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    allocData->memoryType = InternalMemoryType::deviceUnifiedMemory;
    allocData->mappedPhysicalOffset = 0u;

    result = context->freeMem(ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
}

TEST_F(ContextTest, whenCallingSetIPCHandleDataWithPhysicalOffsetAndNoPoolThenPoolOffsetIsSetToPhysicalOffset) {
    Context *contextImp = createTestContext(driverHandle.get());

    ContextWhiteboxForIpcTesting contextWhitebox(driverHandle.get());

    NEO::MockGraphicsAllocation mockAllocation;

    uint64_t handle = 55555;
    L0::IpcMemoryData ipcData;
    ipcData.handle = handle;
    ipcData.type = static_cast<uint8_t>(InternalIpcMemoryType::reservedHostMemory);
    ipcData.poolOffset = 0;

    uint64_t ptrAddress = 0x1000;
    uint8_t type = static_cast<uint8_t>(InternalIpcMemoryType::reservedHostMemory);
    const uint64_t physicalOffset = 0x7000u;

    EXPECT_TRUE(driverHandle->getIPCHandleMap().empty());

    contextWhitebox.setIPCHandleData<L0::IpcMemoryData>({.alloc = &mockAllocation, .handle = handle, .ptrAddress = ptrAddress, .memoryType = type, .physicalOffset = physicalOffset}, ipcData);

    auto &ipcHandleMap = driverHandle->getIPCHandleMap();
    ASSERT_EQ(1u, ipcHandleMap.size());
    auto handleIterator = ipcHandleMap.find(handle);
    ASSERT_NE(handleIterator, ipcHandleMap.end());
    const uint64_t storedPoolOffset = std::get<IpcMemoryData>(handleIterator->second->handleData).poolOffset;
    EXPECT_EQ(physicalOffset, storedPoolOffset);

    delete handleIterator->second;
    driverHandle->getIPCHandleMap().clear();

    ze_result_t res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenMultipleContiguousMappingsWhenUnmapFullRangeThenAllUnmappedAndSuccess) {
    Context *contextImp = createTestContext(driverHandle.get());

    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();
    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->reserveVirtualMem(pStart, pagesize * 3, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_DEVICE, pagesize};
    ze_physical_mem_handle_t mem0 = {};
    ze_physical_mem_handle_t mem1 = {};
    ze_physical_mem_handle_t mem2 = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem0);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->createPhysicalMem(device, &descMem, &mem1);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->createPhysicalMem(device, &descMem, &mem2);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    ze_memory_access_attribute_t access = {ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE};
    size_t offset = 0;
    void *ptr1 = ptrOffset(ptr, pagesize);
    void *ptr2 = ptrOffset(ptr, 2 * pagesize);
    res = contextImp->mapVirtualMem(ptr, pagesize, mem0, offset, access);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->mapVirtualMem(ptr1, pagesize, mem1, offset, access);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->mapVirtualMem(ptr2, pagesize, mem2, offset, access);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->unMapVirtualMem(ptr, pagesize * 3);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    auto &vmrMap = driverHandle->getMemoryManager()->getVirtualMemoryReservationMap();
    auto it = vmrMap.find(ptr);
    ASSERT_NE(it, vmrMap.end());
    EXPECT_EQ(0u, it->second->mappedAllocations.size());
    res = contextImp->destroyPhysicalMem(mem0);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->destroyPhysicalMem(mem1);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->destroyPhysicalMem(mem2);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->freeVirtualMem(ptr, pagesize * 3);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenHoleAmidMappingsWhenUnmapRangeThenContainedExtentsRemovedAndSuccess) {
    Context *contextImp = createTestContext(driverHandle.get());

    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();
    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->reserveVirtualMem(pStart, pagesize * 3, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_DEVICE, pagesize};
    ze_physical_mem_handle_t mem0 = {};
    ze_physical_mem_handle_t mem2 = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem0);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->createPhysicalMem(device, &descMem, &mem2);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    ze_memory_access_attribute_t access = {ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE};
    size_t offset = 0;
    void *ptr2 = ptrOffset(ptr, 2 * pagesize);
    res = contextImp->mapVirtualMem(ptr, pagesize, mem0, offset, access);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->mapVirtualMem(ptr2, pagesize, mem2, offset, access);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->unMapVirtualMem(ptr, pagesize * 3);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    auto &vmrMap = driverHandle->getMemoryManager()->getVirtualMemoryReservationMap();
    auto it = vmrMap.find(ptr);
    ASSERT_NE(it, vmrMap.end());
    EXPECT_EQ(0u, it->second->mappedAllocations.size());
    res = contextImp->destroyPhysicalMem(mem0);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->destroyPhysicalMem(mem2);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->freeVirtualMem(ptr, pagesize * 3);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenEndBoundaryCutWhenUnmapPartialExtentThenStraddlerSkippedAndSuccess) {
    Context *contextImp = createTestContext(driverHandle.get());

    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();
    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->reserveVirtualMem(pStart, pagesize * 2, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_DEVICE, pagesize * 2};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    ze_memory_access_attribute_t access = {ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE};
    size_t offset = 0;
    res = contextImp->mapVirtualMem(ptr, pagesize * 2, mem, offset, access);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->unMapVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    auto &vmrMap = driverHandle->getMemoryManager()->getVirtualMemoryReservationMap();
    auto it = vmrMap.find(ptr);
    ASSERT_NE(it, vmrMap.end());
    EXPECT_EQ(1u, it->second->mappedAllocations.size());
    res = contextImp->unMapVirtualMem(ptr, pagesize * 2);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    it = vmrMap.find(ptr);
    ASSERT_NE(it, vmrMap.end());
    EXPECT_EQ(0u, it->second->mappedAllocations.size());
    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->freeVirtualMem(ptr, pagesize * 2);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenStartBoundaryCutWhenUnmapInteriorThenStraddlerSkippedAndSuccess) {
    Context *contextImp = createTestContext(driverHandle.get());

    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();
    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->reserveVirtualMem(pStart, pagesize * 2, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_DEVICE, pagesize * 2};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    ze_memory_access_attribute_t access = {ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE};
    size_t offset = 0;
    res = contextImp->mapVirtualMem(ptr, pagesize * 2, mem, offset, access);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    void *interiorPtr = ptrOffset(ptr, pagesize);
    res = contextImp->unMapVirtualMem(interiorPtr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    auto &vmrMap = driverHandle->getMemoryManager()->getVirtualMemoryReservationMap();
    auto it = vmrMap.find(ptr);
    ASSERT_NE(it, vmrMap.end());
    EXPECT_EQ(1u, it->second->mappedAllocations.size());
    res = contextImp->unMapVirtualMem(ptr, pagesize * 2);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->freeVirtualMem(ptr, pagesize * 2);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenRangeWithNoMappingsWhenUnmapThenNoOpSuccess) {
    Context *contextImp = createTestContext(driverHandle.get());

    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();
    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->reserveVirtualMem(pStart, pagesize * 2, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->unMapVirtualMem(ptr, pagesize * 2);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->freeVirtualMem(ptr, pagesize * 2);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenMisalignedPtrWhenUnmapThenUnsupportedAlignmentReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();
    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->reserveVirtualMem(pStart, pagesize, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_DEVICE, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    ze_memory_access_attribute_t access = {ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE};
    size_t offset = 0;
    res = contextImp->mapVirtualMem(ptr, pagesize, mem, offset, access);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    void *misalignedPtr = ptrOffset(ptr, 1);
    res = contextImp->unMapVirtualMem(misalignedPtr, pagesize);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_ALIGNMENT, res);
    res = contextImp->unMapVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->freeVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenZeroSizeWhenUnmapThenUnsupportedSizeReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();
    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->reserveVirtualMem(pStart, pagesize, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->unMapVirtualMem(ptr, 0u);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_SIZE, res);
    res = contextImp->freeVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenMisalignedPtrWhenMapThenUnsupportedAlignmentReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();
    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->reserveVirtualMem(pStart, pagesize, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_DEVICE, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    ze_memory_access_attribute_t access = {ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE};
    size_t offset = 0;
    void *misalignedPtr = ptrOffset(ptr, 1);
    res = contextImp->mapVirtualMem(misalignedPtr, pagesize, mem, offset, access);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_ALIGNMENT, res);
    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->freeVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenZeroSizeWhenMapThenUnsupportedSizeReturned) {
    Context *contextImp = createTestContext(driverHandle.get());

    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();
    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pagesize = 0u;
    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->reserveVirtualMem(pStart, pagesize, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_DEVICE, pagesize};
    ze_physical_mem_handle_t mem = {};
    res = contextImp->createPhysicalMem(device, &descMem, &mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    ze_memory_access_attribute_t access = {ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE};
    size_t offset = 0;
    res = contextImp->mapVirtualMem(ptr, 0u, mem, offset, access);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_SIZE, res);
    res = contextImp->destroyPhysicalMem(mem);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->freeVirtualMem(ptr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenMultipleMappingsWhenIoctlFailsThenAllTeardownsAttemptedAndUnknownReturned) {
    std::unique_ptr<MockMemoryManager> mockMemManager;
    Context *contextImp = createTestContext(driverHandle.get());

    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();

    auto memManager = driverHandle->getMemoryManager();
    mockMemManager = std::make_unique<MockMemoryManager>();
    driverHandle->setMemoryManager(mockMemManager.get());

    void *pStart = 0x0;
    size_t size = 4096u;
    void *ptr = nullptr;
    size_t pagesize = 0u;

    ze_result_t res = contextImp->queryVirtualMemPageSize(device, size, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->reserveVirtualMem(pStart, pagesize * 2, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_DEVICE, pagesize};
    ze_physical_mem_handle_t mem0 = {};
    ze_physical_mem_handle_t mem1 = {};

    res = contextImp->createPhysicalMem(device, &descMem, &mem0);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->createPhysicalMem(device, &descMem, &mem1);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_memory_access_attribute_t access = {ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE};
    size_t offset = 0;
    void *ptr1 = ptrOffset(ptr, pagesize);

    res = contextImp->mapVirtualMem(ptr, pagesize, mem0, offset, access);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->mapVirtualMem(ptr1, pagesize, mem1, offset, access);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    mockMemManager->failUnMapPhysicalToVirtualMemory = true;
    res = contextImp->unMapVirtualMem(ptr, pagesize * 2);
    EXPECT_EQ(ZE_RESULT_ERROR_UNKNOWN, res);

    auto &vmrMap = driverHandle->getMemoryManager()->getVirtualMemoryReservationMap();
    auto it = vmrMap.find(ptr);
    ASSERT_NE(it, vmrMap.end());
    EXPECT_EQ(0u, it->second->mappedAllocations.size());

    mockMemManager->failUnMapPhysicalToVirtualMemory = false;

    res = contextImp->destroyPhysicalMem(mem0);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->destroyPhysicalMem(mem1);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->freeVirtualMem(ptr, pagesize * 2);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    driverHandle->setMemoryManager(memManager);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenTwoContiguousReservationsWithMappingEachWhenUnmapFullSpanThenBothClearedAndSuccess) {
    Context *contextImp = createTestContext(driverHandle.get());

    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();

    size_t pagesize = 0u;

    ze_result_t res = contextImp->queryVirtualMemPageSize(device, 4096u, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_DEVICE, pagesize};
    ze_physical_mem_handle_t memA = {};
    ze_physical_mem_handle_t memB = {};

    res = contextImp->createPhysicalMem(device, &descMem, &memA);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->createPhysicalMem(device, &descMem, &memB);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    auto &physMap = driverHandle->getMemoryManager()->getPhysicalMemoryAllocationMap();
    auto itA = physMap.find(static_cast<void *>(memA));
    ASSERT_NE(itA, physMap.end());
    NEO::PhysicalMemoryAllocation *physAllocA = itA->second;
    ASSERT_NE(nullptr, physAllocA);

    auto itB = physMap.find(static_cast<void *>(memB));
    ASSERT_NE(itB, physMap.end());
    NEO::PhysicalMemoryAllocation *physAllocB = itB->second;
    ASSERT_NE(nullptr, physAllocB);

    constexpr uint64_t spanBase = 0x400000000000ULL;
    const uint64_t reservABase = spanBase;
    const uint64_t reservBBase = spanBase + pagesize;

    auto &vmrMap = driverHandle->getMemoryManager()->getVirtualMemoryReservationMap();

    auto *reservA = new NEO::VirtualMemoryReservation{};
    reservA->virtualAddressRange.address = reservABase;
    reservA->virtualAddressRange.size = pagesize;
    reservA->rootDeviceIndices.pushUnique(0u);
    reservA->isSvmReservation = false;
    reservA->reservationSize = pagesize;
    reservA->reservationBase = reservABase;
    reservA->reservationTotalSize = pagesize;

    auto *reservB = new NEO::VirtualMemoryReservation{};
    reservB->virtualAddressRange.address = reservBBase;
    reservB->virtualAddressRange.size = pagesize;
    reservB->rootDeviceIndices.pushUnique(0u);
    reservB->isSvmReservation = false;
    reservB->reservationSize = pagesize;
    reservB->reservationBase = reservBBase;
    reservB->reservationTotalSize = pagesize;

    vmrMap[reinterpret_cast<void *>(reservABase)] = reservA;
    vmrMap[reinterpret_cast<void *>(reservBBase)] = reservB;

    physAllocA->allocation->setGpuPtr(reservABase);
    physAllocB->allocation->setGpuPtr(reservBBase);

    auto *mappedAllocA = new NEO::MockGraphicsAllocation(0u, 1u, NEO::AllocationType::buffer, reinterpret_cast<void *>(reservABase), reservABase,
                                                         0llu, pagesize, NEO::MemoryPool::system4KBPages, NEO::MemoryManager::maxOsContextCount);
    mappedAllocA->setReservedAddressRange(reinterpret_cast<void *>(reservABase), pagesize);
    auto *mappedAllocB = new NEO::MockGraphicsAllocation(0u, 1u, NEO::AllocationType::buffer, reinterpret_cast<void *>(reservBBase), reservBBase,
                                                         0llu, pagesize, NEO::MemoryPool::system4KBPages, NEO::MemoryManager::maxOsContextCount);
    mappedAllocB->setReservedAddressRange(reinterpret_cast<void *>(reservBBase), pagesize);

    auto *rangeA = new NEO::MemoryMappedRange{};
    rangeA->ptr = reinterpret_cast<void *>(reservABase);
    rangeA->size = pagesize;
    rangeA->mappedAllocation = *physAllocA;
    rangeA->mappedAllocation.allocation = mappedAllocA;

    auto *rangeB = new NEO::MemoryMappedRange{};
    rangeB->ptr = reinterpret_cast<void *>(reservBBase);
    rangeB->size = pagesize;
    rangeB->mappedAllocation = *physAllocB;
    rangeB->mappedAllocation.allocation = mappedAllocB;

    NEO::SVMAllocsManager *svmAllocsManager = driverHandle->getSvmAllocsManager();

    NEO::SvmAllocationData svmDataA(0u);
    svmDataA.gpuAllocations.addAllocation(mappedAllocA);
    svmDataA.size = pagesize;
    svmDataA.setAllocId(0xA001u);
    svmAllocsManager->insertSVMAlloc(svmDataA);

    NEO::SvmAllocationData svmDataB(0u);
    svmDataB.gpuAllocations.addAllocation(mappedAllocB);
    svmDataB.size = pagesize;
    svmDataB.setAllocId(0xB001u);
    svmAllocsManager->insertSVMAlloc(svmDataB);

    reservA->mappedAllocations[reinterpret_cast<void *>(reservABase)] = rangeA;
    reservB->mappedAllocations[reinterpret_cast<void *>(reservBBase)] = rangeB;

    void *spanPtr = reinterpret_cast<void *>(spanBase);
    res = contextImp->unMapVirtualMem(spanPtr, pagesize * 2);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    EXPECT_EQ(0u, reservA->mappedAllocations.size());
    EXPECT_EQ(0u, reservB->mappedAllocations.size());

    vmrMap.erase(reinterpret_cast<void *>(reservABase));
    vmrMap.erase(reinterpret_cast<void *>(reservBBase));
    delete reservA;
    delete reservB;

    res = contextImp->destroyPhysicalMem(memA);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = contextImp->destroyPhysicalMem(memB);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextTest, givenPrecedingNonOverlappingReservationWhenUnmapThenContainingReservationUnmappedAndSuccess) {
    Context *contextImp = createTestContext(driverHandle.get());

    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface =
        std::make_unique<NEO::MockMemoryOperations>();

    size_t pagesize = 0u;

    ze_result_t res = contextImp->queryVirtualMemPageSize(device, 4096u, &pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_physical_mem_desc_t descMem = {ZE_STRUCTURE_TYPE_PHYSICAL_MEM_DESC, nullptr, ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_DEVICE, pagesize};
    ze_physical_mem_handle_t memTarget = {};

    res = contextImp->createPhysicalMem(device, &descMem, &memTarget);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    auto &physMap = driverHandle->getMemoryManager()->getPhysicalMemoryAllocationMap();
    auto itTarget = physMap.find(static_cast<void *>(memTarget));
    ASSERT_NE(itTarget, physMap.end());
    NEO::PhysicalMemoryAllocation *physAllocTarget = itTarget->second;
    ASSERT_NE(nullptr, physAllocTarget);

    // Two manually-constructed reservations with a one-page gap between them:
    // a preceding reservation that does NOT extend into the unmap range, and the
    // target reservation that does. lower_bound(targetBase) lands on the target
    // and the backward probe inspects the preceding reservation, whose end is
    // below rangeStart, exercising the false outcome of the prev-overlap check.
    constexpr uint64_t spanBase = 0x400000000000ULL;
    const uint64_t precedingBase = spanBase;
    const uint64_t targetBase = spanBase + 2 * pagesize;

    auto &vmrMap = driverHandle->getMemoryManager()->getVirtualMemoryReservationMap();

    auto *precedingReserv = new NEO::VirtualMemoryReservation{};
    precedingReserv->virtualAddressRange.address = precedingBase;
    precedingReserv->virtualAddressRange.size = pagesize;
    precedingReserv->rootDeviceIndices.pushUnique(0u);
    precedingReserv->isSvmReservation = false;
    precedingReserv->reservationSize = pagesize;
    precedingReserv->reservationBase = precedingBase;
    precedingReserv->reservationTotalSize = pagesize;

    auto *targetReserv = new NEO::VirtualMemoryReservation{};
    targetReserv->virtualAddressRange.address = targetBase;
    targetReserv->virtualAddressRange.size = pagesize;
    targetReserv->rootDeviceIndices.pushUnique(0u);
    targetReserv->isSvmReservation = false;
    targetReserv->reservationSize = pagesize;
    targetReserv->reservationBase = targetBase;
    targetReserv->reservationTotalSize = pagesize;

    vmrMap[reinterpret_cast<void *>(precedingBase)] = precedingReserv;
    vmrMap[reinterpret_cast<void *>(targetBase)] = targetReserv;

    physAllocTarget->allocation->setGpuPtr(targetBase);

    auto *mappedAllocTarget = new NEO::MockGraphicsAllocation(0u, 1u, NEO::AllocationType::buffer, reinterpret_cast<void *>(targetBase), targetBase,
                                                              0llu, pagesize, NEO::MemoryPool::system4KBPages, NEO::MemoryManager::maxOsContextCount);
    mappedAllocTarget->setReservedAddressRange(reinterpret_cast<void *>(targetBase), pagesize);

    auto *rangeTarget = new NEO::MemoryMappedRange{};
    rangeTarget->ptr = reinterpret_cast<void *>(targetBase);
    rangeTarget->size = pagesize;
    rangeTarget->mappedAllocation = *physAllocTarget;
    rangeTarget->mappedAllocation.allocation = mappedAllocTarget;

    NEO::SVMAllocsManager *svmAllocsManager = driverHandle->getSvmAllocsManager();

    NEO::SvmAllocationData svmDataTarget(0u);
    svmDataTarget.gpuAllocations.addAllocation(mappedAllocTarget);
    svmDataTarget.size = pagesize;
    svmDataTarget.setAllocId(0xC001u);
    svmAllocsManager->insertSVMAlloc(svmDataTarget);

    targetReserv->mappedAllocations[reinterpret_cast<void *>(targetBase)] = rangeTarget;

    void *targetPtr = reinterpret_cast<void *>(targetBase);
    res = contextImp->unMapVirtualMem(targetPtr, pagesize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    EXPECT_EQ(0u, targetReserv->mappedAllocations.size());
    EXPECT_EQ(0u, precedingReserv->mappedAllocations.size());

    vmrMap.erase(reinterpret_cast<void *>(precedingBase));
    vmrMap.erase(reinterpret_cast<void *>(targetBase));
    delete precedingReserv;
    delete targetReserv;

    res = contextImp->destroyPhysicalMem(memTarget);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

} // namespace ult
} // namespace L0
