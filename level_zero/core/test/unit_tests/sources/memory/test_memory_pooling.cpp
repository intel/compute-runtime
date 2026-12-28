/*
 * Copyright (C) 2024-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/command_stream/command_stream_receiver.h"
#include "shared/source/debugger/debugger_l0.h"
#include "shared/source/helpers/gfx_core_helper.h"
#include "shared/source/memory_manager/pool_info.h"
#include "shared/source/os_interface/device_factory.h"
#include "shared/source/os_interface/os_context.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/mocks/mock_device.h"
#include "shared/test/common/mocks/mock_driver_model.h"
#include "shared/test/common/mocks/mock_memory_manager.h"
#include "shared/test/common/mocks/mock_memory_operations_handler.h"
#include "shared/test/common/mocks/mock_product_helper.h"
#include "shared/test/common/mocks/mock_usm_memory_pool.h"
#include "shared/test/common/mocks/ult_device_factory.h"
#include "shared/test/common/test_macros/test.h"

#include "level_zero/core/source/context/context.h"
#include "level_zero/core/source/device/device.h"
#include "level_zero/core/source/driver/driver_handle.h"
#include "level_zero/core/source/gfx_core_helpers/l0_gfx_core_helper.h"
#include "level_zero/core/test/common/ult_helpers_l0.h"
#include "level_zero/core/test/unit_tests/fixtures/device_fixture_extended.h"
#include "level_zero/core/test/unit_tests/mock.h"
#include "level_zero/core/test/unit_tests/mocks/mock_context.h"
#include "level_zero/core/test/unit_tests/mocks/mock_driver_handle.h"

namespace L0 {
namespace ult {
struct DriverHandleFailingPeerImport : public Mock<L0::DriverHandle> {
    void *importFdHandle(NEO::Device *neoDevice, ze_ipc_memory_flags_t flags, uint64_t handle, NEO::AllocationType allocationType,
                         bool isHostIpcAllocation, void *basePointer, NEO::GraphicsAllocation **pAlloc,
                         NEO::SvmAllocationData &mappedPeerAllocData, bool compressedMemory, uint64_t physicalOffset) override {
        return nullptr;
    }
};

template <int hostUsmPoolFlag = -1, int deviceUsmPoolFlag = -1, int usmPoolManagerFlag = -1, bool multiDevice = false, bool initDriver = true, typename DriverHandleType = Mock<L0::DriverHandle>, int numSubDevices = 0>
struct AllocUsmPoolMemoryTest : public ::testing::Test {
    void SetUp() override {
        NEO::debugManager.flags.EnableHostUsmAllocationPool.set(hostUsmPoolFlag);
        NEO::debugManager.flags.EnableDeviceUsmAllocationPool.set(deviceUsmPoolFlag);
        NEO::debugManager.flags.EnableUsmAllocationPoolManager.set(usmPoolManagerFlag);
        NEO::debugManager.flags.EnableUsmPoolLazyInit.set(-1);
        if constexpr (numSubDevices > 0) {
            NEO::debugManager.flags.CreateMultipleSubDevices.set(numSubDevices);
        }

        executionEnvironment = new NEO::ExecutionEnvironment();
        executionEnvironment->prepareRootDeviceEnvironments(numRootDevices);
        for (auto i = 0u; i < executionEnvironment->rootDeviceEnvironments.size(); i++) {
            mockProductHelpers.push_back(new MockProductHelper);
            executionEnvironment->rootDeviceEnvironments[i]->productHelper.reset(mockProductHelpers[i]);
            executionEnvironment->rootDeviceEnvironments[i]->setHwInfoAndInitHelpers(NEO::defaultHwInfo.get());
            executionEnvironment->rootDeviceEnvironments[i]->initGmm();
            if constexpr (deviceUsmPoolFlag > 0) {
                mockProductHelpers[i]->isDeviceUsmPoolAllocatorSupportedResult = true;
            }
        }

        for (auto i = 0u; i < executionEnvironment->rootDeviceEnvironments.size(); i++) {
            auto device = std::unique_ptr<NEO::MockDevice>(NEO::MockDevice::createWithExecutionEnvironment<NEO::MockDevice>(NEO::defaultHwInfo.get(),
                                                                                                                            executionEnvironment, i));
            device->deviceInfo.localMemSize = 4 * MemoryConstants::gigaByte;
            device->deviceInfo.globalMemSize = 4 * MemoryConstants::gigaByte;
            devices.push_back(std::move(device));
        }

        if constexpr (initDriver) {
            initDriverImp();
        }
    }

    void initDriverImp() {
        driverHandle = std::make_unique<DriverHandleType>();
        driverHandle->initialize(std::move(devices));
        setupFabricDriverModels(*driverHandle);
        driverHandle->initUsmPooling();
        std::copy(driverHandle->devices.begin(), driverHandle->devices.end(), l0Devices);

        ze_context_handle_t hContext;
        ze_context_desc_t desc = {ZE_STRUCTURE_TYPE_CONTEXT_DESC, nullptr, 0};
        ze_result_t res = driverHandle->createContext(&desc, 0u, nullptr, &hContext);
        EXPECT_EQ(ZE_RESULT_SUCCESS, res);
        context = Context::fromHandle(hContext);
        context->settings.enableIpcHandleSharingByDefault = true;
    }

    void TearDown() override {
        if constexpr (initDriver) {
            context->destroy();
        }
    }

    void setMaxMemoryUsed(NEO::Device &device) {
        const auto isIntegrated = device.getHardwareInfo().capabilityTable.isIntegratedDevice;
        const uint64_t deviceMemory = isIntegrated ? device.getDeviceInfo().globalMemSize : device.getDeviceInfo().localMemSize;
        auto mockMemoryManager = reinterpret_cast<MockMemoryManager *>(driverHandle->getMemoryManager());
        mockMemoryManager->localMemAllocsSize[device.getRootDeviceIndex()] = deviceMemory;
    }

    DebugManagerStateRestore restorer;
    std::unique_ptr<DriverHandleType> driverHandle;
    constexpr static uint32_t numRootDevices = multiDevice ? 2u : 1u;
    L0::Context *context = nullptr;
    std::vector<MockProductHelper *> mockProductHelpers;
    NEO::ExecutionEnvironment *executionEnvironment{};
    std::vector<std::unique_ptr<NEO::Device>> devices;
    L0::Device *l0Devices[numRootDevices];
    constexpr static auto poolAllocationThreshold = MemoryConstants::pageSize;
};

using AllocUsmHostDefaultMultiDeviceMemoryTest = AllocUsmPoolMemoryTest<-1, -1, 0, true>;
TEST_F(AllocUsmHostDefaultMultiDeviceMemoryTest, givenDriverHandleWhenCallingInitHostUsmAllocPoolThenInitIfSupportedOnAllDevicesAndNoDebugger) {
    L0UltHelper::cleanupUsmAllocPoolsAndReuse(driverHandle.get());
    mockProductHelpers[0]->isHostUsmPoolAllocatorSupportedResult = false;
    mockProductHelpers[1]->isHostUsmPoolAllocatorSupportedResult = false;
    driverHandle->initHostUsmAllocPool();
    EXPECT_EQ(nullptr, driverHandle->usmHostMemAllocPoolFacade.getPool());

    L0UltHelper::cleanupUsmAllocPoolsAndReuse(driverHandle.get());
    mockProductHelpers[0]->isHostUsmPoolAllocatorSupportedResult = true;
    mockProductHelpers[1]->isHostUsmPoolAllocatorSupportedResult = false;
    driverHandle->initHostUsmAllocPool();
    EXPECT_EQ(nullptr, driverHandle->usmHostMemAllocPoolFacade.getPool());

    L0UltHelper::cleanupUsmAllocPoolsAndReuse(driverHandle.get());
    mockProductHelpers[0]->isHostUsmPoolAllocatorSupportedResult = true;
    mockProductHelpers[1]->isHostUsmPoolAllocatorSupportedResult = true;
    driverHandle->initHostUsmAllocPool();
    ASSERT_NE(nullptr, driverHandle->usmHostMemAllocPoolFacade.getPool());
    EXPECT_TRUE(driverHandle->usmHostMemAllocPoolFacade.getPool()->isInitialized());

    for (int32_t csrType = 0; csrType < static_cast<int32_t>(CommandStreamReceiverType::typesNum); ++csrType) {
        DebugManagerStateRestore restorer;
        debugManager.flags.SetCommandStreamReceiver.set(static_cast<int32_t>(csrType));
        L0UltHelper::cleanupUsmAllocPoolsAndReuse(driverHandle.get());
        mockProductHelpers[0]->isHostUsmPoolAllocatorSupportedResult = true;
        mockProductHelpers[1]->isHostUsmPoolAllocatorSupportedResult = true;
        driverHandle->initHostUsmAllocPool();
        if (NEO::DeviceFactory::isHwModeSelected()) {
            ASSERT_NE(nullptr, driverHandle->usmHostMemAllocPoolFacade.getPool());
            EXPECT_TRUE(driverHandle->usmHostMemAllocPoolFacade.getPool()->isInitialized());
        } else {
            EXPECT_EQ(nullptr, driverHandle->usmHostMemAllocPoolFacade.getPool());
        }
    }

    L0UltHelper::cleanupUsmAllocPoolsAndReuse(driverHandle.get());
    auto debuggerL0 = DebuggerL0::create(l0Devices[1]->getNEODevice());
    executionEnvironment->rootDeviceEnvironments[1]->debugger.reset(debuggerL0.release());
    driverHandle->initHostUsmAllocPool();
    EXPECT_EQ(nullptr, driverHandle->usmHostMemAllocPoolFacade.getPool());
}

using AllocUsmHostDefaultMemoryTest = AllocUsmPoolMemoryTest<-1, -1, 0, false>;
TEST_F(AllocUsmHostDefaultMemoryTest, givenDriverHandleWhenCallingInitHostUsmAllocPoolThenInitIfEnabledAndNoDebugger) {
    L0UltHelper::cleanupUsmAllocPoolsAndReuse(driverHandle.get());
    mockProductHelpers[0]->isHostUsmPoolAllocatorSupportedResult = false;
    driverHandle->initHostUsmAllocPool();
    EXPECT_EQ(nullptr, driverHandle->usmHostMemAllocPoolFacade.getPool());

    L0UltHelper::cleanupUsmAllocPoolsAndReuse(driverHandle.get());
    mockProductHelpers[0]->isHostUsmPoolAllocatorSupportedResult = true;
    driverHandle->initHostUsmAllocPool();
    ASSERT_NE(nullptr, driverHandle->usmHostMemAllocPoolFacade.getPool());
    EXPECT_TRUE(driverHandle->usmHostMemAllocPoolFacade.getPool()->isInitialized());

    for (int32_t csrType = 0; csrType < static_cast<int32_t>(CommandStreamReceiverType::typesNum); ++csrType) {
        DebugManagerStateRestore restorer;
        debugManager.flags.SetCommandStreamReceiver.set(static_cast<int32_t>(csrType));
        L0UltHelper::cleanupUsmAllocPoolsAndReuse(driverHandle.get());
        mockProductHelpers[0]->isHostUsmPoolAllocatorSupportedResult = true;
        driverHandle->initHostUsmAllocPool();
        if (NEO::DeviceFactory::isHwModeSelected()) {
            ASSERT_NE(nullptr, driverHandle->usmHostMemAllocPoolFacade.getPool());
            EXPECT_TRUE(driverHandle->usmHostMemAllocPoolFacade.getPool()->isInitialized());
        } else {
            EXPECT_EQ(nullptr, driverHandle->usmHostMemAllocPoolFacade.getPool());
        }
    }

    L0UltHelper::cleanupUsmAllocPoolsAndReuse(driverHandle.get());
    auto debuggerL0 = DebuggerL0::create(l0Devices[0]->getNEODevice());
    executionEnvironment->rootDeviceEnvironments[0]->debugger.reset(debuggerL0.release());
    driverHandle->initHostUsmAllocPool();
    EXPECT_EQ(nullptr, driverHandle->usmHostMemAllocPoolFacade.getPool());
}

using AllocUsmHostDisabledMemoryTest = AllocUsmPoolMemoryTest<0, -1>;

TEST_F(AllocUsmHostDisabledMemoryTest, givenDriverHandleWhenCallingAllocHostMemThenDoNotUsePool) {
    EXPECT_EQ(nullptr, driverHandle->usmHostMemAllocPoolFacade.getPool());
    void *ptr = nullptr;
    ze_host_mem_alloc_desc_t hostDesc = {};
    ze_result_t result = context->allocHostMem(&hostDesc, 1u, 0u, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_NE(nullptr, ptr);
    EXPECT_EQ(nullptr, driverHandle->usmHostMemAllocPoolFacade.getPool());
    result = context->freeMem(ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
}

using AllocUsmHostEnabledMemoryTest = AllocUsmPoolMemoryTest<1, -1, 0>;

TEST_F(AllocUsmHostEnabledMemoryTest, givenDriverHandleWhenCallingAllocHostMemWithVariousParametersThenUsePoolIfAllowed) {
    auto mockHostMemAllocPool = reinterpret_cast<MockUsmMemAllocPool *>(driverHandle->usmHostMemAllocPoolFacade.getPool());
    ASSERT_NE(nullptr, driverHandle->usmHostMemAllocPoolFacade.getPool());
    EXPECT_TRUE(driverHandle->usmHostMemAllocPoolFacade.getPool()->isInitialized());
    auto poolAllocationData = driverHandle->svmAllocsManager->getSVMAlloc(mockHostMemAllocPool->pool);

    ze_host_mem_alloc_desc_t hostDesc = {};
    auto allocVerifyAndFree = [&](size_t size, bool shouldBePooled) {
        void *ptr = nullptr;
        auto result = context->allocHostMem(&hostDesc, size, 0u, &ptr);
        EXPECT_EQ(ZE_RESULT_SUCCESS, result);
        EXPECT_NE(nullptr, ptr);
        EXPECT_EQ(shouldBePooled, driverHandle->usmHostMemAllocPoolFacade.getPool()->isInPoolRange(ptr));
        EXPECT_EQ(shouldBePooled ? 1u : 0u, mockHostMemAllocPool->allocations.getNumAllocs());
        EXPECT_EQ(shouldBePooled, poolAllocationData == driverHandle->svmAllocsManager->getSVMAlloc(ptr));
        result = context->freeMem(ptr);
        EXPECT_EQ(ZE_RESULT_SUCCESS, result);
        EXPECT_EQ(0u, mockHostMemAllocPool->allocations.getNumAllocs());
    };

    allocVerifyAndFree(1u, true);
    allocVerifyAndFree(poolAllocationThreshold, true);
    allocVerifyAndFree(poolAllocationThreshold + 1u, false);

    ze_result_t result = ZE_RESULT_SUCCESS;
    void *ptrFreeMemExt = nullptr;
    result = context->allocHostMem(&hostDesc, poolAllocationThreshold, 0u, &ptrFreeMemExt);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_NE(nullptr, ptrFreeMemExt);
    EXPECT_TRUE(driverHandle->usmHostMemAllocPoolFacade.getPool()->isInPoolRange(ptrFreeMemExt));
    EXPECT_EQ(1u, mockHostMemAllocPool->allocations.getNumAllocs());
    EXPECT_EQ(poolAllocationData, driverHandle->svmAllocsManager->getSVMAlloc(ptrFreeMemExt));
    ze_memory_free_ext_desc_t memFreeDesc = {};
    memFreeDesc.freePolicy = ZE_DRIVER_MEMORY_FREE_POLICY_EXT_FLAG_DEFER_FREE;
    result = context->freeMemExt(&memFreeDesc, ptrFreeMemExt);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(0u, mockHostMemAllocPool->allocations.getNumAllocs());

    void *ptrExportMemory = nullptr;
    ze_external_memory_export_desc_t externalMemoryDesc{};
    externalMemoryDesc.stype = ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_EXPORT_DESC;
    externalMemoryDesc.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_DMA_BUF;
    hostDesc.pNext = &externalMemoryDesc;
    result = context->allocHostMem(&hostDesc, poolAllocationThreshold, 0u, &ptrExportMemory);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_NE(nullptr, ptrExportMemory);
    EXPECT_FALSE(driverHandle->usmHostMemAllocPoolFacade.getPool()->isInPoolRange(ptrExportMemory));
    EXPECT_EQ(0u, mockHostMemAllocPool->allocations.getNumAllocs());
    EXPECT_NE(poolAllocationData, driverHandle->svmAllocsManager->getSVMAlloc(ptrExportMemory));
    result = context->freeMem(ptrExportMemory);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(0u, mockHostMemAllocPool->allocations.getNumAllocs());

    void *notAllocatedPoolPtr = mockHostMemAllocPool->pool;
    EXPECT_FALSE(mockHostMemAllocPool->lookupAlloc(notAllocatedPoolPtr).isAllocatedInPool());
    result = context->freeMemExt(&memFreeDesc, notAllocatedPoolPtr);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, result);
}

TEST_F(AllocUsmHostEnabledMemoryTest, givenDeferFreePolicyWhenPooledChunkIsUsedByGpuThenChunkIsWithheldFromReuseWithoutBlocking) {
    auto mockHostMemAllocPool = reinterpret_cast<MockUsmMemAllocPool *>(driverHandle->usmHostMemAllocPoolFacade.getPool());
    ASSERT_NE(nullptr, mockHostMemAllocPool);
    auto mockMemoryManager = static_cast<MockMemoryManager *>(driverHandle->getMemoryManager());

    ze_host_mem_alloc_desc_t hostDesc = {};
    void *ptr = nullptr;
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocHostMem(&hostDesc, poolAllocationThreshold, 0u, &ptr));
    ASSERT_TRUE(mockHostMemAllocPool->lookupAlloc(ptr).isAllocatedInPool());

    auto &csr = *l0Devices[0]->getNEODevice()->getDefaultEngine().commandStreamReceiver;
    auto poolAllocation = driverHandle->svmAllocsManager->getSVMAlloc(mockHostMemAllocPool->pool)->gpuAllocations.getDefaultGraphicsAllocation();
    poolAllocation->updateTaskCount(*csr.getTagAddress() + 1, csr.getOsContext().getContextId());

    const auto waitCalledBeforeFree = mockMemoryManager->waitForEnginesCompletionCalled;
    ze_memory_free_ext_desc_t memFreeDesc = {};
    memFreeDesc.freePolicy = ZE_DRIVER_MEMORY_FREE_POLICY_EXT_FLAG_DEFER_FREE;
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMemExt(&memFreeDesc, ptr));

    EXPECT_EQ(waitCalledBeforeFree, mockMemoryManager->waitForEnginesCompletionCalled);
    EXPECT_FALSE(mockHostMemAllocPool->lookupAlloc(ptr).isAllocatedInPool());
    EXPECT_EQ(1u, mockHostMemAllocPool->deferredFreeChunks.size());

    // chunk is not allocated anymore, freeing it again is an error
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, context->freeMemExt(&memFreeDesc, ptr));

    // the task count above is never signalled by any real submission, restore it so that
    // pool cleanup in TearDown does not wait for work that will never complete
    poolAllocation->updateTaskCount(*csr.getTagAddress(), csr.getOsContext().getContextId());
}

TEST_F(AllocUsmHostEnabledMemoryTest, givenBlockingFreePolicyWhenFreeingPooledChunkThenEnginesAreWaitedForAndChunkIsReturnedToPool) {
    auto mockHostMemAllocPool = reinterpret_cast<MockUsmMemAllocPool *>(driverHandle->usmHostMemAllocPoolFacade.getPool());
    ASSERT_NE(nullptr, mockHostMemAllocPool);
    auto mockMemoryManager = static_cast<MockMemoryManager *>(driverHandle->getMemoryManager());

    ze_host_mem_alloc_desc_t hostDesc = {};
    void *ptr = nullptr;
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocHostMem(&hostDesc, poolAllocationThreshold, 0u, &ptr));
    ASSERT_TRUE(mockHostMemAllocPool->lookupAlloc(ptr).isAllocatedInPool());

    const auto expectedWaitCalled = mockMemoryManager->waitForEnginesCompletionCalled + 1;
    ze_memory_free_ext_desc_t memFreeDesc = {};
    memFreeDesc.freePolicy = ZE_DRIVER_MEMORY_FREE_POLICY_EXT_FLAG_BLOCKING_FREE;
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMemExt(&memFreeDesc, ptr));

    EXPECT_EQ(expectedWaitCalled, mockMemoryManager->waitForEnginesCompletionCalled);
    EXPECT_FALSE(mockHostMemAllocPool->lookupAlloc(ptr).isAllocatedInPool());
    EXPECT_TRUE(mockHostMemAllocPool->deferredFreeChunks.empty());
}

TEST_F(AllocUsmHostEnabledMemoryTest, givenPooledAllocationWhenCallingGetMemAddressRangeThenCorrectValuesAreReturned) {
    auto pool = driverHandle->usmHostMemAllocPoolFacade.getPool();

    {
        auto mockDeviceMemAllocPool = reinterpret_cast<MockUsmMemAllocPool *>(pool);
        void *notAllocatedPoolPtr = mockDeviceMemAllocPool->pool;
        ze_result_t result = context->getMemAddressRange(notAllocatedPoolPtr, nullptr, nullptr);
        EXPECT_EQ(ZE_RESULT_ERROR_ADDRESS_NOT_FOUND, result);
    }

    void *pooledAllocation = nullptr;
    ze_host_mem_alloc_desc_t hostDesc = {};
    ze_result_t result = context->allocHostMem(&hostDesc, 1u, 0u, &pooledAllocation);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_NE(nullptr, pooledAllocation);
    EXPECT_TRUE(pool->isInPoolRange(pooledAllocation));

    const auto poolLookup = pool->lookupAlloc(pooledAllocation);

    size_t size = 0u;
    context->getMemAddressRange(pooledAllocation, nullptr, &size);
    EXPECT_GE(size, 1u);
    EXPECT_EQ(poolLookup.pooledAllocationSize, size);

    void *basePtr = nullptr;
    context->getMemAddressRange(pooledAllocation, &basePtr, nullptr);
    EXPECT_NE(nullptr, basePtr);
    EXPECT_EQ(poolLookup.pooledAllocationBasePtr, basePtr);

    result = context->freeMem(pooledAllocation);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
}

TEST_F(AllocUsmHostEnabledMemoryTest, givenDrmDriverModelWhenOpeningIpcHandleFromPooledAllocationThenOffsetIsApplied) {
    ASSERT_NE(nullptr, driverHandle->usmHostMemAllocPoolFacade.getPool());
    auto mockHostMemAllocPool = reinterpret_cast<MockUsmMemAllocPool *>(driverHandle->usmHostMemAllocPoolFacade.getPool());
    EXPECT_TRUE(driverHandle->usmHostMemAllocPoolFacade.getPool()->isInitialized());
    auto poolAllocationData = driverHandle->svmAllocsManager->getSVMAlloc(mockHostMemAllocPool->pool);
    executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(new NEO::OSInterface());
    executionEnvironment->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::make_unique<NEO::MockDriverModelDRM>());

    void *pooledAllocation = nullptr;
    ze_host_mem_alloc_desc_t hostDesc = {};
    ze_result_t result = context->allocHostMem(&hostDesc, 1u, 0u, &pooledAllocation);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_NE(nullptr, pooledAllocation);
    EXPECT_TRUE(driverHandle->usmHostMemAllocPoolFacade.getPool()->isInPoolRange(pooledAllocation));
    EXPECT_EQ(poolAllocationData, driverHandle->svmAllocsManager->getSVMAlloc(pooledAllocation));
    const auto pooledAllocationOffset = ptrDiff(mockHostMemAllocPool->allocations.get(pooledAllocation)->address, castToUint64(mockHostMemAllocPool->pool));
    EXPECT_NE(0u, pooledAllocationOffset);

    ze_ipc_mem_handle_t ipcHandle{};
    result = context->getIpcMemHandle(pooledAllocation, nullptr, &ipcHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    IpcMemoryData &ipcData = *reinterpret_cast<IpcMemoryData *>(ipcHandle.data);
    EXPECT_EQ(pooledAllocationOffset, ipcData.poolOffset);

    ze_ipc_memory_flags_t ipcFlags{};
    void *ipcPointer = nullptr;
    result = context->openIpcMemHandle(driverHandle->devices[0]->toHandle(), ipcHandle, ipcFlags, &ipcPointer);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(ptrOffset(addrToPtr(0x1u), pooledAllocationOffset), ipcPointer);

    context->closeIpcMemHandle(addrToPtr(0x1u));

    result = context->freeMem(pooledAllocation);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
}

TEST_F(AllocUsmHostEnabledMemoryTest, givenIpcExportedPooledHostAllocationWhenFreeingThenChunkIsNotReused) {
    auto hostMemAllocPool = driverHandle->usmHostMemAllocPoolFacade.getPool();
    ASSERT_NE(nullptr, hostMemAllocPool);

    void *exportedAllocation = nullptr;
    ze_host_mem_alloc_desc_t hostDesc = {};
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocHostMem(&hostDesc, 1u, 0u, &exportedAllocation));
    ASSERT_TRUE(hostMemAllocPool->isInPoolRange(exportedAllocation));

    ze_ipc_mem_handle_t ipcHandle{};
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->getIpcMemHandle(exportedAllocation, nullptr, &ipcHandle));
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->freeMem(exportedAllocation));

    void *nextAllocation = nullptr;
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocHostMem(&hostDesc, 1u, 0u, &nextAllocation));
    EXPECT_TRUE(hostMemAllocPool->isInPoolRange(nextAllocation));
    EXPECT_NE(exportedAllocation, nextAllocation);

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(nextAllocation));
}

TEST_F(AllocUsmHostEnabledMemoryTest, givenIpcHandleOfPooledHostAllocationWhenPuttingAndFreeingThenTrackingLivesUntilPoolCleanup) {
    auto hostMemAllocPool = driverHandle->usmHostMemAllocPoolFacade.getPool();
    ASSERT_NE(nullptr, hostMemAllocPool);

    void *exported = nullptr;
    void *sibling = nullptr;
    ze_host_mem_alloc_desc_t hostDesc = {};
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocHostMem(&hostDesc, 1u, 0u, &exported));
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocHostMem(&hostDesc, 1u, 0u, &sibling));
    ASSERT_TRUE(hostMemAllocPool->isInPoolRange(exported));
    ASSERT_TRUE(hostMemAllocPool->isInPoolRange(sibling));

    ze_ipc_mem_handle_t ipcHandle{};
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->getIpcMemHandle(exported, nullptr, &ipcHandle));
    auto &ipcHandleMap = driverHandle->getIPCHandleMap();
    ASSERT_EQ(1u, ipcHandleMap.size());

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(sibling));
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->putIpcMemHandle(ipcHandle));
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(exported));
    EXPECT_EQ(1u, ipcHandleMap.size());

    hostMemAllocPool->cleanup();
    EXPECT_EQ(0u, ipcHandleMap.size());
}

TEST_F(AllocUsmHostEnabledMemoryTest, givenDefaultContextWhenCallingPoolCleanupThenFreePeerAllocations) {
    auto context = std::make_unique<Mock<Context>>(driverHandle.get());
    auto contextHandle = context->toHandle();
    std::swap(driverHandle->defaultContext, contextHandle);
    EXPECT_EQ(0u, context->freePeerAllocationsFromAllCalled);
    driverHandle->usmHostMemAllocPoolFacade.getPool()->cleanup();
    EXPECT_EQ(1u, context->freePeerAllocationsFromAllCalled);
    std::swap(driverHandle->defaultContext, contextHandle);
}

TEST_F(AllocUsmHostEnabledMemoryTest, givenResidentPooledHostAllocationsWhenEvictingOneThenPoolAllocationIsNotEvicted) {
    auto hostMemAllocPool = driverHandle->usmHostMemAllocPoolFacade.getPool();
    ASSERT_NE(nullptr, hostMemAllocPool);

    void *evicted = nullptr;
    void *sibling = nullptr;
    ze_host_mem_alloc_desc_t hostDesc = {};
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocHostMem(&hostDesc, 1u, 0u, &evicted));
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocHostMem(&hostDesc, 1u, 0u, &sibling));
    ASSERT_TRUE(hostMemAllocPool->isInPoolRange(evicted));
    ASSERT_TRUE(hostMemAllocPool->isInPoolRange(sibling));

    auto mockMemoryOperationsHandler = static_cast<MockMemoryOperations *>(l0Devices[0]->getNEODevice()->getRootDeviceEnvironment().memoryOperationsInterface.get());
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->makeMemoryResident(l0Devices[0], evicted, 1u));
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->makeMemoryResident(l0Devices[0], sibling, 1u));
    auto evictCalledCount = mockMemoryOperationsHandler->evictCalledCount.load();

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->evictMemory(l0Devices[0], evicted, 1u));
    EXPECT_EQ(evictCalledCount, mockMemoryOperationsHandler->evictCalledCount);

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(evicted));
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(sibling));
}

TEST_F(AllocUsmHostEnabledMemoryTest, givenFreedPooledHostAllocationWhenEvictingThenErrorIsReturnedAndPoolAllocationIsNotEvicted) {
    auto hostMemAllocPool = driverHandle->usmHostMemAllocPoolFacade.getPool();
    ASSERT_NE(nullptr, hostMemAllocPool);

    void *freed = nullptr;
    ze_host_mem_alloc_desc_t hostDesc = {};
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocHostMem(&hostDesc, 1u, 0u, &freed));
    ASSERT_TRUE(hostMemAllocPool->isInPoolRange(freed));
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->freeMem(freed));

    auto mockMemoryOperationsHandler = static_cast<MockMemoryOperations *>(l0Devices[0]->getNEODevice()->getRootDeviceEnvironment().memoryOperationsInterface.get());
    auto evictCalledCount = mockMemoryOperationsHandler->evictCalledCount.load();

    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, context->evictMemory(l0Devices[0], freed, 1u));
    EXPECT_EQ(evictCalledCount, mockMemoryOperationsHandler->evictCalledCount);
}

TEST_F(AllocUsmHostEnabledMemoryTest, givenFreedPooledHostAllocationWhenMakingItResidentThenErrorIsReturnedAndPoolAllocationIsNotMadeResident) {
    auto hostMemAllocPool = driverHandle->usmHostMemAllocPoolFacade.getPool();
    ASSERT_NE(nullptr, hostMemAllocPool);

    void *freed = nullptr;
    ze_host_mem_alloc_desc_t hostDesc = {};
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocHostMem(&hostDesc, 1u, 0u, &freed));
    ASSERT_TRUE(hostMemAllocPool->isInPoolRange(freed));
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->freeMem(freed));

    auto mockMemoryOperationsHandler = static_cast<MockMemoryOperations *>(l0Devices[0]->getNEODevice()->getRootDeviceEnvironment().memoryOperationsInterface.get());
    auto makeResidentCalledCount = mockMemoryOperationsHandler->makeResidentCalledCount.load();

    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, context->makeMemoryResident(l0Devices[0], freed, 1u));
    EXPECT_EQ(makeResidentCalledCount, mockMemoryOperationsHandler->makeResidentCalledCount);
}

using AllocUsmDeviceDefaultSinglePoolMemoryTest = AllocUsmPoolMemoryTest<-1, -1, 0>;

TEST_F(AllocUsmDeviceDefaultSinglePoolMemoryTest, givenDeviceWhenCallingInitDeviceUsmAllocPoolThenInitIfEnabled) {
    auto neoDevice = l0Devices[0]->getNEODevice();
    {
        neoDevice->cleanupUsmAllocationPool();
        neoDevice->getDeviceUsmMemAllocPoolFacade().cleanup();
        executionEnvironment->rootDeviceEnvironments[0]->debugger.reset(nullptr);
        mockProductHelpers[0]->isDeviceUsmPoolAllocatorSupportedResult = true;
        driverHandle->initDeviceUsmAllocPool(*neoDevice);
        EXPECT_NE(nullptr, neoDevice->getDeviceUsmMemAllocPoolFacade().getPool());
    }
    for (int32_t csrType = 0; csrType < static_cast<int32_t>(CommandStreamReceiverType::typesNum); ++csrType) {
        DebugManagerStateRestore restorer;
        debugManager.flags.SetCommandStreamReceiver.set(static_cast<int32_t>(csrType));
        neoDevice->cleanupUsmAllocationPool();
        neoDevice->getDeviceUsmMemAllocPoolFacade().cleanup();
        executionEnvironment->rootDeviceEnvironments[0]->debugger.reset(nullptr);
        mockProductHelpers[0]->isDeviceUsmPoolAllocatorSupportedResult = true;
        driverHandle->initDeviceUsmAllocPool(*neoDevice);
        EXPECT_EQ(NEO::DeviceFactory::isHwModeSelected(), nullptr != neoDevice->getDeviceUsmMemAllocPoolFacade().getPool());
    }
    {
        neoDevice->cleanupUsmAllocationPool();
        neoDevice->getDeviceUsmMemAllocPoolFacade().cleanup();
        executionEnvironment->rootDeviceEnvironments[0]->debugger.reset(nullptr);
        mockProductHelpers[0]->isDeviceUsmPoolAllocatorSupportedResult = false;
        driverHandle->initDeviceUsmAllocPool(*neoDevice);
        EXPECT_EQ(nullptr, neoDevice->getDeviceUsmMemAllocPoolFacade().getPool());
    }
    {
        auto debuggerL0 = DebuggerL0::create(neoDevice);
        neoDevice->cleanupUsmAllocationPool();
        neoDevice->getDeviceUsmMemAllocPoolFacade().cleanup();
        executionEnvironment->rootDeviceEnvironments[0]->debugger.reset(debuggerL0.release());
        mockProductHelpers[0]->isDeviceUsmPoolAllocatorSupportedResult = true;
        driverHandle->initDeviceUsmAllocPool(*neoDevice);
        EXPECT_EQ(nullptr, neoDevice->getDeviceUsmMemAllocPoolFacade().getPool());
    }
}

using AllocUsmMultiDeviceDefaultSinglePoolMemoryTest = AllocUsmPoolMemoryTest<-1, -1, 0, true, false>;
TEST_F(AllocUsmMultiDeviceDefaultSinglePoolMemoryTest, givenMultiDeviceWhenInitializingDriverHandleThenDeviceUsmPoolIsInitialized) {
    mockProductHelpers[0]->isDeviceUsmPoolAllocatorSupportedResult = true;
    mockProductHelpers[1]->isDeviceUsmPoolAllocatorSupportedResult = true;
    initDriverImp();
    {
        EXPECT_NE(nullptr, l0Devices[0]->getNEODevice()->getDeviceUsmMemAllocPoolFacade().getPool());
        EXPECT_NE(nullptr, l0Devices[1]->getNEODevice()->getDeviceUsmMemAllocPoolFacade().getPool());
    }
    context->destroy();
}

TEST_F(AllocUsmMultiDeviceDefaultSinglePoolMemoryTest, givenMultiDeviceUsmPoolAllocatorNotSupportedWhenInitializingDriverHandleThenDeviceUsmPoolIsNotInitialized) {
    for (auto &mockProductHelper : mockProductHelpers) {
        mockProductHelper->isDeviceUsmPoolAllocatorSupportedResult = true;
        mockProductHelper->isMultiDeviceUsmPoolAllocatorSupportedResult = false;
    }
    initDriverImp();
    {
        EXPECT_EQ(nullptr, l0Devices[0]->getNEODevice()->getDeviceUsmMemAllocPoolFacade().getPool());
        EXPECT_EQ(nullptr, l0Devices[1]->getNEODevice()->getDeviceUsmMemAllocPoolFacade().getPool());
    }
    context->destroy();
}

using AllocUsmMultiDeviceEnabledSinglePoolMemoryTest = AllocUsmPoolMemoryTest<0, 1, 0, true, false>;
using AllocUsmMultiDeviceNoPeerImportSinglePoolMemoryTest = AllocUsmPoolMemoryTest<0, 1, 0, true, false, DriverHandleFailingPeerImport>;
TEST_F(AllocUsmMultiDeviceEnabledSinglePoolMemoryTest, givenMultiDeviceWhenInitializingDriverHandleThenDeviceUsmPoolInitialized) {
    mockProductHelpers[0]->isDeviceUsmPoolAllocatorSupportedResult = true;
    mockProductHelpers[1]->isDeviceUsmPoolAllocatorSupportedResult = true;
    initDriverImp();
    {
        EXPECT_NE(nullptr, l0Devices[0]->getNEODevice()->getDeviceUsmMemAllocPoolFacade().getPool());
        EXPECT_NE(nullptr, l0Devices[1]->getNEODevice()->getDeviceUsmMemAllocPoolFacade().getPool());
    }
    context->destroy();
}

TEST_F(AllocUsmMultiDeviceEnabledSinglePoolMemoryTest, givenMultiDeviceUsmPoolAllocatorNotSupportedAndPoolingForcedWhenInitializingDriverHandleThenDeviceUsmPoolIsInitialized) {
    for (auto &mockProductHelper : mockProductHelpers) {
        mockProductHelper->isMultiDeviceUsmPoolAllocatorSupportedResult = false;
    }
    initDriverImp();
    {
        EXPECT_NE(nullptr, l0Devices[0]->getNEODevice()->getDeviceUsmMemAllocPoolFacade().getPool());
        EXPECT_NE(nullptr, l0Devices[1]->getNEODevice()->getDeviceUsmMemAllocPoolFacade().getPool());
    }
    context->destroy();
}

TEST_F(AllocUsmMultiDeviceEnabledSinglePoolMemoryTest, givenCompressionSupportedAndMultiDeviceWithPeerAccessWhenInitializingDriverHandleThenDeviceUsmPoolIsNotCompressed) {
    NEO::debugManager.flags.RenderCompressedBuffersEnabled.set(1);
    NEO::debugManager.flags.ForceZeDeviceCanAccessPerReturnValue.set(1);
    if (!devices[0]->getGfxCoreHelper().usmCompressionSupported(devices[0]->getHardwareInfo())) {
        GTEST_SKIP();
    }
    mockProductHelpers[0]->isDeviceUsmPoolAllocatorSupportedResult = true;
    mockProductHelpers[1]->isDeviceUsmPoolAllocatorSupportedResult = true;
    initDriverImp();
    for (auto l0Device : l0Devices) {
        auto mockDeviceMemAllocPool = reinterpret_cast<MockUsmMemAllocPool *>(l0Device->getNEODevice()->getDeviceUsmMemAllocPoolFacade().getPool());
        ASSERT_NE(nullptr, mockDeviceMemAllocPool);
        auto poolAllocationData = driverHandle->svmAllocsManager->getSVMAlloc(mockDeviceMemAllocPool->pool);
        ASSERT_NE(nullptr, poolAllocationData);
        EXPECT_FALSE(poolAllocationData->gpuAllocations.getDefaultGraphicsAllocation()->isCompressionEnabled());
    }
    context->destroy();
}

TEST_F(AllocUsmMultiDeviceEnabledSinglePoolMemoryTest, givenCompressionEnabledByDefaultAndMultiDeviceWithoutPeerAccessWhenInitializingDriverHandleThenDeviceUsmPoolIsCompressed) {
    NEO::debugManager.flags.RenderCompressedBuffersEnabled.set(1);
    NEO::debugManager.flags.ForceZeDeviceCanAccessPerReturnValue.set(0);
    auto &l0GfxCoreHelper = devices[0]->getRootDeviceEnvironment().getHelper<L0GfxCoreHelper>();
    if (!l0GfxCoreHelper.usmCompressionSupported(devices[0]->getHardwareInfo()) || !l0GfxCoreHelper.forceDefaultUsmCompressionSupport()) {
        GTEST_SKIP();
    }
    mockProductHelpers[0]->isDeviceUsmPoolAllocatorSupportedResult = true;
    mockProductHelpers[1]->isDeviceUsmPoolAllocatorSupportedResult = true;
    initDriverImp();
    for (auto l0Device : l0Devices) {
        auto mockDeviceMemAllocPool = reinterpret_cast<MockUsmMemAllocPool *>(l0Device->getNEODevice()->getDeviceUsmMemAllocPoolFacade().getPool());
        ASSERT_NE(nullptr, mockDeviceMemAllocPool);
        auto poolAllocationData = driverHandle->svmAllocsManager->getSVMAlloc(mockDeviceMemAllocPool->pool);
        ASSERT_NE(nullptr, poolAllocationData);
        EXPECT_TRUE(poolAllocationData->gpuAllocations.getDefaultGraphicsAllocation()->isCompressionEnabled());
    }
    context->destroy();
}

TEST_F(AllocUsmMultiDeviceEnabledSinglePoolMemoryTest, givenCompressionEnabledByDefaultAndOnlyOneDeviceAccessibleByPeerWhenInitializingDriverHandleThenOnlyItsDeviceUsmPoolIsNotCompressed) {
    NEO::debugManager.flags.RenderCompressedBuffersEnabled.set(1);
    auto &l0GfxCoreHelper = devices[0]->getRootDeviceEnvironment().getHelper<L0GfxCoreHelper>();
    if (!l0GfxCoreHelper.usmCompressionSupported(devices[0]->getHardwareInfo()) || !l0GfxCoreHelper.forceDefaultUsmCompressionSupport()) {
        GTEST_SKIP();
    }
    devices[0]->crossAccessEnabledDevices[1] = false;
    devices[1]->crossAccessEnabledDevices[0] = true;
    mockProductHelpers[0]->isDeviceUsmPoolAllocatorSupportedResult = true;
    mockProductHelpers[1]->isDeviceUsmPoolAllocatorSupportedResult = true;
    initDriverImp();
    for (auto l0Device : l0Devices) {
        auto mockDeviceMemAllocPool = reinterpret_cast<MockUsmMemAllocPool *>(l0Device->getNEODevice()->getDeviceUsmMemAllocPoolFacade().getPool());
        ASSERT_NE(nullptr, mockDeviceMemAllocPool);
        auto poolAllocationData = driverHandle->svmAllocsManager->getSVMAlloc(mockDeviceMemAllocPool->pool);
        ASSERT_NE(nullptr, poolAllocationData);
        const bool expectCompressed = l0Device != l0Devices[0];
        EXPECT_EQ(expectCompressed, poolAllocationData->gpuAllocations.getDefaultGraphicsAllocation()->isCompressionEnabled());
    }
    context->destroy();
}

struct PeerAccessedDevicePoolMemoryTest : public AllocUsmMultiDeviceEnabledSinglePoolMemoryTest {
    void SetUp() override {
        AllocUsmMultiDeviceEnabledSinglePoolMemoryTest::SetUp();
        initDriverImp();
        mockMemoryManager = static_cast<MockMemoryManager *>(driverHandle->getMemoryManager());
    }

    void TearDown() override {
        context->destroy();
        AllocUsmMultiDeviceEnabledSinglePoolMemoryTest::TearDown();
    }

    void *allocatePooledChunk() {
        void *ptr = nullptr;
        ze_device_mem_alloc_desc_t deviceDesc = {};
        EXPECT_EQ(ZE_RESULT_SUCCESS, context->allocDeviceMem(l0Devices[0], &deviceDesc, 1u, 0u, &ptr));
        EXPECT_TRUE(getDevicePool()->isInPoolRange(ptr));
        return ptr;
    }

    NEO::GraphicsAllocation *accessFromPeer(L0::Device *peerDevice, void *ptr) {
        auto allocData = driverHandle->svmAllocsManager->getSVMAlloc(ptr);
        auto poolBase = reinterpret_cast<void *>(allocData->gpuAllocations.getDefaultGraphicsAllocation()->getGpuAddress());
        return driverHandle->getPeerAllocation(peerDevice, allocData, poolBase, nullptr, nullptr, false);
    }

    ze_result_t freeWithPolicy(void *ptr, ze_driver_memory_free_policy_ext_flags_t policy) {
        ze_memory_free_ext_desc_t memFreeDesc = {};
        memFreeDesc.freePolicy = policy;
        return context->freeMemExt(&memFreeDesc, ptr);
    }

    MockUsmMemAllocPool *getDevicePool() {
        return reinterpret_cast<MockUsmMemAllocPool *>(l0Devices[0]->getNEODevice()->getDeviceUsmMemAllocPoolFacade().getPool());
    }

    MockMemoryManager *mockMemoryManager = nullptr;
};

TEST_F(PeerAccessedDevicePoolMemoryTest, givenChunkAccessedFromPeerDeviceWhenFreedWithBlockingPolicyThenPeerAllocationIsWaitedFor) {
    auto ptr = allocatePooledChunk();
    auto peerAllocation = accessFromPeer(l0Devices[1], ptr);
    ASSERT_NE(nullptr, peerAllocation);

    mockMemoryManager->waitAllocations = std::make_unique<NEO::MultiGraphicsAllocation>(1u);
    EXPECT_EQ(ZE_RESULT_SUCCESS, freeWithPolicy(ptr, ZE_DRIVER_MEMORY_FREE_POLICY_EXT_FLAG_BLOCKING_FREE));
    EXPECT_EQ(peerAllocation, mockMemoryManager->waitAllocations->getGraphicsAllocation(1u));
    mockMemoryManager->waitAllocations.reset();
}

TEST_F(PeerAccessedDevicePoolMemoryTest, givenPeerDeviceWorkPendingOnChunkWhenFreedWithDeferPolicyThenChunkIsWithheldUntilPeerEngineCompletes) {
    auto ptr = allocatePooledChunk();
    auto peerAllocation = accessFromPeer(l0Devices[1], ptr);
    ASSERT_NE(nullptr, peerAllocation);
    auto &peerCsr = *l0Devices[1]->getNEODevice()->getDefaultEngine().commandStreamReceiver;
    const auto peerContextId = peerCsr.getOsContext().getContextId();
    peerAllocation->updateTaskCount(*peerCsr.getTagAddress() + 1, peerContextId);

    EXPECT_EQ(ZE_RESULT_SUCCESS, freeWithPolicy(ptr, ZE_DRIVER_MEMORY_FREE_POLICY_EXT_FLAG_DEFER_FREE));
    auto devicePool = getDevicePool();
    ASSERT_EQ(1u, devicePool->deferredFreeChunks.size());
    const auto &snapshot = devicePool->deferredFreeChunks[0].snapshot;
    EXPECT_NE(snapshot.end(), std::find_if(snapshot.begin(), snapshot.end(), [&peerCsr](const auto &entry) { return entry.first == &peerCsr; }));

    peerAllocation->updateTaskCount(*peerCsr.getTagAddress(), peerContextId);
}

struct PeerAccessedDevicePoolWithSubDevicesMemoryTest : public PeerAccessedDevicePoolMemoryTest {
    void SetUp() override {
        NEO::debugManager.flags.CreateMultipleSubDevices.set(2);
        VariableBackup<bool> createSingleDeviceBackup(&NEO::MockDevice::createSingleDevice, false);
        PeerAccessedDevicePoolMemoryTest::SetUp();
    }
};

TEST_F(PeerAccessedDevicePoolWithSubDevicesMemoryTest, givenChunkAccessedFromPeerSubDeviceWhenFreedWithBlockingPolicyThenPeerAllocationIsWaitedFor) {
    ASSERT_FALSE(l0Devices[1]->subDevices.empty());
    auto ptr = allocatePooledChunk();
    auto peerAllocation = accessFromPeer(l0Devices[1]->subDevices[0], ptr);
    ASSERT_NE(nullptr, peerAllocation);

    mockMemoryManager->waitAllocations = std::make_unique<NEO::MultiGraphicsAllocation>(1u);
    EXPECT_EQ(ZE_RESULT_SUCCESS, freeWithPolicy(ptr, ZE_DRIVER_MEMORY_FREE_POLICY_EXT_FLAG_BLOCKING_FREE));
    EXPECT_EQ(peerAllocation, mockMemoryManager->waitAllocations->getGraphicsAllocation(1u));
    mockMemoryManager->waitAllocations.reset();
}

TEST_F(PeerAccessedDevicePoolWithSubDevicesMemoryTest, givenChunkAccessedFromPeerRootDeviceAndItsSubDevicesWhenCollectingPoolPeerAllocationsThenSharedPeerAllocationIsCollectedOnce) {
    ASSERT_EQ(2u, l0Devices[1]->subDevices.size());
    auto ptr = allocatePooledChunk();
    auto peerAllocation = accessFromPeer(l0Devices[1], ptr);
    ASSERT_NE(nullptr, peerAllocation);
    EXPECT_EQ(peerAllocation, accessFromPeer(l0Devices[1]->subDevices[0], ptr));
    EXPECT_EQ(peerAllocation, accessFromPeer(l0Devices[1]->subDevices[1], ptr));

    auto peerAllocations = driverHandle->getPeerAllocationsFn()(getDevicePool()->pool);
    ASSERT_EQ(1u, peerAllocations.size());
    EXPECT_EQ(peerAllocation, peerAllocations[0]);

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(ptr));
}

using AllocUsmDeviceDisabledSinglePoolMemoryTest = AllocUsmPoolMemoryTest<-1, 0, 0>;

TEST_F(AllocUsmDeviceDisabledSinglePoolMemoryTest, givenDeviceWhenCallingAllocDeviceMemThenDoNotUsePool) {
    EXPECT_EQ(nullptr, l0Devices[0]->getNEODevice()->getDeviceUsmMemAllocPoolFacade().getPool());
    void *ptr = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ze_result_t result = context->allocDeviceMem(l0Devices[0], &deviceDesc, 1u, 0u, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_NE(nullptr, ptr);
    EXPECT_EQ(nullptr, l0Devices[0]->getNEODevice()->getDeviceUsmMemAllocPoolFacade().getPool());
    result = context->freeMem(ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
}

using AllocUsmDeviceEnabledSinglePoolMemoryTest = AllocUsmPoolMemoryTest<0, 1, 0>;
using AllocUsmDeviceEnabledSinglePoolNoInitMemoryTest = AllocUsmPoolMemoryTest<0, 1, 0, false, false>;

TEST_F(AllocUsmDeviceEnabledSinglePoolNoInitMemoryTest, givenUsmCompressionDisabledByDebugFlagWhenInitializingDeviceUsmPoolThenPoolIsNotCompressed) {
    NEO::debugManager.flags.RenderCompressedBuffersEnabled.set(1);
    NEO::debugManager.flags.EnableUsmCompression.set(0);
    initDriverImp();

    auto devicePool = l0Devices[0]->getNEODevice()->getDeviceUsmMemAllocPoolFacade().getPool();
    EXPECT_NE(nullptr, devicePool);
    if (devicePool) {
        EXPECT_TRUE(devicePool->isInitialized());
        EXPECT_FALSE(devicePool->isCompressed().value_or(true));
    }

    context->destroy();
}

TEST_F(AllocUsmDeviceEnabledSinglePoolNoInitMemoryTest, givenUncompressedDeviceUsmPoolWhenAllocatingDeviceMemWithUncompressedHintThenAllocationIsPooledOnlyWhenLockableMemoryIsNotRequiredForHostMapping) {
    NEO::debugManager.flags.RenderCompressedBuffersEnabled.set(1);
    NEO::debugManager.flags.EnableUsmCompression.set(0);
    initDriverImp();

    auto devicePool = l0Devices[0]->getNEODevice()->getDeviceUsmMemAllocPoolFacade().getPool();
    ASSERT_NE(nullptr, devicePool);
    ASSERT_FALSE(devicePool->isCompressed().value_or(true));

    ze_memory_compression_hints_ext_desc_t compressionHint = {ZE_STRUCTURE_TYPE_MEMORY_COMPRESSION_HINTS_EXT_DESC, nullptr, ZE_MEMORY_COMPRESSION_HINTS_EXT_FLAG_UNCOMPRESSED};
    ze_device_mem_alloc_desc_t deviceDesc = {};
    deviceDesc.pNext = &compressionHint;
    for (const bool lockableMemoryRequired : {true, false}) {
        ContextLockableMemoryForHostMappingMock lockableContext(driverHandle.get(), l0Devices[0], lockableMemoryRequired);
        void *ptr = nullptr;
        EXPECT_EQ(ZE_RESULT_SUCCESS, lockableContext.allocDeviceMem(l0Devices[0], &deviceDesc, 1u, 0u, &ptr));
        EXPECT_NE(nullptr, ptr);
        EXPECT_EQ(!lockableMemoryRequired, devicePool->isInPoolRange(ptr));
        EXPECT_EQ(ZE_RESULT_SUCCESS, lockableContext.freeMem(ptr));
    }

    context->destroy();
}

TEST_F(AllocUsmDeviceEnabledSinglePoolMemoryTest, givenDeviceWhenCallingAllocDeviceMemWithVariousParametersThenUsePoolIfAllowed) {
    auto mockDeviceMemAllocPool = reinterpret_cast<MockUsmMemAllocPool *>(l0Devices[0]->getNEODevice()->getDeviceUsmMemAllocPoolFacade().getPool());
    ASSERT_NE(nullptr, mockDeviceMemAllocPool);
    EXPECT_TRUE(mockDeviceMemAllocPool->isInitialized());
    auto poolAllocationData = driverHandle->svmAllocsManager->getSVMAlloc(mockDeviceMemAllocPool->pool);
    ASSERT_NE(nullptr, poolAllocationData);
    const bool poolIsCompressed = poolAllocationData->gpuAllocations.getDefaultGraphicsAllocation()->isCompressionEnabled();

    auto &hwInfo = l0Devices[0]->getHwInfo();
    auto &l0GfxCoreHelper = l0Devices[0]->getNEODevice()->getRootDeviceEnvironment().getHelper<L0GfxCoreHelper>();
    if (l0GfxCoreHelper.usmCompressionSupported(hwInfo) && l0GfxCoreHelper.forceDefaultUsmCompressionSupport()) {
        EXPECT_TRUE(poolIsCompressed);
    } else {
        EXPECT_FALSE(poolIsCompressed);
    }

    {
        void *notAllocatedPoolPtr = mockDeviceMemAllocPool->pool;
        ze_result_t result = context->freeMem(notAllocatedPoolPtr);
        EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, result);
    }

    {
        void *ptr1Byte = nullptr;
        ze_device_mem_alloc_desc_t deviceDesc = {};
        ze_result_t result = context->allocDeviceMem(l0Devices[0], &deviceDesc, 1u, 0u, &ptr1Byte);
        EXPECT_TRUE(mockDeviceMemAllocPool->isInitialized());
        EXPECT_EQ(ZE_RESULT_SUCCESS, result);
        EXPECT_NE(nullptr, ptr1Byte);
        EXPECT_TRUE(mockDeviceMemAllocPool->isInPoolRange(ptr1Byte));
        EXPECT_EQ(1u, mockDeviceMemAllocPool->allocations.getNumAllocs());
        EXPECT_EQ(poolAllocationData, driverHandle->svmAllocsManager->getSVMAlloc(ptr1Byte));
        result = context->freeMem(ptr1Byte);
        EXPECT_EQ(ZE_RESULT_SUCCESS, result);
        EXPECT_EQ(0u, mockDeviceMemAllocPool->allocations.getNumAllocs());
    }

    {
        void *ptrCompressedHint = nullptr;
        ze_device_mem_alloc_desc_t deviceDesc = {};
        ze_memory_compression_hints_ext_desc_t externalMemoryDesc{};
        externalMemoryDesc.stype = ZE_STRUCTURE_TYPE_MEMORY_COMPRESSION_HINTS_EXT_DESC;
        externalMemoryDesc.flags = ZE_MEMORY_COMPRESSION_HINTS_EXT_FLAG_COMPRESSED;
        deviceDesc.pNext = &externalMemoryDesc;
        ze_result_t result = context->allocDeviceMem(l0Devices[0], &deviceDesc, 1u, 0u, &ptrCompressedHint);
        EXPECT_TRUE(mockDeviceMemAllocPool->isInitialized());
        EXPECT_EQ(ZE_RESULT_SUCCESS, result);
        EXPECT_NE(nullptr, ptrCompressedHint);
        const bool compressedHintApplied = l0GfxCoreHelper.usmCompressionSupported(hwInfo) &&
                                           l0Devices[0]->getNEODevice()->getGfxCoreHelper().isBufferSizeSuitableForCompression(1u);
        const bool pooled = !compressedHintApplied || mockDeviceMemAllocPool->isCompressed().value_or(false);
        EXPECT_EQ(pooled, mockDeviceMemAllocPool->isInPoolRange(ptrCompressedHint));
        EXPECT_EQ(pooled ? 1u : 0u, mockDeviceMemAllocPool->allocations.getNumAllocs());
        EXPECT_EQ(pooled, poolAllocationData == driverHandle->svmAllocsManager->getSVMAlloc(ptrCompressedHint));
        result = context->freeMem(ptrCompressedHint);
        EXPECT_EQ(ZE_RESULT_SUCCESS, result);
        EXPECT_EQ(0u, mockDeviceMemAllocPool->allocations.getNumAllocs());
    }

    {
        void *ptrUncompressedHint = nullptr;
        ze_device_mem_alloc_desc_t deviceDesc = {};
        ze_memory_compression_hints_ext_desc_t externalMemoryDesc{};
        externalMemoryDesc.stype = ZE_STRUCTURE_TYPE_MEMORY_COMPRESSION_HINTS_EXT_DESC;
        externalMemoryDesc.flags = ZE_MEMORY_COMPRESSION_HINTS_EXT_FLAG_UNCOMPRESSED;
        deviceDesc.pNext = &externalMemoryDesc;
        ze_result_t result = context->allocDeviceMem(l0Devices[0], &deviceDesc, 1u, 0u, &ptrUncompressedHint);
        EXPECT_TRUE(mockDeviceMemAllocPool->isInitialized());
        EXPECT_EQ(ZE_RESULT_SUCCESS, result);
        EXPECT_NE(nullptr, ptrUncompressedHint);
        const bool pooled = !context->isLockableMemoryRequiredForHostMapping(l0Devices[0]->getNEODevice()) && !mockDeviceMemAllocPool->isCompressed().value_or(false);
        EXPECT_EQ(pooled, mockDeviceMemAllocPool->isInPoolRange(ptrUncompressedHint));
        EXPECT_EQ(pooled ? 1u : 0u, mockDeviceMemAllocPool->allocations.getNumAllocs());
        EXPECT_EQ(pooled, poolAllocationData == driverHandle->svmAllocsManager->getSVMAlloc(ptrUncompressedHint));
        result = context->freeMem(ptrUncompressedHint);
        EXPECT_EQ(ZE_RESULT_SUCCESS, result);
        EXPECT_EQ(0u, mockDeviceMemAllocPool->allocations.getNumAllocs());
    }

    {
        void *ptrThreshold = nullptr;
        ze_device_mem_alloc_desc_t deviceDesc = {};
        ze_result_t result = context->allocDeviceMem(l0Devices[0], &deviceDesc, poolAllocationThreshold, 0u, &ptrThreshold);
        EXPECT_EQ(ZE_RESULT_SUCCESS, result);
        EXPECT_NE(nullptr, ptrThreshold);
        EXPECT_TRUE(mockDeviceMemAllocPool->isInPoolRange(ptrThreshold));
        EXPECT_EQ(1u, mockDeviceMemAllocPool->allocations.getNumAllocs());
        EXPECT_EQ(poolAllocationData, driverHandle->svmAllocsManager->getSVMAlloc(ptrThreshold));
        result = context->freeMem(ptrThreshold);
        EXPECT_EQ(ZE_RESULT_SUCCESS, result);
        EXPECT_EQ(0u, mockDeviceMemAllocPool->allocations.getNumAllocs());
    }

    {
        void *ptrOverThreshold = nullptr;
        ze_device_mem_alloc_desc_t deviceDesc = {};
        ze_result_t result = context->allocDeviceMem(l0Devices[0], &deviceDesc, poolAllocationThreshold + 1u, 0u, &ptrOverThreshold);
        EXPECT_EQ(ZE_RESULT_SUCCESS, result);
        EXPECT_NE(nullptr, ptrOverThreshold);
        EXPECT_FALSE(mockDeviceMemAllocPool->isInPoolRange(ptrOverThreshold));
        EXPECT_EQ(0u, mockDeviceMemAllocPool->allocations.getNumAllocs());
        EXPECT_NE(poolAllocationData, driverHandle->svmAllocsManager->getSVMAlloc(ptrOverThreshold));
        result = context->freeMem(ptrOverThreshold);
        EXPECT_EQ(ZE_RESULT_SUCCESS, result);
        EXPECT_EQ(0u, mockDeviceMemAllocPool->allocations.getNumAllocs());
    }

    {
        void *ptrFreeMemExt = nullptr;
        ze_device_mem_alloc_desc_t deviceDesc = {};
        ze_result_t result = context->allocDeviceMem(l0Devices[0], &deviceDesc, poolAllocationThreshold, 0u, &ptrFreeMemExt);
        EXPECT_EQ(ZE_RESULT_SUCCESS, result);
        EXPECT_NE(nullptr, ptrFreeMemExt);
        EXPECT_TRUE(mockDeviceMemAllocPool->isInPoolRange(ptrFreeMemExt));
        EXPECT_EQ(1u, mockDeviceMemAllocPool->allocations.getNumAllocs());
        EXPECT_EQ(poolAllocationData, driverHandle->svmAllocsManager->getSVMAlloc(ptrFreeMemExt));
        ze_memory_free_ext_desc_t memFreeDesc = {};
        memFreeDesc.freePolicy = ZE_DRIVER_MEMORY_FREE_POLICY_EXT_FLAG_DEFER_FREE;
        result = context->freeMemExt(&memFreeDesc, ptrFreeMemExt);
        EXPECT_EQ(ZE_RESULT_SUCCESS, result);
        EXPECT_EQ(0u, mockDeviceMemAllocPool->allocations.getNumAllocs());
    }
    {

        void *ptrExportMemory = nullptr;
        ze_device_mem_alloc_desc_t deviceDesc = {};
        ze_external_memory_export_desc_t externalMemoryDesc{};
        externalMemoryDesc.stype = ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_EXPORT_DESC;
        externalMemoryDesc.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_DMA_BUF;
        deviceDesc.pNext = &externalMemoryDesc;
        ze_result_t result = context->allocDeviceMem(l0Devices[0], &deviceDesc, poolAllocationThreshold, 0u, &ptrExportMemory);
        EXPECT_EQ(ZE_RESULT_SUCCESS, result);
        EXPECT_NE(nullptr, ptrExportMemory);
        EXPECT_FALSE(mockDeviceMemAllocPool->isInPoolRange(ptrExportMemory));
        EXPECT_EQ(0u, mockDeviceMemAllocPool->allocations.getNumAllocs());
        EXPECT_NE(poolAllocationData, driverHandle->svmAllocsManager->getSVMAlloc(ptrExportMemory));
        ze_memory_free_ext_desc_t memFreeDesc = {};
        memFreeDesc.freePolicy = ZE_DRIVER_MEMORY_FREE_POLICY_EXT_FLAG_DEFER_FREE;
        result = context->freeMemExt(&memFreeDesc, ptrExportMemory);
        EXPECT_EQ(ZE_RESULT_SUCCESS, result);
        EXPECT_EQ(0u, mockDeviceMemAllocPool->allocations.getNumAllocs());
    }
}

TEST_F(AllocUsmDeviceEnabledSinglePoolMemoryTest, givenPooledAllocationWhenCallingGetMemAddressRangeThenCorrectValuesAreReturned) {
    auto pool = l0Devices[0]->getNEODevice()->getDeviceUsmMemAllocPoolFacade().getPool();

    {
        auto mockDeviceMemAllocPool = reinterpret_cast<MockUsmMemAllocPool *>(pool);
        void *notAllocatedPoolPtr = mockDeviceMemAllocPool->pool;
        ze_result_t result = context->getMemAddressRange(notAllocatedPoolPtr, nullptr, nullptr);
        EXPECT_EQ(ZE_RESULT_ERROR_ADDRESS_NOT_FOUND, result);
    }

    void *pooledAllocation = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ze_result_t result = context->allocDeviceMem(l0Devices[0], &deviceDesc, poolAllocationThreshold, 0u, &pooledAllocation);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_NE(nullptr, pooledAllocation);
    EXPECT_TRUE(pool->isInPoolRange(pooledAllocation));

    const auto poolLookup = pool->lookupAlloc(pooledAllocation);

    size_t size = 0u;
    context->getMemAddressRange(pooledAllocation, nullptr, &size);
    EXPECT_GE(size, poolAllocationThreshold);
    EXPECT_EQ(poolLookup.pooledAllocationSize, size);

    void *basePtr = nullptr;
    context->getMemAddressRange(pooledAllocation, &basePtr, nullptr);
    EXPECT_NE(nullptr, basePtr);
    EXPECT_EQ(poolLookup.pooledAllocationBasePtr, basePtr);

    result = context->freeMem(pooledAllocation);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
}

TEST_F(AllocUsmDeviceEnabledSinglePoolMemoryTest, givenDrmDriverModelWhenOpeningIpcHandleFromPooledAllocationThenOffsetIsApplied) {
    auto mockDeviceMemAllocPool = reinterpret_cast<MockUsmMemAllocPool *>(l0Devices[0]->getNEODevice()->getDeviceUsmMemAllocPoolFacade().getPool());
    ASSERT_NE(nullptr, mockDeviceMemAllocPool);
    EXPECT_TRUE(mockDeviceMemAllocPool->isInitialized());
    executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(new NEO::OSInterface());
    executionEnvironment->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::make_unique<NEO::MockDriverModelDRM>());

    void *pooledAllocation = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ze_result_t result = context->allocDeviceMem(l0Devices[0], &deviceDesc, 1u, 0u, &pooledAllocation);
    auto poolAllocationData = driverHandle->svmAllocsManager->getSVMAlloc(mockDeviceMemAllocPool->pool);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_NE(nullptr, pooledAllocation);
    EXPECT_TRUE(mockDeviceMemAllocPool->isInPoolRange(pooledAllocation));
    EXPECT_EQ(poolAllocationData, driverHandle->svmAllocsManager->getSVMAlloc(pooledAllocation));
    const auto pooledAllocationOffset = ptrDiff(mockDeviceMemAllocPool->allocations.get(pooledAllocation)->address, castToUint64(mockDeviceMemAllocPool->pool));
    EXPECT_NE(0u, pooledAllocationOffset);

    ze_ipc_mem_handle_t ipcHandle{};
    result = context->getIpcMemHandle(pooledAllocation, nullptr, &ipcHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    IpcMemoryData &ipcData = *reinterpret_cast<IpcMemoryData *>(ipcHandle.data);
    EXPECT_EQ(pooledAllocationOffset, ipcData.poolOffset);

    ze_ipc_memory_flags_t ipcFlags{};
    void *ipcPointer = nullptr;
    result = context->openIpcMemHandle(driverHandle->devices[0]->toHandle(), ipcHandle, ipcFlags, &ipcPointer);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(ptrOffset(addrToPtr(0x1u), pooledAllocationOffset), ipcPointer);

    context->closeIpcMemHandle(addrToPtr(0x1u));

    result = context->freeMem(pooledAllocation);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
}

TEST_F(AllocUsmDeviceEnabledSinglePoolMemoryTest, givenDrmDriverModelWhenOpeningIpcHandleFromNotPooledAllocationThenOffsetIsNotApplied) {
    auto mockDeviceMemAllocPool = reinterpret_cast<MockUsmMemAllocPool *>(l0Devices[0]->getNEODevice()->getDeviceUsmMemAllocPoolFacade().getPool());
    ASSERT_NE(nullptr, mockDeviceMemAllocPool);
    EXPECT_TRUE(mockDeviceMemAllocPool->isInitialized());
    executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(new NEO::OSInterface());
    executionEnvironment->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::make_unique<NEO::MockDriverModelDRM>());

    {
        void *notAllocatedPoolPtr = mockDeviceMemAllocPool->pool;
        ze_ipc_mem_handle_t ipcHandle{};
        ze_result_t result = context->getIpcMemHandle(notAllocatedPoolPtr, nullptr, &ipcHandle);
        EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, result);
    }

    void *allocation = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    auto mockDevice = static_cast<MockDevice *>(l0Devices[0]->getNEODevice());
    auto &mockDeviceFacade = static_cast<MockUsmMemAllocPoolsFacade &>(mockDevice->getDeviceUsmMemAllocPoolFacade());
    auto tempDeviceMemAllocPool = mockDeviceFacade.pool.release();
    ze_result_t result = context->allocDeviceMem(l0Devices[0], &deviceDesc, 1u, 1u, &allocation);
    mockDeviceFacade.pool.reset(tempDeviceMemAllocPool);
    auto allocationData = driverHandle->svmAllocsManager->getSVMAlloc(mockDeviceMemAllocPool->pool);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_NE(nullptr, allocation);
    EXPECT_FALSE(mockDeviceMemAllocPool->isInPoolRange(allocation));
    EXPECT_NE(allocationData, driverHandle->svmAllocsManager->getSVMAlloc(allocation));

    ze_ipc_mem_handle_t ipcHandle{};
    result = context->getIpcMemHandle(allocation, nullptr, &ipcHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    IpcMemoryData &ipcData = *reinterpret_cast<IpcMemoryData *>(ipcHandle.data);
    EXPECT_EQ(0u, ipcData.poolOffset);

    ze_ipc_memory_flags_t ipcFlags{};
    void *ipcPointer = nullptr;
    result = context->openIpcMemHandle(driverHandle->devices[0]->toHandle(), ipcHandle, ipcFlags, &ipcPointer);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(addrToPtr(0x1u), ipcPointer);

    context->closeIpcMemHandle(addrToPtr(0x1u));

    result = context->freeMem(allocation);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
}

TEST_F(AllocUsmDeviceEnabledSinglePoolMemoryTest, givenInteriorPointerOfPooledAllocationWhenGettingIpcHandleThenPoolOffsetOfAllocationBaseIsUsed) {
    auto mockDeviceMemAllocPool = reinterpret_cast<MockUsmMemAllocPool *>(l0Devices[0]->getNEODevice()->getDeviceUsmMemAllocPoolFacade().getPool());
    ASSERT_NE(nullptr, mockDeviceMemAllocPool);

    void *pooledAllocation = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ze_result_t result = context->allocDeviceMem(l0Devices[0], &deviceDesc, 64u, 0u, &pooledAllocation);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_TRUE(mockDeviceMemAllocPool->isInPoolRange(pooledAllocation));

    ze_ipc_mem_handle_t ipcHandle{};
    result = context->getIpcMemHandle(ptrOffset(pooledAllocation, 1u), nullptr, &ipcHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    IpcMemoryData &ipcData = *reinterpret_cast<IpcMemoryData *>(ipcHandle.data);
    EXPECT_EQ(mockDeviceMemAllocPool->getOffsetInPool(pooledAllocation), ipcData.poolOffset);

    result = context->freeMem(pooledAllocation);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
}

TEST_F(AllocUsmDeviceEnabledSinglePoolMemoryTest, givenInteriorPointerOfPooledAllocationWhenGettingHandleForAddressRangeThenLocationIsWithinPoolAndChunkStaysReusable) {
    auto mockDeviceMemAllocPool = reinterpret_cast<MockUsmMemAllocPool *>(l0Devices[0]->getNEODevice()->getDeviceUsmMemAllocPoolFacade().getPool());
    ASSERT_NE(nullptr, mockDeviceMemAllocPool);
    auto &osInterface = executionEnvironment->rootDeviceEnvironments[0]->osInterface;
    osInterface = std::make_unique<NEO::OSInterface>();
    osInterface->setDriverModel(std::make_unique<NEO::MockDriverModelDRM>());
    auto mockMemoryManager = static_cast<MockMemoryManager *>(driverHandle->getMemoryManager());
    mockMemoryManager->obtainDmaBufFdResult = 42;

    void *pooledAllocation = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocDeviceMem(l0Devices[0], &deviceDesc, 64u, 0u, &pooledAllocation));
    ASSERT_TRUE(mockDeviceMemAllocPool->isInPoolRange(pooledAllocation));

    int fd = -1;
    ze_intel_mem_range_location_exp_properties_t location{ZE_INTEL_STRUCTURE_TYPE_MEM_RANGE_LOCATION_EXP_PROPERTIES};
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->getHandleForAddressRange(&fd, ptrOffset(pooledAllocation, 8u), 8u, ZE_INTEL_MEM_RANGE_HANDLE_TYPE_EXP_DMA_BUF_FD, &location));
    EXPECT_EQ(42, fd);
    EXPECT_EQ(mockDeviceMemAllocPool->pool, location.base);
    EXPECT_EQ(mockDeviceMemAllocPool->getOffsetInPool(pooledAllocation) + 8u, location.offset);
    EXPECT_EQ(mockDeviceMemAllocPool->allocation->getUnderlyingBufferSize(), location.size);
    EXPECT_FALSE(mockDeviceMemAllocPool->allocations.get(pooledAllocation)->isExported);

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(pooledAllocation));
}

TEST_F(AllocUsmDeviceEnabledSinglePoolMemoryTest, givenPointerToFreeSpaceOfPoolWhenGettingHandleForAddressRangeThenInvalidArgumentIsReturned) {
    auto mockDeviceMemAllocPool = reinterpret_cast<MockUsmMemAllocPool *>(l0Devices[0]->getNEODevice()->getDeviceUsmMemAllocPoolFacade().getPool());
    ASSERT_NE(nullptr, mockDeviceMemAllocPool);
    void *pooledAllocation = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocDeviceMem(l0Devices[0], &deviceDesc, 64u, 0u, &pooledAllocation));
    ASSERT_TRUE(mockDeviceMemAllocPool->isInPoolRange(pooledAllocation));
    auto freeSpaceInPool = pooledAllocation == mockDeviceMemAllocPool->pool ? ptrOffset(pooledAllocation, MemoryConstants::pageSize64k) : mockDeviceMemAllocPool->pool;
    ASSERT_TRUE(mockDeviceMemAllocPool->isInPoolRange(freeSpaceInPool));
    ASSERT_FALSE(mockDeviceMemAllocPool->lookupAlloc(freeSpaceInPool).isAllocatedInPool());

    int fd = -1;
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, context->getHandleForAddressRange(&fd, freeSpaceInPool, 1u, ZE_INTEL_MEM_RANGE_HANDLE_TYPE_EXP_DMA_BUF_FD, nullptr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(pooledAllocation));
}

TEST_F(AllocUsmDeviceEnabledSinglePoolMemoryTest, givenIpcHandleFromInteriorPointerOfNotPooledAllocationWhenFreeingAllocationThenIpcHandleIsReleased) {
    auto mockDeviceMemAllocPool = reinterpret_cast<MockUsmMemAllocPool *>(l0Devices[0]->getNEODevice()->getDeviceUsmMemAllocPoolFacade().getPool());
    ASSERT_NE(nullptr, mockDeviceMemAllocPool);

    void *allocation = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    auto mockDevice = static_cast<MockDevice *>(l0Devices[0]->getNEODevice());
    auto &mockDeviceFacade = static_cast<MockUsmMemAllocPoolsFacade &>(mockDevice->getDeviceUsmMemAllocPoolFacade());
    auto tempDeviceMemAllocPool = mockDeviceFacade.pool.release();
    ze_result_t result = context->allocDeviceMem(l0Devices[0], &deviceDesc, 64u, 0u, &allocation);
    mockDeviceFacade.pool.reset(tempDeviceMemAllocPool);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_FALSE(mockDeviceMemAllocPool->isInPoolRange(allocation));

    ze_ipc_mem_handle_t ipcHandle{};
    result = context->getIpcMemHandle(ptrOffset(allocation, 1u), nullptr, &ipcHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(1u, driverHandle->getIPCHandleMap().size());

    result = context->freeMem(allocation);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(0u, driverHandle->getIPCHandleMap().size());
}

TEST_F(AllocUsmDeviceEnabledSinglePoolMemoryTest, givenMultiplePooledAllocationsWithIpcHandlesWhenFreeingMemoryThenTrackingLivesUntilPoolCleanup) {
    auto mockDeviceMemAllocPool = reinterpret_cast<MockUsmMemAllocPool *>(l0Devices[0]->getNEODevice()->getDeviceUsmMemAllocPoolFacade().getPool());
    ASSERT_NE(nullptr, mockDeviceMemAllocPool);
    EXPECT_TRUE(mockDeviceMemAllocPool->isInitialized());

    void *allocation1 = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ze_result_t result = context->allocDeviceMem(l0Devices[0], &deviceDesc, 1u, 0u, &allocation1);
    auto poolAllocationData = driverHandle->svmAllocsManager->getSVMAlloc(mockDeviceMemAllocPool->pool);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_NE(nullptr, allocation1);
    EXPECT_TRUE(mockDeviceMemAllocPool->isInPoolRange(allocation1));
    EXPECT_EQ(poolAllocationData, driverHandle->svmAllocsManager->getSVMAlloc(allocation1));

    void *allocation2 = nullptr;
    result = context->allocDeviceMem(l0Devices[0], &deviceDesc, 1u, 0u, &allocation2);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_NE(nullptr, allocation2);
    EXPECT_TRUE(mockDeviceMemAllocPool->isInPoolRange(allocation2));
    EXPECT_EQ(poolAllocationData, driverHandle->svmAllocsManager->getSVMAlloc(allocation2));

    ze_ipc_mem_handle_t ipcHandle1{};
    result = context->getIpcMemHandle(allocation1, nullptr, &ipcHandle1);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    IpcMemoryData &ipcData1 = *reinterpret_cast<IpcMemoryData *>(ipcHandle1.data);
    EXPECT_EQ(mockDeviceMemAllocPool->getOffsetInPool(allocation1), ipcData1.poolOffset);

    ze_ipc_mem_handle_t ipcHandle2{};
    result = context->getIpcMemHandle(allocation1, nullptr, &ipcHandle2);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    IpcMemoryData &ipcData2 = *reinterpret_cast<IpcMemoryData *>(ipcHandle2.data);
    EXPECT_EQ(mockDeviceMemAllocPool->getOffsetInPool(allocation1), ipcData2.poolOffset);

    EXPECT_TRUE(0u != ipcData1.poolOffset || 0u != ipcData2.poolOffset); // at most one pooled allocation can have offset == 0

    auto &ipcHandleMap = driverHandle->getIPCHandleMap();
    ASSERT_EQ(1u, ipcHandleMap.size());
    auto ipcHandleTracking = ipcHandleMap.begin()->second;
    EXPECT_EQ(2u, ipcHandleTracking->refcnt);
    EXPECT_EQ(mockDeviceMemAllocPool->getPoolAddress(), ipcHandleTracking->ptr);

    result = context->freeMem(allocation1);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(1u, ipcHandleMap.size());
    result = context->freeMem(allocation2);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(1u, ipcHandleMap.size());

    mockDeviceMemAllocPool->cleanup();
    EXPECT_EQ(0u, ipcHandleMap.size());
}

TEST_F(AllocUsmDeviceEnabledSinglePoolMemoryTest, givenDeferFreePolicyWhenFreeingPooledAllocationsWithIpcHandlesThenTrackingLivesUntilPoolCleanup) {
    auto mockDeviceMemAllocPool = reinterpret_cast<MockUsmMemAllocPool *>(l0Devices[0]->getNEODevice()->getDeviceUsmMemAllocPoolFacade().getPool());
    ASSERT_NE(nullptr, mockDeviceMemAllocPool);
    EXPECT_TRUE(mockDeviceMemAllocPool->isInitialized());

    void *allocation1 = nullptr;
    void *allocation2 = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocDeviceMem(l0Devices[0], &deviceDesc, 1u, 0u, &allocation1));
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocDeviceMem(l0Devices[0], &deviceDesc, 1u, 0u, &allocation2));
    EXPECT_TRUE(mockDeviceMemAllocPool->isInPoolRange(allocation1));
    EXPECT_TRUE(mockDeviceMemAllocPool->isInPoolRange(allocation2));

    ze_ipc_mem_handle_t ipcHandle1{};
    ze_ipc_mem_handle_t ipcHandle2{};
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->getIpcMemHandle(allocation1, nullptr, &ipcHandle1));
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->getIpcMemHandle(allocation2, nullptr, &ipcHandle2));

    auto &ipcHandleMap = driverHandle->getIPCHandleMap();
    ASSERT_EQ(1u, ipcHandleMap.size());
    auto ipcHandleTracking = ipcHandleMap.begin()->second;
    EXPECT_EQ(2u, ipcHandleTracking->refcnt);
    EXPECT_EQ(mockDeviceMemAllocPool->getPoolAddress(), ipcHandleTracking->ptr);

    ze_memory_free_ext_desc_t memFreeDesc = {};
    memFreeDesc.freePolicy = ZE_DRIVER_MEMORY_FREE_POLICY_EXT_FLAG_DEFER_FREE;
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMemExt(&memFreeDesc, allocation1));
    EXPECT_EQ(1u, ipcHandleMap.size());

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMemExt(&memFreeDesc, allocation2));
    EXPECT_EQ(1u, ipcHandleMap.size());

    mockDeviceMemAllocPool->cleanup();
    EXPECT_EQ(0u, ipcHandleMap.size());
}

TEST_F(AllocUsmDeviceEnabledSinglePoolMemoryTest, givenIpcHandleOfPooledAllocationWhenFreeingSiblingAllocationThenTrackingIsNotReleased) {
    auto mockDeviceMemAllocPool = reinterpret_cast<MockUsmMemAllocPool *>(l0Devices[0]->getNEODevice()->getDeviceUsmMemAllocPoolFacade().getPool());
    ASSERT_NE(nullptr, mockDeviceMemAllocPool);

    void *exported = nullptr;
    void *sibling = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocDeviceMem(l0Devices[0], &deviceDesc, 1u, 0u, &exported));
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocDeviceMem(l0Devices[0], &deviceDesc, 1u, 0u, &sibling));
    EXPECT_TRUE(mockDeviceMemAllocPool->isInPoolRange(exported));
    EXPECT_TRUE(mockDeviceMemAllocPool->isInPoolRange(sibling));

    ze_ipc_mem_handle_t ipcHandle{};
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->getIpcMemHandle(exported, nullptr, &ipcHandle));
    auto &ipcHandleMap = driverHandle->getIPCHandleMap();
    ASSERT_EQ(1u, ipcHandleMap.size());

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(sibling));
    EXPECT_EQ(1u, ipcHandleMap.size());

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->putIpcMemHandle(ipcHandle));
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(exported));
}

TEST_F(AllocUsmDeviceEnabledSinglePoolMemoryTest, givenIpcHandleOfPooledAllocationWhenPuttingHandleThenTrackingIsNotReleased) {
    auto mockDeviceMemAllocPool = reinterpret_cast<MockUsmMemAllocPool *>(l0Devices[0]->getNEODevice()->getDeviceUsmMemAllocPoolFacade().getPool());
    ASSERT_NE(nullptr, mockDeviceMemAllocPool);

    void *allocation = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocDeviceMem(l0Devices[0], &deviceDesc, 1u, 0u, &allocation));
    EXPECT_TRUE(mockDeviceMemAllocPool->isInPoolRange(allocation));

    ze_ipc_mem_handle_t ipcHandle{};
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->getIpcMemHandle(allocation, nullptr, &ipcHandle));
    auto &ipcHandleMap = driverHandle->getIPCHandleMap();
    ASSERT_EQ(1u, ipcHandleMap.size());

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->putIpcMemHandle(ipcHandle));
    EXPECT_EQ(1u, ipcHandleMap.size());

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(allocation));
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->putIpcMemHandle(ipcHandle));
    EXPECT_EQ(1u, ipcHandleMap.size());

    mockDeviceMemAllocPool->cleanup();
    EXPECT_EQ(0u, ipcHandleMap.size());
}

TEST_F(AllocUsmDeviceEnabledSinglePoolMemoryTest, givenIpcTrackingOfPooledAndExportedNotPooledAllocationsWhenCleaningUpPoolThenOnlyTrackingOfThatPoolIsReleased) {
    auto mockDeviceMemAllocPool = reinterpret_cast<MockUsmMemAllocPool *>(l0Devices[0]->getNEODevice()->getDeviceUsmMemAllocPoolFacade().getPool());
    ASSERT_NE(nullptr, mockDeviceMemAllocPool);

    void *pooledAllocation = nullptr;
    void *notPooledAllocation = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocDeviceMem(l0Devices[0], &deviceDesc, 1u, 0u, &pooledAllocation));
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocDeviceMem(l0Devices[0], &deviceDesc, poolAllocationThreshold + 1u, 0u, &notPooledAllocation));
    EXPECT_TRUE(mockDeviceMemAllocPool->isInPoolRange(pooledAllocation));
    EXPECT_FALSE(mockDeviceMemAllocPool->isInPoolRange(notPooledAllocation));

    ze_ipc_mem_handle_t pooledHandle{};
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->getIpcMemHandle(pooledAllocation, nullptr, &pooledHandle));
    auto &ipcHandleMap = driverHandle->getIPCHandleMap();
    ASSERT_EQ(1u, ipcHandleMap.size());

    driverHandle->svmAllocsManager->getSVMAlloc(notPooledAllocation)->isExportedAllocation = true;
    auto notPooledTracking = new IpcHandleTracking;
    notPooledTracking->alloc = driverHandle->svmAllocsManager->getSVMAlloc(notPooledAllocation)->gpuAllocations.getDefaultGraphicsAllocation();
    notPooledTracking->refcnt = 1;
    notPooledTracking->ptr = castToUint64(notPooledAllocation);
    ipcHandleMap.emplace(std::numeric_limits<uint64_t>::max() - 1, notPooledTracking);

    auto secondBankTracking = new IpcHandleTracking;
    secondBankTracking->alloc = driverHandle->svmAllocsManager->getSVMAlloc(mockDeviceMemAllocPool->pool)->gpuAllocations.getDefaultGraphicsAllocation();
    secondBankTracking->refcnt = 1;
    secondBankTracking->handleId = 1;
    secondBankTracking->ptr = mockDeviceMemAllocPool->getPoolAddress();
    secondBankTracking->pooled = true;
    ipcHandleMap.emplace(std::numeric_limits<uint64_t>::max(), secondBankTracking);

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(pooledAllocation));
    mockDeviceMemAllocPool->cleanup();
    ASSERT_EQ(1u, ipcHandleMap.size());
    EXPECT_EQ(castToUint64(notPooledAllocation), ipcHandleMap.begin()->second->ptr);

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(notPooledAllocation));
    EXPECT_EQ(0u, ipcHandleMap.size());
}

TEST_F(AllocUsmDeviceEnabledSinglePoolMemoryTest, givenDeferFreePolicyWhenFreeingNotPooledAllocationWithIpcHandleThenHandleIsReleased) {
    auto mockDeviceMemAllocPool = reinterpret_cast<MockUsmMemAllocPool *>(l0Devices[0]->getNEODevice()->getDeviceUsmMemAllocPoolFacade().getPool());
    ASSERT_NE(nullptr, mockDeviceMemAllocPool);
    EXPECT_TRUE(mockDeviceMemAllocPool->isInitialized());

    void *allocation = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocDeviceMem(l0Devices[0], &deviceDesc, poolAllocationThreshold + 1u, 0u, &allocation));
    EXPECT_FALSE(mockDeviceMemAllocPool->isInPoolRange(allocation));

    ze_ipc_mem_handle_t ipcHandle{};
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->getIpcMemHandle(allocation, nullptr, &ipcHandle));

    auto &ipcHandleMap = driverHandle->getIPCHandleMap();
    ASSERT_EQ(1u, ipcHandleMap.size());
    EXPECT_EQ(castToUint64(allocation), ipcHandleMap.begin()->second->ptr);

    ze_memory_free_ext_desc_t memFreeDesc = {};
    memFreeDesc.freePolicy = ZE_DRIVER_MEMORY_FREE_POLICY_EXT_FLAG_DEFER_FREE;
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMemExt(&memFreeDesc, allocation));
    EXPECT_EQ(0u, ipcHandleMap.size());
}

TEST_F(AllocUsmDeviceEnabledSinglePoolMemoryTest, givenIpcExportedPooledAllocationWhenFreeingThenChunkIsNotReused) {
    auto mockDeviceMemAllocPool = reinterpret_cast<MockUsmMemAllocPool *>(l0Devices[0]->getNEODevice()->getDeviceUsmMemAllocPoolFacade().getPool());
    ASSERT_NE(nullptr, mockDeviceMemAllocPool);

    void *exportedAllocation = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocDeviceMem(l0Devices[0], &deviceDesc, 1u, 0u, &exportedAllocation));
    ASSERT_TRUE(mockDeviceMemAllocPool->isInPoolRange(exportedAllocation));

    ze_ipc_mem_handle_t ipcHandle{};
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->getIpcMemHandle(exportedAllocation, nullptr, &ipcHandle));
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->freeMem(exportedAllocation));

    void *nextAllocation = nullptr;
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocDeviceMem(l0Devices[0], &deviceDesc, 1u, 0u, &nextAllocation));
    EXPECT_TRUE(mockDeviceMemAllocPool->isInPoolRange(nextAllocation));
    EXPECT_NE(exportedAllocation, nextAllocation);

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(nextAllocation));
}

TEST_F(AllocUsmDeviceEnabledSinglePoolMemoryTest, givenIpcExportedPooledAllocationWhenDeferFreeingThenChunkIsNotReused) {
    auto mockDeviceMemAllocPool = reinterpret_cast<MockUsmMemAllocPool *>(l0Devices[0]->getNEODevice()->getDeviceUsmMemAllocPoolFacade().getPool());
    ASSERT_NE(nullptr, mockDeviceMemAllocPool);

    void *exportedAllocation = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocDeviceMem(l0Devices[0], &deviceDesc, 1u, 0u, &exportedAllocation));
    ASSERT_TRUE(mockDeviceMemAllocPool->isInPoolRange(exportedAllocation));

    ze_ipc_mem_handle_t ipcHandle{};
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->getIpcMemHandle(exportedAllocation, nullptr, &ipcHandle));

    ze_memory_free_ext_desc_t memFreeDesc = {};
    memFreeDesc.freePolicy = ZE_DRIVER_MEMORY_FREE_POLICY_EXT_FLAG_DEFER_FREE;
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->freeMemExt(&memFreeDesc, exportedAllocation));
    mockDeviceMemAllocPool->reclaimDeferredFreeChunks();

    void *nextAllocation = nullptr;
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocDeviceMem(l0Devices[0], &deviceDesc, 1u, 0u, &nextAllocation));
    EXPECT_TRUE(mockDeviceMemAllocPool->isInPoolRange(nextAllocation));
    EXPECT_NE(exportedAllocation, nextAllocation);

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(nextAllocation));
}

TEST_F(AllocUsmMultiDeviceEnabledSinglePoolMemoryTest, givenPeerAccessDisabledWhenMakingPooledAllocationResidentOnPeerThenUnsupportedFeatureIsReturned) {
    initDriverImp();
    auto mockDeviceMemAllocPool = reinterpret_cast<MockUsmMemAllocPool *>(l0Devices[0]->getNEODevice()->getDeviceUsmMemAllocPoolFacade().getPool());
    ASSERT_NE(nullptr, mockDeviceMemAllocPool);

    void *allocation = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocDeviceMem(l0Devices[0], &deviceDesc, 1u, 0u, &allocation));
    ASSERT_TRUE(mockDeviceMemAllocPool->isInPoolRange(allocation));

    l0Devices[0]->getNEODevice()->setPeerAccess(*l0Devices[1]->getNEODevice(), false);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, context->makeMemoryResident(l0Devices[1], allocation, 1u));

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(allocation));
    context->destroy();
}

TEST_F(AllocUsmMultiDeviceEnabledSinglePoolMemoryTest, givenPooledAllocationWhenCallingResidencyOperationsThenSkipIfAllowed) {
    initDriverImp();
    auto mockDeviceMemAllocPool = reinterpret_cast<MockUsmMemAllocPool *>(l0Devices[0]->getNEODevice()->getDeviceUsmMemAllocPoolFacade().getPool());
    ASSERT_NE(nullptr, mockDeviceMemAllocPool);
    EXPECT_TRUE(mockDeviceMemAllocPool->isInitialized());
    mockDeviceMemAllocPool->trackResidency = true;

    void *allocation = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ze_result_t result = context->allocDeviceMem(l0Devices[0], &deviceDesc, 1u, 0u, &allocation);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_NE(nullptr, allocation);
    EXPECT_TRUE(mockDeviceMemAllocPool->isInPoolRange(allocation));

    void *secondAlloc = nullptr;
    result = context->allocDeviceMem(l0Devices[0], &deviceDesc, 1u, 0u, &secondAlloc);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_NE(nullptr, secondAlloc);
    EXPECT_TRUE(mockDeviceMemAllocPool->isInPoolRange(secondAlloc));

    auto mockMemoryOperationsHandler = static_cast<MockMemoryOperations *>(l0Devices[0]->getNEODevice()->getRootDeviceEnvironment().memoryOperationsInterface.get());
    auto mockMemoryOperationsHandler2 = static_cast<MockMemoryOperations *>(l0Devices[1]->getNEODevice()->getRootDeviceEnvironment().memoryOperationsInterface.get());
    auto expectedMakeResidentCount = mockMemoryOperationsHandler->makeResidentCalledCount.load();
    auto expectedMakeResidentCount2 = mockMemoryOperationsHandler2->makeResidentCalledCount.load();
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->makeMemoryResident(l0Devices[0], allocation, 1u));
    EXPECT_EQ(++expectedMakeResidentCount, mockMemoryOperationsHandler->makeResidentCalledCount);
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->makeMemoryResident(l0Devices[0], secondAlloc, 1u));
    EXPECT_EQ(expectedMakeResidentCount, mockMemoryOperationsHandler->makeResidentCalledCount);
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->makeMemoryResident(l0Devices[1], allocation, 1u));
    EXPECT_EQ(++expectedMakeResidentCount2, mockMemoryOperationsHandler2->makeResidentCalledCount);
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->makeMemoryResident(l0Devices[1], secondAlloc, 1u));
    EXPECT_EQ(expectedMakeResidentCount2, mockMemoryOperationsHandler2->makeResidentCalledCount);

    std::unique_ptr<UsmMemAllocPool> tempPoolSwap;
    auto mockNeoDevice = reinterpret_cast<MockDevice *>(l0Devices[0]->getNEODevice());
    auto &mockNeoDeviceFacade = static_cast<MockUsmMemAllocPoolsFacade &>(mockNeoDevice->getDeviceUsmMemAllocPoolFacade());
    std::swap(tempPoolSwap, mockNeoDeviceFacade.pool);

    void *nonPooledPtr = nullptr;
    result = context->allocDeviceMem(l0Devices[0], &deviceDesc, 1u, 0u, &nonPooledPtr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_NE(nullptr, nonPooledPtr);
    EXPECT_FALSE(mockDeviceMemAllocPool->isInPoolRange(nonPooledPtr));
    std::swap(tempPoolSwap, mockNeoDeviceFacade.pool);

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->makeMemoryResident(l0Devices[0], nonPooledPtr, 1u));
    EXPECT_EQ(++expectedMakeResidentCount, mockMemoryOperationsHandler->makeResidentCalledCount);
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->makeMemoryResident(l0Devices[1], nonPooledPtr, 1u));
    EXPECT_EQ(++expectedMakeResidentCount2, mockMemoryOperationsHandler2->makeResidentCalledCount);
    auto expectedEvictMemoryCallCount = mockMemoryOperationsHandler->evictCalledCount.load();
    auto expectedEvictMemoryCallCount2 = mockMemoryOperationsHandler2->evictCalledCount.load();
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->evictMemory(l0Devices[0], nonPooledPtr, 1u));
    EXPECT_EQ(++expectedEvictMemoryCallCount, mockMemoryOperationsHandler->evictCalledCount);

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->evictMemory(l0Devices[1], allocation, 1u));
    EXPECT_EQ(expectedEvictMemoryCallCount2, mockMemoryOperationsHandler2->evictCalledCount);
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->evictMemory(l0Devices[1], secondAlloc, 1u));
    EXPECT_EQ(++expectedEvictMemoryCallCount2, mockMemoryOperationsHandler2->evictCalledCount);
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->evictMemory(l0Devices[0], secondAlloc, 1u));
    EXPECT_EQ(expectedEvictMemoryCallCount, mockMemoryOperationsHandler->evictCalledCount);
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->evictMemory(l0Devices[0], allocation, 1u));
    EXPECT_EQ(++expectedEvictMemoryCallCount, mockMemoryOperationsHandler->evictCalledCount);

    // already evicted
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->evictMemory(l0Devices[0], allocation, 1u));
    EXPECT_EQ(expectedEvictMemoryCallCount, mockMemoryOperationsHandler->evictCalledCount);
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->evictMemory(l0Devices[1], allocation, 1u));
    EXPECT_EQ(expectedEvictMemoryCallCount2, mockMemoryOperationsHandler2->evictCalledCount);

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(allocation));
    // not allocated pool ptr
    EXPECT_TRUE(mockDeviceMemAllocPool->isInPoolRange(allocation));
    EXPECT_FALSE(mockDeviceMemAllocPool->lookupAlloc(allocation).isAllocatedInPool());
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, context->evictMemory(l0Devices[0], allocation, 1u));
    EXPECT_EQ(expectedEvictMemoryCallCount, mockMemoryOperationsHandler->evictCalledCount);

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(nonPooledPtr));
    context->destroy();
}

TEST_F(AllocUsmMultiDeviceEnabledSinglePoolMemoryTest, givenPooledChunkWhenMakingItResidentOnPeerDeviceThenPeerPoolAllocationIsUsedOnlyForLiveChunkAndResidencyIsRecordedOnSuccess) {
    initDriverImp();
    auto mockDeviceMemAllocPool = reinterpret_cast<MockUsmMemAllocPool *>(l0Devices[0]->getNEODevice()->getDeviceUsmMemAllocPoolFacade().getPool());
    ASSERT_NE(nullptr, mockDeviceMemAllocPool);
    mockDeviceMemAllocPool->trackResidency = true;
    auto poolBase = reinterpret_cast<void *>(mockDeviceMemAllocPool->getPoolAddress());

    void *freedAllocation = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->allocDeviceMem(l0Devices[0], &deviceDesc, 1u, 0u, &freedAllocation));
    ASSERT_NE(nullptr, freedAllocation);
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(freedAllocation));
    ASSERT_TRUE(mockDeviceMemAllocPool->isInPoolRange(freedAllocation));
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, context->makeMemoryResident(l0Devices[1], freedAllocation, 1u));
    EXPECT_EQ(nullptr, driverHandle->findPeerAllocation(l0Devices[1], poolBase));

    void *allocation = nullptr;
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->allocDeviceMem(l0Devices[0], &deviceDesc, 1u, 0u, &allocation));
    ASSERT_NE(nullptr, allocation);
    ASSERT_TRUE(mockDeviceMemAllocPool->isInPoolRange(allocation));

    auto peerNeoDevice = l0Devices[1]->getNEODevice();
    auto peerMemoryOperationsHandler = static_cast<MockMemoryOperations *>(peerNeoDevice->getRootDeviceEnvironment().memoryOperationsInterface.get());
    peerMemoryOperationsHandler->captureGfxAllocationsForMakeResident = true;
    peerMemoryOperationsHandler->makeResidentResult = NEO::MemoryOperationsStatus::failed;
    auto expectedMakeResidentCount = peerMemoryOperationsHandler->makeResidentCalledCount.load();

    EXPECT_EQ(ZE_RESULT_ERROR_DEVICE_LOST, context->makeMemoryResident(l0Devices[1], allocation, 1u));
    EXPECT_EQ(++expectedMakeResidentCount, peerMemoryOperationsHandler->makeResidentCalledCount);
    EXPECT_EQ(0u, mockDeviceMemAllocPool->residencyCounts[peerNeoDevice]);
    EXPECT_EQ(0u, mockDeviceMemAllocPool->residentPoolAllocations.count(peerNeoDevice));

    peerMemoryOperationsHandler->makeResidentResult = NEO::MemoryOperationsStatus::success;
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->makeMemoryResident(l0Devices[1], allocation, 1u));
    EXPECT_EQ(++expectedMakeResidentCount, peerMemoryOperationsHandler->makeResidentCalledCount);
    EXPECT_EQ(1u, mockDeviceMemAllocPool->residencyCounts[peerNeoDevice]);

    auto peerAllocation = driverHandle->findPeerAllocation(l0Devices[1], poolBase);
    ASSERT_NE(nullptr, peerAllocation);
    EXPECT_NE(mockDeviceMemAllocPool->allocation, peerAllocation);
    ASSERT_EQ(1u, peerMemoryOperationsHandler->gfxAllocationsForMakeResident.size());
    EXPECT_EQ(peerAllocation, peerMemoryOperationsHandler->gfxAllocationsForMakeResident[0]);

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->evictMemory(l0Devices[1], allocation, 1u));
    EXPECT_EQ(0u, peerMemoryOperationsHandler->gfxAllocationsForMakeResident.size());

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(allocation));
    context->destroy();
}

using AllocUsmSubDeviceEnabledSinglePoolMemoryTest = AllocUsmPoolMemoryTest<0, 1, 0, false, true, Mock<L0::DriverHandle>, 2>;
TEST_F(AllocUsmSubDeviceEnabledSinglePoolMemoryTest, givenPooledAllocationWhenMakingItResidentOnSubDeviceThenOwningDeviceAllocationIsUsed) {
    auto rootL0Device = l0Devices[0];
    uint32_t subDeviceCount = 0u;
    ASSERT_EQ(ZE_RESULT_SUCCESS, rootL0Device->getSubDevices(&subDeviceCount, nullptr));
    ASSERT_NE(0u, subDeviceCount);
    std::vector<ze_device_handle_t> subDeviceHandles(subDeviceCount);
    ASSERT_EQ(ZE_RESULT_SUCCESS, rootL0Device->getSubDevices(&subDeviceCount, subDeviceHandles.data()));
    auto subDevice = L0::Device::fromHandle(subDeviceHandles[0]);

    auto mockDeviceMemAllocPool = reinterpret_cast<MockUsmMemAllocPool *>(rootL0Device->getNEODevice()->getDeviceUsmMemAllocPoolFacade().getPool());
    ASSERT_NE(nullptr, mockDeviceMemAllocPool);
    mockDeviceMemAllocPool->trackResidency = true;
    EXPECT_EQ(nullptr, subDevice->getNEODevice()->getDeviceUsmMemAllocPoolFacade().getPool());

    void *allocation = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->allocDeviceMem(rootL0Device, &deviceDesc, 1u, 0u, &allocation));
    ASSERT_NE(nullptr, allocation);
    ASSERT_TRUE(mockDeviceMemAllocPool->isInPoolRange(allocation));

    auto memoryOperationsHandler = static_cast<MockMemoryOperations *>(subDevice->getNEODevice()->getRootDeviceEnvironment().memoryOperationsInterface.get());
    memoryOperationsHandler->captureGfxAllocationsForMakeResident = true;

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->makeMemoryResident(subDeviceHandles[0], allocation, 1u));

    ASSERT_EQ(1u, memoryOperationsHandler->gfxAllocationsForMakeResident.size());
    EXPECT_EQ(mockDeviceMemAllocPool->allocation, memoryOperationsHandler->gfxAllocationsForMakeResident[0]);
    auto poolBase = reinterpret_cast<void *>(mockDeviceMemAllocPool->getPoolAddress());
    EXPECT_EQ(nullptr, driverHandle->findPeerAllocation(subDevice, poolBase));
    EXPECT_EQ(nullptr, driverHandle->findPeerAllocation(rootL0Device, poolBase));

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->evictMemory(subDeviceHandles[0], allocation, 1u));
    EXPECT_EQ(0u, memoryOperationsHandler->gfxAllocationsForMakeResident.size());

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(allocation));
}

TEST_F(AllocUsmMultiDeviceNoPeerImportSinglePoolMemoryTest, givenPeerAllocationUnavailableWhenMakingPooledAllocationResidentOnPeerDeviceThenErrorIsReturned) {
    initDriverImp();
    auto mockDeviceMemAllocPool = reinterpret_cast<MockUsmMemAllocPool *>(l0Devices[0]->getNEODevice()->getDeviceUsmMemAllocPoolFacade().getPool());
    ASSERT_NE(nullptr, mockDeviceMemAllocPool);
    mockDeviceMemAllocPool->trackResidency = true;

    void *allocation = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->allocDeviceMem(l0Devices[0], &deviceDesc, 1u, 0u, &allocation));
    ASSERT_NE(nullptr, allocation);
    ASSERT_TRUE(mockDeviceMemAllocPool->isInPoolRange(allocation));

    auto peerMemoryOperationsHandler = static_cast<MockMemoryOperations *>(l0Devices[1]->getNEODevice()->getRootDeviceEnvironment().memoryOperationsInterface.get());
    auto expectedMakeResidentCount = peerMemoryOperationsHandler->makeResidentCalledCount.load();

    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, context->makeMemoryResident(l0Devices[1], allocation, 1u));
    EXPECT_EQ(expectedMakeResidentCount, peerMemoryOperationsHandler->makeResidentCalledCount);

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(allocation));
    context->destroy();
}

TEST_F(AllocUsmDeviceEnabledSinglePoolMemoryTest, givenDeviceUsmPoolWhenInitializedThenResidencyIsTracked) {
    auto neoDevice = l0Devices[0]->getNEODevice();
    EXPECT_TRUE(reinterpret_cast<MockUsmMemAllocPool *>(neoDevice->getDeviceUsmMemAllocPoolFacade().getPool())->trackResidency);
}

using AllocUsmDeviceEnabledMemoryNewVersionTest = AllocUsmPoolMemoryTest<-1, 1, 1>;

TEST_F(AllocUsmDeviceEnabledMemoryNewVersionTest, givenDeviceUsmPoolManagerWhenInitializedThenResidencyIsTracked) {
    auto neoDevice = l0Devices[0]->getNEODevice();
    EXPECT_TRUE(reinterpret_cast<MockUsmMemAllocPoolsManager *>(neoDevice->getDeviceUsmMemAllocPoolFacade().getPoolManager())->trackResidency);
}

TEST_F(AllocUsmDeviceEnabledMemoryNewVersionTest, givenEmptyDevicePoolWhenRecycledDeviceMemoryIsReleasedThenItIsCountedAsRecycledUntilItIsReleased) {
    auto neoDevice = driverHandle->devices[0]->getNEODevice();
    auto usmMemAllocPoolsManager = neoDevice->getDeviceUsmMemAllocPoolFacade().getPoolManager();
    ASSERT_NE(nullptr, usmMemAllocPoolsManager);
    ze_device_mem_alloc_desc_t deviceAllocDesc{};
    void *allocation = nullptr;
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocDeviceMem(driverHandle->devices[0]->toHandle(), &deviceAllocDesc, 1u, 0u, &allocation));
    const auto poolSize = usmMemAllocPoolsManager->getPoolContainingAlloc(allocation).pool->getPoolSize();
    EXPECT_EQ(0u, driverHandle->getRecycledDeviceMemorySize(*neoDevice));

    ASSERT_EQ(ZE_RESULT_SUCCESS, context->freeMem(allocation));
    EXPECT_EQ(poolSize, driverHandle->getRecycledDeviceMemorySize(*neoDevice));

    EXPECT_TRUE(driverHandle->releaseRecycledDeviceMemory(*neoDevice));
    EXPECT_EQ(0u, usmMemAllocPoolsManager->getEmptyPoolsSize());
    EXPECT_EQ(0u, driverHandle->getRecycledDeviceMemorySize(*neoDevice));
}

TEST_F(AllocUsmDeviceEnabledMemoryNewVersionTest, givenEmptyDevicePoolAndDeviceAllocationCacheWhenRecycledDeviceMemoryIsReleasedThenPoolBackingSavedForReuseIsReleasedToo) {
    DebugManagerStateRestore restorer;
    NEO::debugManager.flags.ExperimentalEnableDeviceAllocationCache.set(1);
    NEO::debugManager.flags.RecycledDeviceMemoryReleaseTimeoutMs.set(0);
    auto neoDevice = driverHandle->devices[0]->getNEODevice();
    neoDevice->usmReuseInfo.init(MemoryConstants::gigaByte, NEO::UsmReuseInfo::notLimited);
    driverHandle->svmAllocsManager->initUsmAllocationsCaches({neoDevice});
    ze_device_mem_alloc_desc_t deviceAllocDesc{};
    void *allocation = nullptr;
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocDeviceMem(driverHandle->devices[0]->toHandle(), &deviceAllocDesc, 1u, 0u, &allocation));
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->freeMem(allocation));
    ASSERT_NE(0u, driverHandle->getRecycledDeviceMemorySize(*neoDevice));

    EXPECT_TRUE(driverHandle->releaseRecycledDeviceMemory(*neoDevice));

    EXPECT_EQ(0u, driverHandle->getRecycledDeviceMemorySize(*neoDevice));
}

TEST_F(AllocUsmDeviceEnabledMemoryNewVersionTest, givenContextWhenAllocatingAndFreeingDeviceUsmThenPoolingIsUsed) {
    executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(new NEO::OSInterface());
    executionEnvironment->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::make_unique<NEO::MockDriverModelDRM>());
    auto usmMemAllocPoolsManager = driverHandle->devices[0]->getNEODevice()->getDeviceUsmMemAllocPoolFacade().getPoolManager();
    ASSERT_NE(nullptr, usmMemAllocPoolsManager);
    auto deviceHandle = driverHandle->devices[0]->toHandle();
    ze_device_mem_alloc_desc_t deviceAllocDesc{};
    void *allocation = nullptr;
    ze_result_t result = context->allocDeviceMem(deviceHandle, &deviceAllocDesc, 1u, 0u, &allocation);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_NE(nullptr, allocation);
    EXPECT_TRUE(usmMemAllocPoolsManager->isInitialized());
    const auto allocationLookup = usmMemAllocPoolsManager->getPoolContainingAlloc(allocation);
    ASSERT_NE(nullptr, allocationLookup.pool);
    EXPECT_EQ(allocation, allocationLookup.pooledAllocationBasePtr);
    EXPECT_EQ(1u, allocationLookup.pooledAllocationSize);
    ze_ipc_mem_handle_t ipcHandle{};
    result = context->getIpcMemHandle(allocation, nullptr, &ipcHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    IpcMemoryData &ipcData = *reinterpret_cast<IpcMemoryData *>(ipcHandle.data);
    auto pooledAllocationOffset = allocationLookup.pool->getOffsetInPool(allocation);
    EXPECT_EQ(pooledAllocationOffset, ipcData.poolOffset);

    ze_ipc_memory_flags_t ipcFlags{};
    void *ipcPointer = nullptr;
    result = context->openIpcMemHandle(driverHandle->devices[0]->toHandle(), ipcHandle, ipcFlags, &ipcPointer);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(ptrOffset(addrToPtr(0x1u), pooledAllocationOffset), ipcPointer);

    result = context->closeIpcMemHandle(addrToPtr(0x1u));
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    result = context->freeMem(allocation);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    for (auto poolInfo : PoolInfo::getPoolInfos(driverHandle->devices[0]->getGfxCoreHelper())) {
        void *allocation = nullptr;
        auto sizeToAllocate = (poolInfo.minServicedSize + poolInfo.maxServicedSize) / 2;
        result = context->allocDeviceMem(deviceHandle, &deviceAllocDesc, sizeToAllocate, 0u, &allocation);
        EXPECT_EQ(ZE_RESULT_SUCCESS, result);
        EXPECT_NE(nullptr, allocation);
        auto lookupResult = usmMemAllocPoolsManager->getPoolContainingAlloc(allocation);
        EXPECT_NE(nullptr, lookupResult.pool);
        EXPECT_EQ(allocation, lookupResult.pooledAllocationBasePtr);

        auto allocationSizeReportedByPool = lookupResult.pooledAllocationSize;
        EXPECT_GE(allocationSizeReportedByPool, poolInfo.minServicedSize);
        EXPECT_LE(allocationSizeReportedByPool, poolInfo.maxServicedSize);
        EXPECT_EQ(allocationSizeReportedByPool, sizeToAllocate);
    }

    {
        auto maxPooledSize = PoolInfo::getPoolInfos(driverHandle->devices[0]->getGfxCoreHelper()).back().maxServicedSize;
        void *allocationOverLimit = nullptr;
        result = context->allocDeviceMem(deviceHandle, &deviceAllocDesc, maxPooledSize + 1, 0u, &allocationOverLimit);
        EXPECT_EQ(ZE_RESULT_SUCCESS, result);
        EXPECT_NE(nullptr, allocationOverLimit);
        auto pool = usmMemAllocPoolsManager->getPoolContainingAlloc(allocationOverLimit).pool;
        EXPECT_EQ(nullptr, pool);
        context->freeMem(allocationOverLimit);
    }
}

TEST_F(AllocUsmDeviceEnabledMemoryNewVersionTest, givenPoolManagerAndDeferFreePolicyWhenFreeingPooledAllocationWithIpcHandleThenHandleIsReleasedAtPoolCleanup) {
    executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(new NEO::OSInterface());
    executionEnvironment->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::make_unique<NEO::MockDriverModelDRM>());
    auto usmMemAllocPoolsManager = l0Devices[0]->getNEODevice()->getDeviceUsmMemAllocPoolFacade().getPoolManager();
    ASSERT_NE(nullptr, usmMemAllocPoolsManager);

    void *allocation = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocDeviceMem(l0Devices[0], &deviceDesc, 1u, 0u, &allocation));
    const auto allocationLookup = usmMemAllocPoolsManager->getPoolContainingAlloc(allocation);
    ASSERT_TRUE(allocationLookup.isAllocatedInPool());

    ze_ipc_mem_handle_t ipcHandle{};
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->getIpcMemHandle(allocation, nullptr, &ipcHandle));

    auto &ipcHandleMap = driverHandle->getIPCHandleMap();
    ASSERT_EQ(1u, ipcHandleMap.size());
    EXPECT_EQ(allocationLookup.pool->getPoolAddress(), ipcHandleMap.begin()->second->ptr);

    ze_memory_free_ext_desc_t memFreeDesc = {};
    memFreeDesc.freePolicy = ZE_DRIVER_MEMORY_FREE_POLICY_EXT_FLAG_DEFER_FREE;
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMemExt(&memFreeDesc, allocation));
    EXPECT_EQ(1u, ipcHandleMap.size());

    allocationLookup.pool->cleanup();
    EXPECT_EQ(0u, ipcHandleMap.size());
}

using AllocUsmLazyPoolMemoryTest = AllocUsmPoolMemoryTest<1, 1, 0, false, false>;

TEST_F(AllocUsmLazyPoolMemoryTest, givenHostAllocationSizeLargerThanMaxThresholdWhenCallingAllocHostMemThenPoolIsNotInitialized) {
    NEO::debugManager.flags.EnableUsmPoolLazyInit.set(1);
    initDriverImp();

    ASSERT_EQ(nullptr, driverHandle->usmHostMemAllocPoolFacade.getPool());

    const size_t oversizedAllocation = NEO::PoolInfo::getHostMaxPoolableSize() + 1;
    void *ptr = nullptr;
    ze_host_mem_alloc_desc_t hostDesc = {};
    ze_result_t result = context->allocHostMem(&hostDesc, oversizedAllocation, 0u, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_NE(nullptr, ptr);
    EXPECT_EQ(nullptr, driverHandle->usmHostMemAllocPoolFacade.getPool());

    context->freeMem(ptr);
    context->destroy();
}

TEST_F(AllocUsmLazyPoolMemoryTest, givenHostAllocationFirstLargerThenSmallerThanMaxThresholdWhenCallingAllocHostMemThenPoolIsInitializedOnSecondCall) {
    NEO::debugManager.flags.EnableUsmPoolLazyInit.set(1);
    initDriverImp();

    ASSERT_EQ(nullptr, driverHandle->usmHostMemAllocPoolFacade.getPool());

    const size_t oversizedAllocation = NEO::PoolInfo::getHostMaxPoolableSize() + 1;
    void *largePtr = nullptr;
    ze_host_mem_alloc_desc_t hostDesc = {};
    ze_result_t result = context->allocHostMem(&hostDesc, oversizedAllocation, 0u, &largePtr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(nullptr, driverHandle->usmHostMemAllocPoolFacade.getPool());
    context->freeMem(largePtr);

    void *smallPtr = nullptr;
    result = context->allocHostMem(&hostDesc, MemoryConstants::pageSize, 0u, &smallPtr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    ASSERT_NE(nullptr, driverHandle->usmHostMemAllocPoolFacade.getPool());
    EXPECT_TRUE(driverHandle->usmHostMemAllocPoolFacade.getPool()->isInitialized());

    context->freeMem(smallPtr);
    context->destroy();
}

TEST_F(AllocUsmLazyPoolMemoryTest, givenDeviceAllocationSizeLargerThanMaxThresholdWhenCallingAllocDeviceMemThenPoolIsNotInitialized) {
    NEO::debugManager.flags.EnableUsmPoolLazyInit.set(1);
    initDriverImp();

    auto neoDevice = l0Devices[0]->getNEODevice();
    ASSERT_EQ(nullptr, neoDevice->getDeviceUsmMemAllocPoolFacade().getPool());

    const size_t oversizedAllocation = NEO::PoolInfo::getMaxPoolableSize(neoDevice->getGfxCoreHelper()) + 1;
    void *ptr = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ze_result_t result = context->allocDeviceMem(l0Devices[0], &deviceDesc, oversizedAllocation, 0u, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_NE(nullptr, ptr);
    EXPECT_EQ(nullptr, neoDevice->getDeviceUsmMemAllocPoolFacade().getPool());

    context->freeMem(ptr);
    context->destroy();
}

TEST_F(AllocUsmLazyPoolMemoryTest, givenDeviceAllocationFirstLargerThenSmallerThanMaxThresholdWhenCallingAllocDeviceMemThenPoolIsInitializedOnSecondCall) {
    NEO::debugManager.flags.EnableUsmPoolLazyInit.set(1);
    initDriverImp();

    auto neoDevice = l0Devices[0]->getNEODevice();
    ASSERT_EQ(nullptr, neoDevice->getDeviceUsmMemAllocPoolFacade().getPool());

    const size_t oversizedAllocation = NEO::PoolInfo::getMaxPoolableSize(neoDevice->getGfxCoreHelper()) + 1;
    void *largePtr = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ze_result_t result = context->allocDeviceMem(l0Devices[0], &deviceDesc, oversizedAllocation, 0u, &largePtr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(nullptr, neoDevice->getDeviceUsmMemAllocPoolFacade().getPool());
    context->freeMem(largePtr);

    void *smallPtr = nullptr;
    result = context->allocDeviceMem(l0Devices[0], &deviceDesc, MemoryConstants::pageSize, 0u, &smallPtr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    ASSERT_NE(nullptr, neoDevice->getDeviceUsmMemAllocPoolFacade().getPool());
    EXPECT_TRUE(neoDevice->getDeviceUsmMemAllocPoolFacade().getPool()->isInitialized());

    context->freeMem(smallPtr);
    context->destroy();
}

using AllocUsmHostEagerPoolMemoryTest = AllocUsmPoolMemoryTest<1, -1, 0>;

TEST_F(AllocUsmHostEagerPoolMemoryTest, givenHostAllocationSizeLargerThanMaxThresholdWhenPoolInitializedThenPoolAllocationIsSkipped) {
    ASSERT_NE(nullptr, driverHandle->usmHostMemAllocPoolFacade.getPool());
    EXPECT_TRUE(driverHandle->usmHostMemAllocPoolFacade.getPool()->isInitialized());

    const size_t oversizedAllocation = NEO::PoolInfo::getHostMaxPoolableSize() + 1;
    void *ptr = nullptr;
    ze_host_mem_alloc_desc_t hostDesc = {};
    ze_result_t result = context->allocHostMem(&hostDesc, oversizedAllocation, 0u, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_NE(nullptr, ptr);
    EXPECT_FALSE(driverHandle->usmHostMemAllocPoolFacade.getPool()->isInPoolRange(ptr));

    context->freeMem(ptr);
}

using AllocUsmDeviceEagerPoolMemoryTest = AllocUsmPoolMemoryTest<0, 1, 0>;

TEST_F(AllocUsmDeviceEagerPoolMemoryTest, givenDeviceAllocationSizeLargerThanMaxThresholdWhenPoolInitializedThenPoolAllocationIsSkipped) {
    auto neoDevice = l0Devices[0]->getNEODevice();
    ASSERT_NE(nullptr, neoDevice->getDeviceUsmMemAllocPoolFacade().getPool());
    EXPECT_TRUE(neoDevice->getDeviceUsmMemAllocPoolFacade().getPool()->isInitialized());

    const size_t oversizedAllocation = NEO::PoolInfo::getMaxPoolableSize(neoDevice->getGfxCoreHelper()) + 1;
    void *ptr = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ze_result_t result = context->allocDeviceMem(l0Devices[0], &deviceDesc, oversizedAllocation, 0u, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_NE(nullptr, ptr);
    EXPECT_FALSE(neoDevice->getDeviceUsmMemAllocPoolFacade().getPool()->isInPoolRange(ptr));

    context->freeMem(ptr);
}

TEST_F(AllocUsmDeviceEagerPoolMemoryTest, givenAlignmentLargerThanPoolAlignmentWhenAllocDeviceMemThenPoolAllocationIsSkipped) {
    auto neoDevice = l0Devices[0]->getNEODevice();
    ASSERT_NE(nullptr, neoDevice->getDeviceUsmMemAllocPoolFacade().getPool());
    EXPECT_TRUE(neoDevice->getDeviceUsmMemAllocPoolFacade().getPool()->isInitialized());

    void *ptr = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ze_result_t result = context->allocDeviceMem(l0Devices[0], &deviceDesc, 1u, NEO::UsmMemAllocPool::poolAlignment * 2, &ptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_NE(nullptr, ptr);
    EXPECT_FALSE(neoDevice->getDeviceUsmMemAllocPoolFacade().getPool()->isInPoolRange(ptr));

    context->freeMem(ptr);
}

using AllocUsmHostAndDeviceEnabledSinglePoolMemoryTest = AllocUsmPoolMemoryTest<1, 1, 0>;

TEST_F(AllocUsmHostAndDeviceEnabledSinglePoolMemoryTest, givenPooledHostAndDeviceAllocationsWhenGettingUsmPoolOwningPtrThenPoolOfOwningFacadeIsReturned) {
    auto hostPool = driverHandle->usmHostMemAllocPoolFacade.getPool();
    auto devicePool = l0Devices[0]->getNEODevice()->getDeviceUsmMemAllocPoolFacade().getPool();
    ASSERT_NE(nullptr, hostPool);
    ASSERT_NE(nullptr, devicePool);

    void *hostPtr = nullptr;
    ze_host_mem_alloc_desc_t hostDesc = {};
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocHostMem(&hostDesc, poolAllocationThreshold, 0u, &hostPtr));
    void *devicePtr = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocDeviceMem(l0Devices[0], &deviceDesc, poolAllocationThreshold, 0u, &devicePtr));
    auto hostSvmData = driverHandle->svmAllocsManager->getSVMAlloc(hostPtr);
    auto deviceSvmData = driverHandle->svmAllocsManager->getSVMAlloc(devicePtr);
    ASSERT_NE(nullptr, hostSvmData);
    ASSERT_NE(nullptr, deviceSvmData);

    const auto hostLookup = driverHandle->getUsmPoolOwningPtr(hostPtr, hostSvmData);
    EXPECT_EQ(hostPool, hostLookup.pool);
    EXPECT_TRUE(hostLookup.isAllocatedInPool());
    const auto deviceLookup = driverHandle->getUsmPoolOwningPtr(devicePtr, deviceSvmData);
    EXPECT_EQ(devicePool, deviceLookup.pool);
    EXPECT_TRUE(deviceLookup.isAllocatedInPool());

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(hostPtr));
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(devicePtr));
}

TEST_F(AllocUsmHostAndDeviceEnabledSinglePoolMemoryTest, givenChunkOfDevicePoolNotOwnedByAnyFacadeWhenGettingUsmPoolOwningPtrThenNoPoolIsReturned) {
    auto neoDevice = l0Devices[0]->getNEODevice();
    const auto poolMemoryProperties = NEO::UsmMemAllocPool::createPoolMemoryProperties(InternalMemoryType::deviceUnifiedMemory, driverHandle->rootDeviceIndices,
                                                                                       driverHandle->deviceBitfields, neoDevice, false, false);
    NEO::UsmMemAllocPool foreignPool;
    ASSERT_TRUE(foreignPool.initialize(driverHandle->svmAllocsManager, poolMemoryProperties, MemoryConstants::megaByte, 0u, poolAllocationThreshold));
    auto chunkMemoryProperties = poolMemoryProperties;
    chunkMemoryProperties.alignment = NEO::UsmMemAllocPool::chunkAlignment;
    auto chunk = foreignPool.createUnifiedMemoryAllocation(poolAllocationThreshold, chunkMemoryProperties);
    ASSERT_NE(nullptr, chunk);
    auto svmData = driverHandle->svmAllocsManager->getSVMAlloc(chunk);
    ASSERT_NE(nullptr, svmData);
    ASSERT_EQ(&foreignPool, svmData->usmPool);

    EXPECT_EQ(nullptr, driverHandle->getUsmPoolOwningPtr(chunk, svmData).pool);

    EXPECT_TRUE(foreignPool.freeSVMAlloc(chunk, NEO::FreePolicyType::none).freeSucceeded);
    foreignPool.cleanup();
}

} // namespace ult
} // namespace L0
