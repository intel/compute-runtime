/*
 * Copyright (C) 2022-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/direct_submission/dispatchers/render_dispatcher.h"
#include "shared/source/direct_submission/linux/drm_direct_submission.h"
#include "shared/source/execution_environment/execution_environment.h"
#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/source/gmm_helper/cache_settings_helper.h"
#include "shared/source/gmm_helper/gmm.h"
#include "shared/source/gmm_helper/gmm_resource_usage_type.h"
#include "shared/source/gmm_helper/resource_info.h"
#include "shared/source/helpers/timestamp_packet.h"
#include "shared/source/os_interface/linux/cache_info.h"
#include "shared/source/os_interface/linux/drm_allocation.h"
#include "shared/source/os_interface/linux/drm_buffer_object.h"
#include "shared/source/os_interface/linux/drm_memory_operations_handler_bind.h"
#include "shared/source/os_interface/linux/drm_memory_operations_handler_default.h"
#include "shared/source/os_interface/linux/os_context_linux.h"
#include "shared/source/os_interface/os_interface.h"
#include "shared/source/os_interface/product_helper.h"
#include "shared/source/utilities/tag_allocator.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/helpers/engine_descriptor_helper.h"
#include "shared/test/common/libult/linux/drm_mock.h"
#include "shared/test/common/libult/linux/drm_mock_helper.h"
#include "shared/test/common/libult/ult_command_stream_receiver.h"
#include "shared/test/common/mocks/linux/mock_buffer_object.h"
#include "shared/test/common/mocks/linux/mock_drm_allocation.h"
#include "shared/test/common/mocks/linux/mock_drm_memory_manager.h"
#include "shared/test/common/mocks/linux/mock_ioctl_helper_with_capture.h"
#include "shared/test/common/mocks/mock_allocation_properties.h"
#include "shared/test/common/mocks/mock_command_stream_receiver.h"
#include "shared/test/common/mocks/mock_device.h"
#include "shared/test/common/mocks/mock_execution_environment.h"
#include "shared/test/common/mocks/mock_gmm.h"
#include "shared/test/common/mocks/mock_gmm_client_context.h"
#include "shared/test/common/mocks/mock_graphics_allocation.h"
#include "shared/test/common/test_macros/hw_test.h"

#include <memory>
#include <set>
#include <span>

using namespace NEO;

class DrmMockForBindHandler : public DrmMockWithCaptureHelper {
  public:
    DrmMockForBindHandler(RootDeviceEnvironment &rootDeviceEnvironment) : DrmMockWithCaptureHelper(rootDeviceEnvironment) {
        callBaseIsVmBindAvailable = true;

        auto &multiTileArchInfo = rootDeviceEnvironment.getHardwareInfo()->gtSystemInfo.MultiTileArchInfo;
        auto numLocalMemories = multiTileArchInfo.IsValid ? multiTileArchInfo.TileCount : 0u;
        std::vector<MemoryRegion> regions(1u + numLocalMemories);
        regions[0].region = {static_cast<uint16_t>(ioctlHelper->getDrmParamValue(DrmParam::memoryClassSystem)), 1};
        regions[0].probedSize = 2 * MemoryConstants::gigaByte;
        for (auto tile = 0u; tile < numLocalMemories; tile++) {
            regions[1 + tile].region = {static_cast<uint16_t>(ioctlHelper->getDrmParamValue(DrmParam::memoryClassDevice)), DrmMockHelper::getEngineOrMemoryInstanceValue(tile, 0)};
            regions[1 + tile].probedSize = 2 * MemoryConstants::gigaByte;
        }
        memoryInfo.reset(new MemoryInfo(regions, *this));
    }
};

struct MockDrmMemoryOperationsHandlerBind : public DrmMemoryOperationsHandlerBind {
    using DrmMemoryOperationsHandlerBind::DrmMemoryOperationsHandlerBind;
    using DrmMemoryOperationsHandlerBind::evictImpl;

    bool useBaseEvictUnused = true;
    uint32_t evictUnusedCalled = 0;

    MemoryOperationsStatus evictUnusedAllocations(bool waitForCompletion, bool isLockNeeded) override {
        evictUnusedCalled++;
        if (useBaseEvictUnused) {
            return DrmMemoryOperationsHandlerBind::evictUnusedAllocations(waitForCompletion, isLockNeeded);
        }

        return MemoryOperationsStatus::success;
    }
    int evictImpl(OsContext *osContext, GraphicsAllocation &gfxAllocation, DeviceBitfield deviceBitfield) override {
        EXPECT_EQ(this->rootDeviceIndex, gfxAllocation.getRootDeviceIndex());
        return DrmMemoryOperationsHandlerBind::evictImpl(osContext, gfxAllocation, deviceBitfield);
    }
};

template <uint32_t numRootDevices>
struct DrmMemoryOperationsHandlerBindFixture : public ::testing::Test {
  public:
    void setUp(bool setPerContextVms) {
        debugManager.flags.DeferOsContextInitialization.set(0);
        debugManager.flags.CreateMultipleSubDevices.set(2u);
        VariableBackup<bool> mockDeviceFlagBackup(&MockDevice::createSingleDevice, false);

        executionEnvironment = new ExecutionEnvironment;
        executionEnvironment->prepareRootDeviceEnvironments(numRootDevices);
        for (uint32_t i = 0u; i < numRootDevices; i++) {
            executionEnvironment->rootDeviceEnvironments[i]->setHwInfoAndInitHelpers(defaultHwInfo.get());
            executionEnvironment->rootDeviceEnvironments[i]->initGmm();
        }
        executionEnvironment->calculateMaxOsContextCount();
        for (uint32_t i = 0u; i < numRootDevices; i++) {
            auto mock = new DrmMockForBindHandler(*executionEnvironment->rootDeviceEnvironments[i]);
            mock->setBindAvailable();
            if (setPerContextVms) {
                mock->setPerContextVMRequired(setPerContextVms);
                mock->incrementVmId = true;
            }
            executionEnvironment->rootDeviceEnvironments[i]->osInterface = std::make_unique<OSInterface>();
            executionEnvironment->rootDeviceEnvironments[i]->osInterface->setDriverModel(std::unique_ptr<DriverModel>(mock));
            executionEnvironment->rootDeviceEnvironments[i]->memoryOperationsInterface.reset(new MockDrmMemoryOperationsHandlerBind(*executionEnvironment->rootDeviceEnvironments[i].get(), i));
            executionEnvironment->rootDeviceEnvironments[i]->initGmm();

            devices.emplace_back(MockDevice::createWithExecutionEnvironment<MockDevice>(defaultHwInfo.get(), executionEnvironment, i));
        }
        memoryManager = std::make_unique<TestedDrmMemoryManager>(*executionEnvironment);
        device = devices[0].get();
        mock = executionEnvironment->rootDeviceEnvironments[0]->osInterface->getDriverModel()->as<DrmMockForBindHandler>();
        operationHandler = static_cast<MockDrmMemoryOperationsHandlerBind *>(executionEnvironment->rootDeviceEnvironments[0]->memoryOperationsInterface.get());
        memoryManagerBackup = executionEnvironment->memoryManager.release();
        executionEnvironment->memoryManager.reset(memoryManager.get());
        memoryManager->allRegisteredEngines = memoryManagerBackup->getRegisteredEngines();
    }
    void SetUp() override {
        setUp(false);
    }

    void TearDown() override {
        executionEnvironment->memoryManager.release();
        executionEnvironment->memoryManager.reset(memoryManagerBackup);
        for (auto &engineContainer : memoryManager->allRegisteredEngines) {
            engineContainer.clear();
        }
    }

  protected:
    ExecutionEnvironment *executionEnvironment = nullptr;
    MockDevice *device;
    std::vector<std::unique_ptr<MockDevice>> devices;
    std::unique_ptr<TestedDrmMemoryManager> memoryManager;
    MockDrmMemoryOperationsHandlerBind *operationHandler = nullptr;
    DebugManagerStateRestore restorer;
    DrmMockForBindHandler *mock;
    MemoryManager *memoryManagerBackup;
};

using DrmMemoryOperationsHandlerBindMultiRootDeviceTest = DrmMemoryOperationsHandlerBindFixture<2u>;

TEST_F(DrmMemoryOperationsHandlerBindMultiRootDeviceTest, whenSetNewResourceBoundToVMThenAllContextsUsingThatVMHasSetNewResourceBound) {
    struct MockOsContextLinux : OsContextLinux {
        using OsContextLinux::lastFlushedTlbFlushCounter;
    };

    BufferObject mockBo(device->getRootDeviceIndex(), mock, 3, 1, 0, 1);
    mock->setNewResourceBoundToVM(&mockBo, 1u);

    for (const auto &engine : device->getAllEngines()) {
        auto osContexLinux = static_cast<MockOsContextLinux *>(engine.osContext);
        if (osContexLinux->getDeviceBitfield().test(1u) && executionEnvironment->rootDeviceEnvironments[device->getRootDeviceIndex()]->getProductHelper().isTlbFlushRequired()) {
            EXPECT_TRUE(osContexLinux->isTlbFlushRequired());
        } else {
            EXPECT_FALSE(osContexLinux->isTlbFlushRequired());
        }

        osContexLinux->lastFlushedTlbFlushCounter.store(osContexLinux->peekTlbFlushCounter());
    }
    for (const auto &engine : devices[1]->getAllEngines()) {
        auto osContexLinux = static_cast<OsContextLinux *>(engine.osContext);
        EXPECT_FALSE(osContexLinux->isTlbFlushRequired());
    }

    auto mock2 = executionEnvironment->rootDeviceEnvironments[1u]->osInterface->getDriverModel()->as<DrmMockForBindHandler>();
    BufferObject mockBo2(devices[1]->getRootDeviceIndex(), mock, 3, 1, 0, 1);
    mock2->setNewResourceBoundToVM(&mockBo2, 0u);

    for (const auto &engine : devices[1]->getAllEngines()) {
        auto osContexLinux = static_cast<MockOsContextLinux *>(engine.osContext);
        if (osContexLinux->getDeviceBitfield().test(0u) && executionEnvironment->rootDeviceEnvironments[1]->getProductHelper().isTlbFlushRequired()) {
            EXPECT_TRUE(osContexLinux->isTlbFlushRequired());
        } else {
            EXPECT_FALSE(osContexLinux->isTlbFlushRequired());
        }

        osContexLinux->lastFlushedTlbFlushCounter.store(osContexLinux->peekTlbFlushCounter());
    }
    for (const auto &engine : device->getAllEngines()) {
        auto osContexLinux = static_cast<OsContextLinux *>(engine.osContext);
        EXPECT_FALSE(osContexLinux->isTlbFlushRequired());
    }

    mockBo.setAddress(0x1234);
    mock->setNewResourceBoundToVM(&mockBo, 1u);

    for (const auto &engine : device->getAllEngines()) {
        auto osContexLinux = static_cast<MockOsContextLinux *>(engine.osContext);
        if (osContexLinux->getDeviceBitfield().test(1u) && executionEnvironment->rootDeviceEnvironments[1]->getProductHelper().isTlbFlushRequired()) {
            EXPECT_TRUE(osContexLinux->isTlbFlushRequired());
        } else {
            EXPECT_FALSE(osContexLinux->isTlbFlushRequired());
        }

        osContexLinux->lastFlushedTlbFlushCounter.store(osContexLinux->peekTlbFlushCounter());
    }
    for (const auto &engine : devices[1]->getAllEngines()) {
        auto osContexLinux = static_cast<OsContextLinux *>(engine.osContext);
        EXPECT_FALSE(osContexLinux->isTlbFlushRequired());
    }
}

template <uint32_t numRootDevices>
struct DrmMemoryOperationsHandlerBindFixture2 : public ::testing::Test {
  public:
    void setUp(bool setPerContextVms) {
        debugManager.flags.DeferOsContextInitialization.set(0);
        debugManager.flags.CreateMultipleSubDevices.set(2u);
        VariableBackup<bool> mockDeviceFlagBackup(&MockDevice::createSingleDevice, false);

        executionEnvironment = new ExecutionEnvironment;
        executionEnvironment->prepareRootDeviceEnvironments(numRootDevices);
        for (uint32_t i = 0u; i < numRootDevices; i++) {
            executionEnvironment->rootDeviceEnvironments[i]->setHwInfoAndInitHelpers(defaultHwInfo.get());
            executionEnvironment->rootDeviceEnvironments[i]->initGmm();
        }
        executionEnvironment->calculateMaxOsContextCount();
        for (uint32_t i = 0u; i < numRootDevices; i++) {
            auto mock = new DrmMockForBindHandler(*executionEnvironment->rootDeviceEnvironments[i]);
            mock->setBindAvailable();
            if (setPerContextVms) {
                mock->setPerContextVMRequired(setPerContextVms);
                mock->incrementVmId = true;
            }
            executionEnvironment->rootDeviceEnvironments[i]->osInterface = std::make_unique<OSInterface>();
            executionEnvironment->rootDeviceEnvironments[i]->osInterface->setDriverModel(std::unique_ptr<DriverModel>(mock));
            if (i == 0) {
                executionEnvironment->rootDeviceEnvironments[i]->memoryOperationsInterface.reset(new DrmMemoryOperationsHandlerDefault(*executionEnvironment->rootDeviceEnvironments[i].get(), i));
            } else {
                executionEnvironment->rootDeviceEnvironments[i]->memoryOperationsInterface.reset(new MockDrmMemoryOperationsHandlerBind(*executionEnvironment->rootDeviceEnvironments[i].get(), i));
            }
            executionEnvironment->rootDeviceEnvironments[i]->initGmm();

            devices.emplace_back(MockDevice::createWithExecutionEnvironment<MockDevice>(defaultHwInfo.get(), executionEnvironment, i));
        }
        memoryManager = std::make_unique<TestedDrmMemoryManager>(*executionEnvironment);
        deviceDefault = devices[0].get();
        device = devices[1].get();
        mockDefault = executionEnvironment->rootDeviceEnvironments[0]->osInterface->getDriverModel()->as<DrmMockForBindHandler>();
        mock = executionEnvironment->rootDeviceEnvironments[1]->osInterface->getDriverModel()->as<DrmMockForBindHandler>();
        operationHandlerDefault = static_cast<DrmMemoryOperationsHandlerDefault *>(executionEnvironment->rootDeviceEnvironments[0]->memoryOperationsInterface.get());
        operationHandler = static_cast<MockDrmMemoryOperationsHandlerBind *>(executionEnvironment->rootDeviceEnvironments[1]->memoryOperationsInterface.get());
        memoryManagerBackup = executionEnvironment->memoryManager.release();
        executionEnvironment->memoryManager.reset(memoryManager.get());
        memoryManager->allRegisteredEngines = memoryManagerBackup->getRegisteredEngines();
    }
    void SetUp() override {
        setUp(false);
    }

    void TearDown() override {
        executionEnvironment->memoryManager.release();
        executionEnvironment->memoryManager.reset(memoryManagerBackup);
        for (auto &engineContainer : memoryManager->allRegisteredEngines) {
            engineContainer.clear();
        }
    }

  protected:
    ExecutionEnvironment *executionEnvironment = nullptr;
    MockDevice *device = nullptr;
    MockDevice *deviceDefault = nullptr;
    std::vector<std::unique_ptr<MockDevice>> devices;
    std::unique_ptr<TestedDrmMemoryManager> memoryManager;
    DrmMemoryOperationsHandlerDefault *operationHandlerDefault = nullptr;
    MockDrmMemoryOperationsHandlerBind *operationHandler = nullptr;
    DebugManagerStateRestore restorer;
    DrmMockForBindHandler *mock = nullptr;
    DrmMockForBindHandler *mockDefault = nullptr;
    MemoryManager *memoryManagerBackup = nullptr;
};

using DrmMemoryOperationsHandlerBindMultiRootDeviceTest2 = DrmMemoryOperationsHandlerBindFixture2<2u>;

TEST_F(DrmMemoryOperationsHandlerBindMultiRootDeviceTest2, givenOperationHandlersWhenRootDeviceIndexIsChangedThenEvictSucceeds) {
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize});
    auto allocationDefault = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{deviceDefault->getRootDeviceIndex(), MemoryConstants::pageSize});

    EXPECT_EQ(operationHandlerDefault->getRootDeviceIndex(), 0u);
    EXPECT_EQ(operationHandler->getRootDeviceIndex(), 1u);

    operationHandlerDefault->makeResident(device, std::span<GraphicsAllocation *>(&allocationDefault, 1), false, false);
    operationHandler->makeResident(device, std::span<GraphicsAllocation *>(&allocation, 1), false, false);

    operationHandlerDefault->setRootDeviceIndex(1u);
    operationHandler->setRootDeviceIndex(0u);
    EXPECT_EQ(operationHandlerDefault->getRootDeviceIndex(), 1u);
    EXPECT_EQ(operationHandler->getRootDeviceIndex(), 0u);

    EXPECT_EQ(operationHandlerDefault->evict(device, *allocation), MemoryOperationsStatus::success);
    EXPECT_EQ(operationHandler->evict(device, *allocationDefault), MemoryOperationsStatus::success);

    operationHandlerDefault->setRootDeviceIndex(0u);
    operationHandler->setRootDeviceIndex(1u);

    memoryManager->freeGraphicsMemory(allocationDefault);
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindMultiRootDeviceTest2, whenNoSpaceLeftOnDeviceThenEvictUnusedAllocations) {
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize});
    auto allocationDefault = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{deviceDefault->getRootDeviceIndex(), MemoryConstants::pageSize});
    mock->getMockIoctlHelper()->vmBindResult = -1;
    mock->baseErrno = false;
    mock->errnoRetVal = ENOSPC;
    operationHandler->useBaseEvictUnused = true;

    auto registeredAllocations = memoryManager->getSysMemAllocs();
    EXPECT_EQ(2u, registeredAllocations.size());

    EXPECT_EQ(allocation, registeredAllocations[0]);
    EXPECT_EQ(allocationDefault, registeredAllocations[1]);

    EXPECT_EQ(operationHandler->evictUnusedCalled, 0u);
    auto res = operationHandler->makeResident(device, std::span<GraphicsAllocation *>(&allocation, 1), false, false);
    EXPECT_EQ(MemoryOperationsStatus::outOfMemory, res);
    EXPECT_EQ(operationHandler->evictUnusedCalled, 1u);

    memoryManager->freeGraphicsMemory(allocation);
    memoryManager->freeGraphicsMemory(allocationDefault);
}
using DrmMemoryOperationsHandlerBindTest = DrmMemoryOperationsHandlerBindFixture<1u>;

TEST_F(DrmMemoryOperationsHandlerBindTest, givenObjectAlwaysResidentAndNotUsedWhenRunningOutOfMemoryThenUnusedAllocationIsNotUnbound) {
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize});
    allocation->setAllocationType(AllocationType::buffer);

    for (auto &engine : device->getAllEngines()) {
        *engine.commandStreamReceiver->getTagAddress() = 10;
        allocation->updateTaskCount(GraphicsAllocation::objectNotUsed, engine.osContext->getContextId());
        EXPECT_EQ(operationHandler->makeResidentWithinOsContext(engine.osContext, std::span<GraphicsAllocation *>(&allocation, 1), true, false, true), MemoryOperationsStatus::success);
    }
    for (auto &engine : device->getSubDevice(0u)->getAllEngines()) {
        *engine.commandStreamReceiver->getTagAddress() = 10;
        allocation->updateResidencyTaskCount(GraphicsAllocation::objectAlwaysResident, engine.osContext->getContextId());
        EXPECT_EQ(operationHandler->makeResidentWithinOsContext(engine.osContext, std::span<GraphicsAllocation *>(&allocation, 1), true, false, true), MemoryOperationsStatus::success);
    }
    for (auto &engine : device->getSubDevice(1u)->getAllEngines()) {
        *engine.commandStreamReceiver->getTagAddress() = 10;
        allocation->updateTaskCount(GraphicsAllocation::objectNotUsed, engine.osContext->getContextId());
        EXPECT_EQ(operationHandler->makeResidentWithinOsContext(engine.osContext, std::span<GraphicsAllocation *>(&allocation, 1), true, false, true), MemoryOperationsStatus::success);
    }

    EXPECT_EQ(mock->getMockIoctlHelper()->vmBindCalled, 2u);
    operationHandler->evictUnusedAllocations(false, true);

    EXPECT_EQ(mock->getMockIoctlHelper()->vmBindCalled, 2u);
    EXPECT_EQ(mock->getMockIoctlHelper()->vmUnbindCalled, 1u);

    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_F(DrmMemoryOperationsHandlerBindTest, givenMakeEachAllocationResidentWhenCreateAllocationThenVmBindIsCalled) {
    DebugManagerStateRestore restorer;
    debugManager.flags.MakeEachAllocationResident.set(1);

    EXPECT_EQ(mock->getMockIoctlHelper()->vmBindCalled, 0u);
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize});
    ASSERT_NE(nullptr, allocation);

    EXPECT_EQ(mock->getMockIoctlHelper()->vmBindCalled, 2u);

    auto &csr = device->getUltCommandStreamReceiver<FamilyType>();
    csr.makeResident(*allocation);

    EXPECT_EQ(csr.getResidencyAllocations().size(), 0u);

    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_F(DrmMemoryOperationsHandlerBindTest, givenMakeEachAllocationResidentWhenMergeWithResidencyContainerThenVmBindIsCalled) {
    DebugManagerStateRestore restorer;
    debugManager.flags.MakeEachAllocationResident.set(2);

    EXPECT_EQ(mock->getMockIoctlHelper()->vmBindCalled, 0u);
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize});
    EXPECT_EQ(mock->getMockIoctlHelper()->vmBindCalled, 0u);

    auto &csr = device->getUltCommandStreamReceiver<FamilyType>();
    ResidencyContainer residency;
    operationHandler->mergeWithResidencyContainer(&csr.getOsContext(), residency);

    EXPECT_EQ(mock->getMockIoctlHelper()->vmBindCalled, 2u);

    csr.makeResident(*allocation);
    EXPECT_EQ(csr.getResidencyAllocations().size(), 0u);

    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_F(DrmMemoryOperationsHandlerBindTest, whenEvictUnusedResourcesWithWaitForCompletionThenWaitCsrMethodIsCalled) {
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize});
    allocation->setAllocationType(AllocationType::buffer);

    for (auto &engine : device->getAllEngines()) {
        *engine.commandStreamReceiver->getTagAddress() = 10;
        allocation->updateTaskCount(8u, engine.osContext->getContextId());
        EXPECT_EQ(operationHandler->makeResidentWithinOsContext(engine.osContext, std::span<GraphicsAllocation *>(&allocation, 1), true, false, true), MemoryOperationsStatus::success);
    }
    for (auto &engine : device->getSubDevice(0u)->getAllEngines()) {
        *engine.commandStreamReceiver->getTagAddress() = 10;
        allocation->updateTaskCount(8u, engine.osContext->getContextId());
        EXPECT_EQ(operationHandler->makeResidentWithinOsContext(engine.osContext, std::span<GraphicsAllocation *>(&allocation, 1), true, false, true), MemoryOperationsStatus::success);
    }
    for (auto &engine : device->getSubDevice(1u)->getAllEngines()) {
        *engine.commandStreamReceiver->getTagAddress() = 10;
        allocation->updateTaskCount(8u, engine.osContext->getContextId());
        EXPECT_EQ(operationHandler->makeResidentWithinOsContext(engine.osContext, std::span<GraphicsAllocation *>(&allocation, 1), true, false, true), MemoryOperationsStatus::success);
    }
    *device->getSubDevice(1u)->getDefaultEngine().commandStreamReceiver->getTagAddress() = 5;

    auto &csr = device->getUltCommandStreamReceiver<FamilyType>();
    csr.latestWaitForCompletionWithTimeoutTaskCount.store(123u);

    const auto status = operationHandler->evictUnusedAllocations(true, true);
    EXPECT_EQ(MemoryOperationsStatus::success, status);

    auto latestWaitTaskCount = csr.latestWaitForCompletionWithTimeoutTaskCount.load();
    EXPECT_NE(latestWaitTaskCount, 123u);

    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_F(DrmMemoryOperationsHandlerBindTest, givenGpuHangWhenEvictUnusedResourcesWithWaitForCompletionThenGpuHangIsReturned) {
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize});
    allocation->setAllocationType(AllocationType::buffer);

    auto &csr = device->getUltCommandStreamReceiver<FamilyType>();
    csr.callBaseWaitForCompletionWithTimeout = false;
    csr.returnWaitForCompletionWithTimeout = WaitStatus::gpuHang;

    const auto status = operationHandler->evictUnusedAllocations(true, true);
    EXPECT_EQ(MemoryOperationsStatus::gpuHangDetectedDuringOperation, status);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, whenRunningOutOfMemoryThenUnusedAllocationsAreUnbound) {
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize});
    allocation->setAllocationType(AllocationType::buffer);

    for (auto &engine : device->getAllEngines()) {
        *engine.commandStreamReceiver->getTagAddress() = 10;
        allocation->updateTaskCount(8u, engine.osContext->getContextId());
        EXPECT_EQ(operationHandler->makeResidentWithinOsContext(engine.osContext, std::span<GraphicsAllocation *>(&allocation, 1), true, false, true), MemoryOperationsStatus::success);
    }
    for (auto &engine : device->getSubDevice(0u)->getAllEngines()) {
        *engine.commandStreamReceiver->getTagAddress() = 10;
        allocation->updateTaskCount(8u, engine.osContext->getContextId());
        EXPECT_EQ(operationHandler->makeResidentWithinOsContext(engine.osContext, std::span<GraphicsAllocation *>(&allocation, 1), true, false, true), MemoryOperationsStatus::success);
    }
    for (auto &engine : device->getSubDevice(1u)->getAllEngines()) {
        *engine.commandStreamReceiver->getTagAddress() = 10;
        allocation->updateTaskCount(8u, engine.osContext->getContextId());
        EXPECT_EQ(operationHandler->makeResidentWithinOsContext(engine.osContext, std::span<GraphicsAllocation *>(&allocation, 1), true, false, true), MemoryOperationsStatus::success);
    }
    *device->getSubDevice(1u)->getDefaultEngine().commandStreamReceiver->getTagAddress() = 5;

    EXPECT_EQ(mock->getMockIoctlHelper()->vmBindCalled, 2u);

    operationHandler->evictUnusedAllocations(false, true);

    EXPECT_EQ(mock->getMockIoctlHelper()->vmBindCalled, 2u);
    EXPECT_EQ(mock->getMockIoctlHelper()->vmUnbindCalled, 1u);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenUnusedDriverAndKernelAllocationsWhenRunningOutOfMemoryThenOnlyAppAllocationsAndPrivateSurfacesAreUnbound) {
    GraphicsAllocation *allocations[] = {
        memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize}),
        memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize}),
        memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize}),
        memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize}),
        memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize})};
    allocations[0]->setAllocationType(AllocationType::preemption);
    allocations[1]->setAllocationType(AllocationType::kernelIsa);
    allocations[2]->setAllocationType(AllocationType::globalSurface);
    allocations[3]->setAllocationType(AllocationType::buffer);
    allocations[4]->setAllocationType(AllocationType::privateSurface);

    for (auto &engine : device->getAllEngines()) {
        *engine.commandStreamReceiver->getTagAddress() = 10;
        for (auto allocation : allocations) {
            allocation->updateTaskCount(8u, engine.osContext->getContextId());
        }
        EXPECT_EQ(operationHandler->makeResidentWithinOsContext(engine.osContext, std::span<GraphicsAllocation *>(allocations), true, false, true), MemoryOperationsStatus::success);
    }

    EXPECT_EQ(mock->getMockIoctlHelper()->vmBindCalled, 10u);

    operationHandler->evictUnusedAllocations(false, true);

    EXPECT_EQ(mock->getMockIoctlHelper()->vmUnbindCalled, 4u);
    for (auto allocation : allocations) {
        const auto &bindInfo = static_cast<DrmAllocation *>(allocation)->getBO()->getBindInfo()[0u];
        const bool expectedBound = allocation->getAllocationType() != AllocationType::buffer && allocation->getAllocationType() != AllocationType::privateSurface;
        EXPECT_EQ(expectedBound, bindInfo[0u]);
        EXPECT_EQ(expectedBound, bindInfo[1u]);
    }

    for (auto allocation : allocations) {
        memoryManager->freeGraphicsMemory(allocation);
    }
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenUsedAllocationInBothSubdevicesWhenEvictUnusedThenNothingIsUnbound) {
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize});
    allocation->setAllocationType(AllocationType::buffer);

    for (auto &engine : device->getAllEngines()) {
        *engine.commandStreamReceiver->getTagAddress() = 5;
        allocation->updateTaskCount(8u, engine.osContext->getContextId());
        EXPECT_EQ(operationHandler->makeResidentWithinOsContext(engine.osContext, std::span<GraphicsAllocation *>(&allocation, 1), true, false, true), MemoryOperationsStatus::success);
    }
    for (auto &engine : device->getSubDevice(0u)->getAllEngines()) {
        *engine.commandStreamReceiver->getTagAddress() = 5;
        allocation->updateTaskCount(8u, engine.osContext->getContextId());
        EXPECT_EQ(operationHandler->makeResidentWithinOsContext(engine.osContext, std::span<GraphicsAllocation *>(&allocation, 1), true, false, true), MemoryOperationsStatus::success);
    }
    for (auto &engine : device->getSubDevice(1u)->getAllEngines()) {
        *engine.commandStreamReceiver->getTagAddress() = 5;
        allocation->updateTaskCount(8u, engine.osContext->getContextId());
        EXPECT_EQ(operationHandler->makeResidentWithinOsContext(engine.osContext, std::span<GraphicsAllocation *>(&allocation, 1), true, false, true), MemoryOperationsStatus::success);
    }

    EXPECT_EQ(mock->getMockIoctlHelper()->vmBindCalled, 2u);

    operationHandler->evictUnusedAllocations(false, true);

    EXPECT_EQ(mock->getMockIoctlHelper()->vmBindCalled, 2u);
    EXPECT_EQ(mock->getMockIoctlHelper()->vmUnbindCalled, 0u);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenResidencyWithinOsContextFailsThenMergeWithResidencyContainertReturnsError) {
    struct MockDrmMemoryOperationsHandlerBindResidencyFail : public DrmMemoryOperationsHandlerBind {
        MockDrmMemoryOperationsHandlerBindResidencyFail(RootDeviceEnvironment &rootDeviceEnvironment, uint32_t rootDeviceIndex)
            : DrmMemoryOperationsHandlerBind(rootDeviceEnvironment, rootDeviceIndex) {}

        MemoryOperationsStatus makeResidentWithinOsContext(OsContext *osContext, std::span<GraphicsAllocation *> gfxAllocations, bool evictable, const bool forcePagingFence, const bool acquireLock) override {
            return NEO::MemoryOperationsStatus::failed;
        }
    };

    ResidencyContainer residencyContainer;
    executionEnvironment->rootDeviceEnvironments[0]->memoryOperationsInterface.reset(new MockDrmMemoryOperationsHandlerBindResidencyFail(*executionEnvironment->rootDeviceEnvironments[0], 0u));
    MockDrmMemoryOperationsHandlerBindResidencyFail *operationsHandlerResidency = static_cast<MockDrmMemoryOperationsHandlerBindResidencyFail *>(executionEnvironment->rootDeviceEnvironments[0]->memoryOperationsInterface.get());

    auto &engines = device->getAllEngines();
    for (const auto &engine : engines) {
        EXPECT_NE(operationsHandlerResidency->mergeWithResidencyContainer(engine.osContext, residencyContainer), MemoryOperationsStatus::success);
    }
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenEvictWithinOsContextFailsThenEvictReturnsError) {
    struct MockDrmMemoryOperationsHandlerBindEvictFail : public DrmMemoryOperationsHandlerBind {
        MockDrmMemoryOperationsHandlerBindEvictFail(RootDeviceEnvironment &rootDeviceEnvironment, uint32_t rootDeviceIndex)
            : DrmMemoryOperationsHandlerBind(rootDeviceEnvironment, rootDeviceIndex) {}

        MemoryOperationsStatus evictWithinOsContext(OsContext *osContext, GraphicsAllocation &gfxAllocation) override {
            return NEO::MemoryOperationsStatus::failed;
        }
    };

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize});
    executionEnvironment->rootDeviceEnvironments[0]->memoryOperationsInterface.reset(new MockDrmMemoryOperationsHandlerBindEvictFail(*executionEnvironment->rootDeviceEnvironments[0], 0u));
    MockDrmMemoryOperationsHandlerBindEvictFail *operationsHandlerEvict = static_cast<MockDrmMemoryOperationsHandlerBindEvictFail *>(executionEnvironment->rootDeviceEnvironments[0]->memoryOperationsInterface.get());

    EXPECT_NE(operationsHandlerEvict->evict(device, *allocation), MemoryOperationsStatus::success);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenEvictImplFailsThenEvictWithinOsContextReturnsError) {
    struct MockDrmMemoryOperationsHandlerBindEvictImplFail : public DrmMemoryOperationsHandlerBind {
        MockDrmMemoryOperationsHandlerBindEvictImplFail(RootDeviceEnvironment &rootDeviceEnvironment, uint32_t rootDeviceIndex)
            : DrmMemoryOperationsHandlerBind(rootDeviceEnvironment, rootDeviceIndex) {}

        int evictImpl(OsContext *osContext, GraphicsAllocation &gfxAllocation, DeviceBitfield deviceBitfield) override {
            return -1;
        }
    };

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize});
    executionEnvironment->rootDeviceEnvironments[0]->memoryOperationsInterface.reset(new MockDrmMemoryOperationsHandlerBindEvictImplFail(*executionEnvironment->rootDeviceEnvironments[0], 0u));
    MockDrmMemoryOperationsHandlerBindEvictImplFail *operationsHandlerEvict = static_cast<MockDrmMemoryOperationsHandlerBindEvictImplFail *>(executionEnvironment->rootDeviceEnvironments[0]->memoryOperationsInterface.get());
    auto &engines = device->getAllEngines();
    for (const auto &engine : engines) {
        EXPECT_NE(operationsHandlerEvict->evictWithinOsContext(engine.osContext, *allocation), MemoryOperationsStatus::success);
    }

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenMakeBOsResidentFailsThenMakeResidentWithinOsContextReturnsError) {
    struct MockDrmAllocationBOsResident : public DrmAllocation {
        MockDrmAllocationBOsResident(uint32_t rootDeviceIndex, AllocationType allocationType, BufferObjects &bos, void *ptrIn, uint64_t gpuAddress, size_t sizeIn, MemoryPool pool)
            : DrmAllocation(rootDeviceIndex, 1u /*num gmms*/, allocationType, bos, ptrIn, gpuAddress, sizeIn, pool) {
        }

        int makeBOsResident(OsContext *osContext, uint32_t vmHandleId, std::vector<BufferObject *> *bufferObjects, bool bind, const bool forcePagingFence) override {
            return -1;
        }
    };

    auto size = 1024u;
    BufferObjects bos;
    BufferObject mockBo(device->getRootDeviceIndex(), mock, 3, 1, 0, 1);
    bos.push_back(&mockBo);

    auto allocation = new MockDrmAllocationBOsResident(0, AllocationType::unknown, bos, nullptr, 0u, size, MemoryPool::localMemory);
    auto graphicsAllocation = static_cast<GraphicsAllocation *>(allocation);

    EXPECT_EQ(operationHandler->makeResidentWithinOsContext(device->getDefaultEngine().osContext, std::span<GraphicsAllocation *>(&graphicsAllocation, 1), false, false, true), MemoryOperationsStatus::outOfMemory);
    delete allocation;
}

TEST_F(DrmMemoryOperationsHandlerBindTest,
       givenDrmAllocationWithChunkingAndmakeResidentWithinOsContextCalledThenprefetchBOWithChunkingCalled) {
    struct MockDrmAllocationBOsResident : public DrmAllocation {
        MockDrmAllocationBOsResident(uint32_t rootDeviceIndex, AllocationType allocationType, BufferObjects &bos, void *ptrIn, uint64_t gpuAddress, size_t sizeIn, MemoryPool pool)
            : DrmAllocation(rootDeviceIndex, 1u /*num gmms*/, allocationType, bos, ptrIn, gpuAddress, sizeIn, pool) {
        }
    };
    DebugManagerStateRestore restore;
    debugManager.flags.EnableBOChunking.set(3);
    debugManager.flags.EnableBOChunkingPreferredLocationHint.set(true);

    auto size = 4096u;
    BufferObjects bos;
    MockBufferObject mockBo(device->getRootDeviceIndex(), mock, 3, 0, 0, 1);
    mockBo.setChunked(true);
    mockBo.setSize(1024);
    bos.push_back(&mockBo);

    auto allocation = new MockDrmAllocationBOsResident(0, AllocationType::unknown, bos, nullptr, 0u, size, MemoryPool::localMemory);
    allocation->setNumHandles(1);
    allocation->storageInfo.isChunked = 1;
    allocation->storageInfo.numOfChunks = 4;
    allocation->storageInfo.subDeviceBitfield = 0b0011;
    auto graphicsAllocation = static_cast<GraphicsAllocation *>(allocation);

    EXPECT_EQ(operationHandler->makeResidentWithinOsContext(device->getDefaultEngine().osContext, std::span<GraphicsAllocation *>(&graphicsAllocation, 1), false, false, true), MemoryOperationsStatus::success);
    delete allocation;
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenDrmMemoryOperationBindWhenMakeResidentWithinOsContextEvictableAllocationThenAllocationIsNotMarkedAsAlwaysResident) {
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize, AllocationType::buffer});

    EXPECT_EQ(operationHandler->makeResidentWithinOsContext(device->getDefaultEngine().osContext, std::span<GraphicsAllocation *>(&allocation, 1), false, false, true), MemoryOperationsStatus::success);
    EXPECT_TRUE(allocation->isAlwaysResident(device->getDefaultEngine().osContext->getContextId()));

    EXPECT_EQ(operationHandler->evict(device, *allocation), MemoryOperationsStatus::success);

    EXPECT_EQ(operationHandler->makeResidentWithinOsContext(device->getDefaultEngine().osContext, std::span<GraphicsAllocation *>(&allocation, 1), true, false, true), MemoryOperationsStatus::success);
    EXPECT_FALSE(allocation->isAlwaysResident(device->getDefaultEngine().osContext->getContextId()));

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenExplicitlyResidentAllocationWhenReleasingExplicitResidencyThenItStaysBoundAndAlwaysResident) {
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize});
    ASSERT_EQ(MemoryOperationsStatus::success, operationHandler->makeResident(device, std::span<GraphicsAllocation *>(&allocation, 1), false, false));
    const auto vmUnbindCalledBefore = mock->getMockIoctlHelper()->vmUnbindCalled;

    EXPECT_EQ(MemoryOperationsStatus::success, operationHandler->releaseExplicitResidency(device, *allocation));

    EXPECT_EQ(vmUnbindCalledBefore, mock->getMockIoctlHelper()->vmUnbindCalled);
    EXPECT_EQ(MemoryOperationsStatus::success, operationHandler->isResident(device, *allocation));

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenDrmMemoryOperationBindWhenMakeResidentWithChunkingWithinOsContextEvictableAllocationThenAllocationIsNotMarkedAsAlwaysResident) {
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize, AllocationType::buffer});
    allocation->storageInfo.isChunked = true;

    EXPECT_EQ(operationHandler->makeResidentWithinOsContext(device->getDefaultEngine().osContext, std::span<GraphicsAllocation *>(&allocation, 1), false, false, true), MemoryOperationsStatus::success);
    EXPECT_TRUE(allocation->isAlwaysResident(device->getDefaultEngine().osContext->getContextId()));

    EXPECT_EQ(operationHandler->evict(device, *allocation), MemoryOperationsStatus::success);

    EXPECT_EQ(operationHandler->makeResidentWithinOsContext(device->getDefaultEngine().osContext, std::span<GraphicsAllocation *>(&allocation, 1), true, false, true), MemoryOperationsStatus::success);
    EXPECT_FALSE(allocation->isAlwaysResident(device->getDefaultEngine().osContext->getContextId()));

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenDrmMemoryOperationBindWhenMakeResidentWithChunkingAndMultipleBanksWithinOsContextEvictableAllocationThenAllocationIsNotMarkedAsAlwaysResident) {
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize, AllocationType::buffer});
    allocation->storageInfo.isChunked = true;
    allocation->storageInfo.memoryBanks = 0x5;

    EXPECT_EQ(operationHandler->makeResidentWithinOsContext(device->getDefaultEngine().osContext, std::span<GraphicsAllocation *>(&allocation, 1), false, false, true), MemoryOperationsStatus::success);
    EXPECT_TRUE(allocation->isAlwaysResident(device->getDefaultEngine().osContext->getContextId()));

    EXPECT_EQ(operationHandler->evict(device, *allocation), MemoryOperationsStatus::success);

    EXPECT_EQ(operationHandler->makeResidentWithinOsContext(device->getDefaultEngine().osContext, std::span<GraphicsAllocation *>(&allocation, 1), true, false, true), MemoryOperationsStatus::success);
    EXPECT_FALSE(allocation->isAlwaysResident(device->getDefaultEngine().osContext->getContextId()));

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenViewAllocationWhenMakeResidentWithinOsContextNonEvictableThenParentAllocationIsMarkedAsAlwaysResident) {
    auto parentAllocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize64k});
    std::unique_ptr<GraphicsAllocation> view(parentAllocation->createView(MemoryConstants::pageSize, MemoryConstants::pageSize));
    auto viewAllocation = view.get();
    auto osContext = device->getDefaultEngine().osContext;

    EXPECT_EQ(operationHandler->makeResidentWithinOsContext(osContext, std::span<GraphicsAllocation *>(&viewAllocation, 1), false, false, true), MemoryOperationsStatus::success);
    EXPECT_TRUE(viewAllocation->isAlwaysResident(osContext->getContextId()));
    EXPECT_TRUE(parentAllocation->isAlwaysResident(osContext->getContextId()));

    view.reset();
    memoryManager->freeGraphicsMemory(parentAllocation);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenViewAllocationWhenMakeResidentWithinOsContextEvictableThenParentAllocationIsNotMarkedAsAlwaysResident) {
    auto parentAllocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize64k, AllocationType::buffer});
    std::unique_ptr<GraphicsAllocation> view(parentAllocation->createView(MemoryConstants::pageSize, MemoryConstants::pageSize));
    auto viewAllocation = view.get();
    auto osContext = device->getDefaultEngine().osContext;

    EXPECT_EQ(operationHandler->makeResidentWithinOsContext(osContext, std::span<GraphicsAllocation *>(&viewAllocation, 1), true, false, true), MemoryOperationsStatus::success);
    EXPECT_FALSE(viewAllocation->isAlwaysResident(osContext->getContextId()));
    EXPECT_FALSE(parentAllocation->isAlwaysResident(osContext->getContextId()));

    view.reset();
    memoryManager->freeGraphicsMemory(parentAllocation);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenNonEvictableViewAllocationWhenEvictUnusedAllocationsThenParentAllocationIsNotUnbound) {
    auto parentAllocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize64k});
    parentAllocation->setAllocationType(AllocationType::buffer);
    std::unique_ptr<GraphicsAllocation> view(parentAllocation->createView(MemoryConstants::pageSize, MemoryConstants::pageSize));
    auto viewAllocation = view.get();

    EXPECT_EQ(operationHandler->makeResidentWithinOsContext(device->getDefaultEngine().osContext, std::span<GraphicsAllocation *>(&viewAllocation, 1), false, false, true), MemoryOperationsStatus::success);
    EXPECT_NE(mock->getMockIoctlHelper()->vmBindCalled, 0u);

    operationHandler->evictUnusedAllocations(false, true);

    EXPECT_EQ(mock->getMockIoctlHelper()->vmUnbindCalled, 0u);

    view.reset();
    memoryManager->freeGraphicsMemory(parentAllocation);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenDrmMemoryOperationBindWhenChangingResidencyThenOperationIsHandledProperly) {
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize});

    EXPECT_EQ(operationHandler->isResident(device, *allocation), MemoryOperationsStatus::memoryNotFound);
    EXPECT_EQ(operationHandler->makeResident(device, std::span<GraphicsAllocation *>(&allocation, 1), false, false), MemoryOperationsStatus::success);
    EXPECT_EQ(operationHandler->isResident(device, *allocation), MemoryOperationsStatus::success);
    EXPECT_EQ(operationHandler->evict(device, *allocation), MemoryOperationsStatus::success);
    EXPECT_EQ(operationHandler->isResident(device, *allocation), MemoryOperationsStatus::memoryNotFound);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenDeviceWithMultipleSubdevicesWhenMakeResidentWithSubdeviceThenAllocationIsBindedOnlyInItsOsContexts) {
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize});

    EXPECT_EQ(operationHandler->isResident(device, *allocation), MemoryOperationsStatus::memoryNotFound);
    EXPECT_EQ(operationHandler->isResident(device->getSubDevice(0u), *allocation), MemoryOperationsStatus::memoryNotFound);
    EXPECT_EQ(operationHandler->isResident(device->getSubDevice(1u), *allocation), MemoryOperationsStatus::memoryNotFound);

    auto retVal = operationHandler->makeResident(device->getSubDevice(1u), std::span<GraphicsAllocation *>(&allocation, 1), false, false);

    EXPECT_EQ(retVal, MemoryOperationsStatus::success);
    EXPECT_EQ(operationHandler->isResident(device, *allocation), MemoryOperationsStatus::memoryNotFound);
    EXPECT_EQ(operationHandler->isResident(device->getSubDevice(0u), *allocation), MemoryOperationsStatus::memoryNotFound);
    EXPECT_EQ(operationHandler->isResident(device->getSubDevice(1u), *allocation), MemoryOperationsStatus::success);

    retVal = operationHandler->evict(device->getSubDevice(0u), *allocation);

    EXPECT_EQ(retVal, MemoryOperationsStatus::success);
    EXPECT_EQ(operationHandler->isResident(device, *allocation), MemoryOperationsStatus::memoryNotFound);
    EXPECT_EQ(operationHandler->isResident(device->getSubDevice(0u), *allocation), MemoryOperationsStatus::memoryNotFound);
    EXPECT_EQ(operationHandler->isResident(device->getSubDevice(1u), *allocation), MemoryOperationsStatus::success);

    retVal = operationHandler->evict(device->getSubDevice(1u), *allocation);

    EXPECT_EQ(retVal, MemoryOperationsStatus::success);
    EXPECT_EQ(operationHandler->isResident(device, *allocation), MemoryOperationsStatus::memoryNotFound);
    EXPECT_EQ(operationHandler->isResident(device->getSubDevice(0u), *allocation), MemoryOperationsStatus::memoryNotFound);
    EXPECT_EQ(operationHandler->isResident(device->getSubDevice(1u), *allocation), MemoryOperationsStatus::memoryNotFound);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, whenIoctlFailDuringEvictingThenUnrecoverableIsThrown) {
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize});

    EXPECT_EQ(operationHandler->isResident(device, *allocation), MemoryOperationsStatus::memoryNotFound);
    EXPECT_EQ(operationHandler->makeResident(device, std::span<GraphicsAllocation *>(&allocation, 1), false, false), MemoryOperationsStatus::success);
    EXPECT_EQ(operationHandler->isResident(device, *allocation), MemoryOperationsStatus::success);

    mock->getMockIoctlHelper()->vmUnbindResult = -1;

    EXPECT_NE(operationHandler->evict(device, *allocation), MemoryOperationsStatus::success);

    mock->getMockIoctlHelper()->vmUnbindResult = 0;
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, whenMakeResidentTwiceThenAllocIsBoundOnlyOnce) {
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize});

    EXPECT_EQ(operationHandler->makeResident(device, std::span<GraphicsAllocation *>(&allocation, 1), false, false), MemoryOperationsStatus::success);
    EXPECT_EQ(operationHandler->makeResident(device, std::span<GraphicsAllocation *>(&allocation, 1), false, false), MemoryOperationsStatus::success);
    EXPECT_EQ(operationHandler->isResident(device, *allocation), MemoryOperationsStatus::success);

    EXPECT_EQ(mock->getMockIoctlHelper()->vmBindCalled, 2u);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenBufferObjectSharedByTwoImportsWhenFirstImportIsFreedThenBufferObjectStaysBoundUntilLastImportIsFreed) {
    mock->outputHandle = 2u;
    TestedDrmMemoryManager::OsHandleData osHandleData{1u};
    AllocationProperties properties(device->getRootDeviceIndex(), false, MemoryConstants::pageSize, AllocationType::sharedBuffer, false, {});

    auto firstImport = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, true, nullptr);
    auto secondImport = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, true, nullptr);
    ASSERT_NE(nullptr, firstImport);
    ASSERT_NE(nullptr, secondImport);

    auto bo = static_cast<DrmAllocation *>(firstImport)->getBO();
    EXPECT_EQ(bo, static_cast<DrmAllocation *>(secondImport)->getBO());
    EXPECT_EQ(2u, bo->getRefCount());

    EXPECT_EQ(operationHandler->makeResident(device, std::span<GraphicsAllocation *>(&secondImport, 1), false, false), MemoryOperationsStatus::success);
    EXPECT_NE(0u, mock->getMockIoctlHelper()->vmBindCalled);

    memoryManager->freeGraphicsMemory(firstImport);
    EXPECT_EQ(0u, mock->getMockIoctlHelper()->vmUnbindCalled);
    EXPECT_EQ(1u, bo->getRefCount());

    memoryManager->freeGraphicsMemory(secondImport);
    EXPECT_NE(0u, mock->getMockIoctlHelper()->vmUnbindCalled);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenBoundSharedBufferObjectWhenLastReferenceIsReleasedAfterAllImportsSkippedUnbindThenBufferObjectIsUnbound) {
    mock->outputHandle = 2u;
    TestedDrmMemoryManager::OsHandleData osHandleData{1u};
    AllocationProperties properties(device->getRootDeviceIndex(), false, MemoryConstants::pageSize, AllocationType::sharedBuffer, false, {});

    auto firstImport = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, true, nullptr);
    auto secondImport = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, true, nullptr);
    ASSERT_NE(nullptr, firstImport);
    ASSERT_NE(nullptr, secondImport);

    auto bo = static_cast<DrmAllocation *>(firstImport)->getBO();
    EXPECT_EQ(operationHandler->makeResident(device, std::span<GraphicsAllocation *>(&secondImport, 1), false, false), MemoryOperationsStatus::success);

    bo->reference();
    memoryManager->freeGraphicsMemory(firstImport);
    memoryManager->freeGraphicsMemory(secondImport);
    EXPECT_EQ(0u, mock->getMockIoctlHelper()->vmUnbindCalled);
    EXPECT_EQ(1u, bo->getRefCount());

    memoryManager->unreference(bo, false);
    EXPECT_NE(0u, mock->getMockIoctlHelper()->vmUnbindCalled);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenBufferObjectSharedByTwoImportsWhenOneImportIsEvictedExplicitlyThenBufferObjectIsUnbound) {
    mock->outputHandle = 2u;
    TestedDrmMemoryManager::OsHandleData osHandleData{1u};
    AllocationProperties properties(device->getRootDeviceIndex(), false, MemoryConstants::pageSize, AllocationType::sharedBuffer, false, {});

    auto firstImport = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, true, nullptr);
    auto secondImport = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, true, nullptr);
    ASSERT_NE(nullptr, firstImport);
    ASSERT_NE(nullptr, secondImport);

    EXPECT_EQ(operationHandler->makeResident(device, std::span<GraphicsAllocation *>(&secondImport, 1), false, false), MemoryOperationsStatus::success);
    EXPECT_NE(0u, mock->getMockIoctlHelper()->vmBindCalled);

    EXPECT_EQ(operationHandler->evict(device, *firstImport), MemoryOperationsStatus::success);
    EXPECT_NE(0u, mock->getMockIoctlHelper()->vmUnbindCalled);

    memoryManager->freeGraphicsMemory(firstImport);
    memoryManager->freeGraphicsMemory(secondImport);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenNonReusableBufferObjectWithAnotherReferenceWhenAllocationIsEvictedThenBufferObjectIsUnbound) {
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize});
    ASSERT_NE(nullptr, allocation);
    auto bo = static_cast<DrmAllocation *>(allocation)->getBO();
    EXPECT_FALSE(bo->peekIsReusableAllocation());

    EXPECT_EQ(operationHandler->makeResident(device, std::span<GraphicsAllocation *>(&allocation, 1), false, false), MemoryOperationsStatus::success);
    EXPECT_NE(0u, mock->getMockIoctlHelper()->vmBindCalled);

    bo->reference();
    EXPECT_EQ(operationHandler->evict(device, *allocation), MemoryOperationsStatus::success);
    EXPECT_NE(0u, mock->getMockIoctlHelper()->vmUnbindCalled);

    bo->unreference();
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, WhenVmBindAvailableThenMemoryManagerReturnsSupportForIndirectAllocationsAsPack) {
    mock->bindAvailable = true;
    EXPECT_TRUE(memoryManager->allowIndirectAllocationsAsPack(0u));
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenHandlerCreatedWithAubDumpWhenAllocationsAreBoundInDefaultContextThenTheyAreNotBound) {
    mock->bindAvailable = true;
    executionEnvironment->rootDeviceEnvironments[0]->memoryOperationsInterface = DrmMemoryOperationsHandler::create(*mock, 0u, true);
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize});
    ASSERT_NE(nullptr, allocation);
    mock->getMockIoctlHelper()->vmBindCalled = 0u;

    memoryManager->bindAllocationsInDefaultContext(device->getRootDeviceIndex(), std::span<GraphicsAllocation *>(&allocation, 1));

    EXPECT_EQ(0u, mock->getMockIoctlHelper()->vmBindCalled);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenVmBindAvailableAndKeepDriverAllocationsResidentDisabledWhenAllocationsAreBoundInDefaultContextThenTheyAreBoundAndNotAlwaysResident) {
    mock->bindAvailable = true;
    operationHandler->setKeepDriverAllocationsResidentByDefault(false);
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize});
    ASSERT_NE(nullptr, allocation);
    mock->getMockIoctlHelper()->vmBindCalled = 0u;

    memoryManager->bindAllocationsInDefaultContext(device->getRootDeviceIndex(), std::span<GraphicsAllocation *>(&allocation, 1));

    EXPECT_NE(0u, mock->getMockIoctlHelper()->vmBindCalled);
    for (const auto &engine : memoryManager->getRegisteredEngines(device->getRootDeviceIndex())) {
        EXPECT_FALSE(allocation->isAlwaysResident(engine.osContext->getContextId()));
    }

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenPerContextVmsWhenAllocationsAreBoundInDefaultContextThenNothingIsBound) {
    mock->bindAvailable = true;
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize});
    ASSERT_NE(nullptr, allocation);
    mock->setPerContextVMRequired(true);
    mock->getMockIoctlHelper()->vmBindCalled = 0u;

    memoryManager->bindAllocationsInDefaultContext(device->getRootDeviceIndex(), std::span<GraphicsAllocation *>(&allocation, 1));

    EXPECT_EQ(0u, mock->getMockIoctlHelper()->vmBindCalled);

    mock->setPerContextVMRequired(false);
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenVmBindNotAvailableWhenAllocationsAreBoundInDefaultContextThenNothingIsBound) {
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize});
    ASSERT_NE(nullptr, allocation);
    mock->bindAvailable = false;
    mock->getMockIoctlHelper()->vmBindCalled = 0u;

    memoryManager->bindAllocationsInDefaultContext(device->getRootDeviceIndex(), std::span<GraphicsAllocation *>(&allocation, 1));

    EXPECT_EQ(0u, mock->getMockIoctlHelper()->vmBindCalled);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenNoVmBindSupportInDrmWhenCheckForSupportThenDefaultResidencyHandlerIsReturned) {
    mock->bindAvailable = false;
    auto handler = DrmMemoryOperationsHandler::create(*mock, 0u, false);

    mock->getMockIoctlHelper()->vmBindCalled = 0u;
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize});

    handler->makeResident(device, std::span<GraphicsAllocation *>(&allocation, 1), false, false);
    EXPECT_FALSE(mock->getMockIoctlHelper()->vmBindCalled);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenVmBindSupportAndNoMultiTileWhenCheckForSupportThenDefaultResidencyHandlerIsReturned) {
    debugManager.flags.CreateMultipleSubDevices.set(1u);
    mock->bindAvailable = false;

    auto handler = DrmMemoryOperationsHandler::create(*mock, 0u, false);

    mock->getMockIoctlHelper()->vmBindCalled = 0u;
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize});

    handler->makeResident(device, std::span<GraphicsAllocation *>(&allocation, 1), false, false);
    EXPECT_FALSE(mock->getMockIoctlHelper()->vmBindCalled);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenDisabledVmBindWhenCreateDrmHandlerThenVmBindIsNotUsed) {
    mock->getMockIoctlHelper()->vmBindResult = 0;
    mock->bindAvailable = false;
    auto handler = DrmMemoryOperationsHandler::create(*mock, 0u, false);

    mock->getMockIoctlHelper()->vmBindCalled = false;
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize});

    handler->makeResident(device, std::span<GraphicsAllocation *>(&allocation, 1), false, false);
    EXPECT_FALSE(mock->getMockIoctlHelper()->vmBindCalled);

    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_F(DrmMemoryOperationsHandlerBindTest, givenVmBindSupportAndMultiSubdeviceWhenPinBOThenVmBindToAllVMsIsCalledInsteadOfExec) {
    debugManager.flags.UseVmBind.set(1);
    mock->bindAvailable = true;

    BufferObject pinBB(device->getRootDeviceIndex(), mock, 3, 1, 0, 1);
    BufferObject boToPin(device->getRootDeviceIndex(), mock, 3, 2, 0, 1);
    BufferObject *boToPinPtr = &boToPin;

    pinBB.pin(&boToPinPtr, 1u, device->getDefaultEngine().osContext, 0u, 0u);

    EXPECT_EQ(mock->getMockIoctlHelper()->vmBindCalled, 2u);
    EXPECT_EQ(0, mock->ioctlCount.execbuffer2);
}

HWTEST_F(DrmMemoryOperationsHandlerBindTest, givenVmBindSupportAndMultiSubdeviceWhenValidateHostptrThenOnlyBindToSingleVMIsCalled) {
    debugManager.flags.UseVmBind.set(1);
    mock->bindAvailable = true;

    BufferObject pinBB(device->getRootDeviceIndex(), mock, 3, 1, 0, 1);
    BufferObject boToPin(device->getRootDeviceIndex(), mock, 3, 2, 0, 1);
    BufferObject *boToPinPtr = &boToPin;

    pinBB.validateHostPtr(&boToPinPtr, 1u, device->getDefaultEngine().osContext, 0u, 0u);

    EXPECT_EQ(mock->getMockIoctlHelper()->vmBindCalled, 1u);
    EXPECT_EQ(0, mock->ioctlCount.execbuffer2);
}

HWTEST_F(DrmMemoryOperationsHandlerBindTest, givenVmBindSupportAndMultiSubdeviceWhenValidateHostptrThenBindToGivenVm) {
    debugManager.flags.UseVmBind.set(1);
    mock->bindAvailable = true;

    BufferObject pinBB(device->getRootDeviceIndex(), mock, 3, 1, 0, 1);
    BufferObject boToPin(device->getRootDeviceIndex(), mock, 3, 2, 0, 1);
    BufferObject *boToPinPtr = &boToPin;
    uint32_t vmHandleId = 1u;

    pinBB.validateHostPtr(&boToPinPtr, 1u, device->getDefaultEngine().osContext, vmHandleId, 0u);

    EXPECT_EQ(mock->getMockIoctlHelper()->vmBindCalled, 1u);
    EXPECT_EQ(0, mock->ioctlCount.execbuffer2);
    EXPECT_EQ(mock->getMockIoctlHelper()->receivedVmBind->vmId, mock->getVirtualMemoryAddressSpace(vmHandleId));
}

HWTEST_F(DrmMemoryOperationsHandlerBindTest, givenVmBindSupportAndMultiSubdeviceWhenValidateMultipleBOsAndFirstBindFailsThenOnlyOneBindCalledAndErrorReturned) {
    debugManager.flags.UseVmBind.set(1);
    mock->bindAvailable = true;
    mock->getMockIoctlHelper()->vmBindResult = -1;

    BufferObject pinBB(device->getRootDeviceIndex(), mock, 3, 1, 0, 1);
    BufferObject boToPin(device->getRootDeviceIndex(), mock, 3, 2, 0, 1);
    BufferObject boToPin2(device->getRootDeviceIndex(), mock, 3, 3, 0, 1);
    BufferObject *boToPinPtr[] = {&boToPin, &boToPin2};

    auto ret = pinBB.validateHostPtr(boToPinPtr, 2u, device->getDefaultEngine().osContext, 0u, 0u);

    EXPECT_EQ(ret, -1);

    EXPECT_EQ(mock->getMockIoctlHelper()->receivedVmBind->handle, 2u);
    EXPECT_EQ(0, mock->ioctlCount.execbuffer2);
}

struct DrmMemoryOperationsHandlerBindWithPerContextVms : public DrmMemoryOperationsHandlerBindFixture<2> {
    void SetUp() override {
        DrmMemoryOperationsHandlerBindFixture<2>::setUp(true);
    }

    void TearDown() override {
        DrmMemoryOperationsHandlerBindFixture<2>::TearDown();
    }
};

HWTEST_F(DrmMemoryOperationsHandlerBindWithPerContextVms, givenVmBindMultipleSubdevicesAndPErContextVmsWhenValidateHostptrThenCorrectContextsVmIdIsUsed) {
    mock->bindAvailable = true;
    mock->incrementVmId = true;

    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new (std::nothrow) TestedDrmMemoryManager(true,
                                                                                                    false,
                                                                                                    true,
                                                                                                    *executionEnvironment));

    auto &engines = memoryManager->allRegisteredEngines[this->device->getRootDeviceIndex()];
    engines = EngineControlContainer{this->device->allEngines};
    engines.insert(engines.end(), this->device->getSubDevice(0)->getAllEngines().begin(), this->device->getSubDevice(0)->getAllEngines().end());
    engines.insert(engines.end(), this->device->getSubDevice(1)->getAllEngines().begin(), this->device->getSubDevice(1)->getAllEngines().end());
    for (auto &engine : engines) {
        engine.osContext->incRefInternal();
    }
    auto rootDeviceIndex = this->device->getRootDeviceIndex();
    auto rootDefaultContext = static_cast<OsContextLinux *>(memoryManager->getDefaultEngineContext(rootDeviceIndex, DeviceBitfield(0b11)));
    auto subDevice0DefaultContext = static_cast<OsContextLinux *>(memoryManager->getDefaultEngineContext(rootDeviceIndex, DeviceBitfield(0b01)));
    auto subDevice1DefaultContext = static_cast<OsContextLinux *>(memoryManager->getDefaultEngineContext(rootDeviceIndex, DeviceBitfield(0b10)));
    ASSERT_NE(nullptr, rootDefaultContext);
    ASSERT_NE(nullptr, subDevice0DefaultContext);
    ASSERT_NE(nullptr, subDevice1DefaultContext);

    auto vmIdForRootContext = rootDefaultContext->getDrmVmIds()[0];
    auto vmIdForContext0 = subDevice0DefaultContext->getDrmVmIds()[0];
    auto vmIdForContext1 = subDevice1DefaultContext->getDrmVmIds()[1];

    EXPECT_NE(0u, vmIdForRootContext);
    EXPECT_NE(0u, vmIdForContext0);
    EXPECT_NE(0u, vmIdForContext1);

    AllocationData allocationData;
    allocationData.size = 13u;
    allocationData.hostPtr = reinterpret_cast<const void *>(0x5001);
    allocationData.rootDeviceIndex = device->getRootDeviceIndex();
    allocationData.storageInfo.subDeviceBitfield = device->getDeviceBitfield();

    auto allocation = memoryManager->allocateGraphicsMemoryForNonSvmHostPtr(allocationData);
    EXPECT_NE(nullptr, allocation);

    memoryManager->freeGraphicsMemory(allocation);

    EXPECT_EQ(mock->getMockIoctlHelper()->vmBindCalled, 1u);
    EXPECT_EQ(vmIdForRootContext, mock->getMockIoctlHelper()->receivedVmBind->vmId);
    EXPECT_EQ(0, mock->ioctlCount.execbuffer2);
    auto vmBindCalledBefore = mock->getMockIoctlHelper()->vmBindCalled;

    allocationData.storageInfo.subDeviceBitfield = device->getSubDevice(0)->getDeviceBitfield();
    allocation = memoryManager->allocateGraphicsMemoryForNonSvmHostPtr(allocationData);

    EXPECT_NE(nullptr, allocation);

    memoryManager->freeGraphicsMemory(allocation);

    EXPECT_EQ(vmBindCalledBefore + 1, mock->getMockIoctlHelper()->vmBindCalled);
    EXPECT_EQ(vmIdForContext0, mock->getMockIoctlHelper()->receivedVmBind->vmId);
    EXPECT_EQ(0, mock->ioctlCount.execbuffer2);
    vmBindCalledBefore = mock->getMockIoctlHelper()->vmBindCalled;

    allocationData.storageInfo.subDeviceBitfield = device->getSubDevice(1)->getDeviceBitfield();
    allocation = memoryManager->allocateGraphicsMemoryForNonSvmHostPtr(allocationData);

    EXPECT_NE(nullptr, allocation);

    memoryManager->freeGraphicsMemory(allocation);

    EXPECT_EQ(vmBindCalledBefore + 1, mock->getMockIoctlHelper()->vmBindCalled);
    EXPECT_EQ(vmIdForContext1, mock->getMockIoctlHelper()->receivedVmBind->vmId);
    EXPECT_EQ(0, mock->ioctlCount.execbuffer2);
}

HWTEST_F(DrmMemoryOperationsHandlerBindWithPerContextVms, givenVmBindMultipleRootDevicesAndPerContextVmsWhenValidateHostptrThenCorrectContextsVmIdIsUsed) {
    mock->bindAvailable = true;
    mock->incrementVmId = true;

    auto device1 = devices[1].get();
    auto mock1 = executionEnvironment->rootDeviceEnvironments[1]->osInterface->getDriverModel()->as<DrmMockForBindHandler>();
    mock1->bindAvailable = true;
    mock1->incrementVmId = true;

    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new (std::nothrow) TestedDrmMemoryManager(true,
                                                                                                    false,
                                                                                                    true,
                                                                                                    *executionEnvironment));

    {

        auto &engines = memoryManager->allRegisteredEngines[this->device->getRootDeviceIndex()];
        engines = EngineControlContainer{this->device->allEngines};
        engines.insert(engines.end(), this->device->getSubDevice(0)->getAllEngines().begin(), this->device->getSubDevice(0)->getAllEngines().end());
        engines.insert(engines.end(), this->device->getSubDevice(1)->getAllEngines().begin(), this->device->getSubDevice(1)->getAllEngines().end());
        for (auto &engine : engines) {
            engine.osContext->incRefInternal();
        }
    }

    {
        auto &engines = memoryManager->allRegisteredEngines[device1->getRootDeviceIndex()];
        engines = EngineControlContainer{this->device->allEngines};
        engines.insert(engines.end(), device1->getSubDevice(0)->getAllEngines().begin(), device1->getSubDevice(0)->getAllEngines().end());
        engines.insert(engines.end(), device1->getSubDevice(1)->getAllEngines().begin(), device1->getSubDevice(1)->getAllEngines().end());
        for (auto &engine : engines) {
            engine.osContext->incRefInternal();
        }
    }
    auto device0DefaultContext = static_cast<OsContextLinux *>(memoryManager->getDefaultEngineContext(this->device->getRootDeviceIndex(), DeviceBitfield(0b11)));
    auto device0SubDevice0DefaultContext = static_cast<OsContextLinux *>(memoryManager->getDefaultEngineContext(this->device->getRootDeviceIndex(), DeviceBitfield(0b01)));
    auto device1DefaultContext = static_cast<OsContextLinux *>(memoryManager->getDefaultEngineContext(device1->getRootDeviceIndex(), DeviceBitfield(0b11)));
    auto device1SubDevice0DefaultContext = static_cast<OsContextLinux *>(memoryManager->getDefaultEngineContext(device1->getRootDeviceIndex(), DeviceBitfield(0b01)));
    ASSERT_NE(nullptr, device0DefaultContext);
    ASSERT_NE(nullptr, device0SubDevice0DefaultContext);
    ASSERT_NE(nullptr, device1DefaultContext);
    ASSERT_NE(nullptr, device1SubDevice0DefaultContext);

    auto vmIdForDevice0 = device0DefaultContext->getDrmVmIds()[0];
    auto vmIdForDevice0Subdevice0 = device0SubDevice0DefaultContext->getDrmVmIds()[0];
    auto vmIdForDevice1 = device1DefaultContext->getDrmVmIds()[0];
    auto vmIdForDevice1Subdevice0 = device1SubDevice0DefaultContext->getDrmVmIds()[0];
    EXPECT_NE(0u, vmIdForDevice0);
    EXPECT_NE(0u, vmIdForDevice0Subdevice0);
    EXPECT_NE(0u, vmIdForDevice1);
    EXPECT_NE(0u, vmIdForDevice1Subdevice0);

    AllocationData allocationData;
    allocationData.size = 13u;
    allocationData.hostPtr = reinterpret_cast<const void *>(0x5001);
    allocationData.rootDeviceIndex = device1->getRootDeviceIndex();
    allocationData.storageInfo.subDeviceBitfield = device1->getDeviceBitfield();

    mock->getMockIoctlHelper()->vmBindCalled = 0;
    mock1->getMockIoctlHelper()->vmBindCalled = 0;

    auto allocation = memoryManager->allocateGraphicsMemoryForNonSvmHostPtr(allocationData);
    EXPECT_NE(nullptr, allocation);

    memoryManager->freeGraphicsMemory(allocation);

    EXPECT_EQ(mock->getMockIoctlHelper()->vmBindCalled, 0u);
    EXPECT_EQ(mock1->getMockIoctlHelper()->vmBindCalled, 1u);
    EXPECT_EQ(vmIdForDevice1, mock1->getMockIoctlHelper()->receivedVmBind->vmId);

    auto vmBindCalledBefore = mock1->getMockIoctlHelper()->vmBindCalled;

    allocationData.storageInfo.subDeviceBitfield = device->getSubDevice(0)->getDeviceBitfield();
    allocation = memoryManager->allocateGraphicsMemoryForNonSvmHostPtr(allocationData);

    EXPECT_NE(nullptr, allocation);

    memoryManager->freeGraphicsMemory(allocation);

    EXPECT_EQ(vmBindCalledBefore + 1, mock1->getMockIoctlHelper()->vmBindCalled);

    EXPECT_FALSE(mock->getMockIoctlHelper()->receivedVmBind.has_value());
    EXPECT_EQ(vmIdForDevice1Subdevice0, mock1->getMockIoctlHelper()->receivedVmBind->vmId);
}

HWTEST_F(DrmMemoryOperationsHandlerBindTest, givenDirectSubmissionWhenPinBOThenVmBindIsCalledInsteadOfExec) {
    debugManager.flags.UseVmBind.set(1);
    mock->bindAvailable = true;
    device->getDefaultEngine().osContext->setDirectSubmissionActive();

    BufferObject pinBB(device->getRootDeviceIndex(), mock, 3, 1, 0, 1);
    BufferObject boToPin(device->getRootDeviceIndex(), mock, 3, 2, 0, 1);
    BufferObject *boToPinPtr = &boToPin;

    pinBB.pin(&boToPinPtr, 1u, device->getDefaultEngine().osContext, 0u, 0u);

    EXPECT_TRUE(mock->getMockIoctlHelper()->vmBindCalled);
    EXPECT_EQ(0, mock->ioctlCount.execbuffer2);
}

HWTEST_F(DrmMemoryOperationsHandlerBindTest, givenDirectSubmissionAndValidateHostptrWhenPinBOThenVmBindIsCalledInsteadOfExec) {
    debugManager.flags.UseVmBind.set(1);
    mock->bindAvailable = true;
    device->getDefaultEngine().osContext->setDirectSubmissionActive();

    BufferObject pinBB(device->getRootDeviceIndex(), mock, 3, 1, 0, 1);
    BufferObject boToPin(device->getRootDeviceIndex(), mock, 3, 2, 0, 1);
    BufferObject *boToPinPtr = &boToPin;

    pinBB.validateHostPtr(&boToPinPtr, 1u, device->getDefaultEngine().osContext, 0u, 0u);

    EXPECT_TRUE(mock->getMockIoctlHelper()->vmBindCalled);
    EXPECT_EQ(0, mock->ioctlCount.execbuffer2);
}

HWTEST_F(DrmMemoryOperationsHandlerBindTest, givenVmBindSupportWhenPinBOThenAllocIsBound) {
    struct MockBO : public BufferObject {
        using BufferObject::bindInfo;
        using BufferObject::BufferObject;
    };
    debugManager.flags.UseVmBind.set(1);
    mock->bindAvailable = true;

    BufferObject pinBB(device->getRootDeviceIndex(), mock, 3, 1, 0, 1);
    MockBO boToPin(device->getRootDeviceIndex(), mock, 3, 2, 0, 1);
    BufferObject *boToPinPtr = &boToPin;

    auto ret = pinBB.pin(&boToPinPtr, 1u, device->getDefaultEngine().osContext, 0u, 0u);

    EXPECT_TRUE(boToPin.bindInfo[0u][0u]);
    EXPECT_FALSE(ret);
}

HWTEST_F(DrmMemoryOperationsHandlerBindTest, givenVmBindSupportWhenPinBOAndVmBindFailedThenAllocIsNotBound) {
    struct MockBO : public BufferObject {
        using BufferObject::bindInfo;
        using BufferObject::BufferObject;
    };
    debugManager.flags.UseVmBind.set(1);
    mock->bindAvailable = true;
    mock->getMockIoctlHelper()->vmBindResult = -1;

    BufferObject pinBB(device->getRootDeviceIndex(), mock, 3, 1, 0, 1);
    MockBO boToPin(device->getRootDeviceIndex(), mock, 3, 2, 0, 1);
    BufferObject *boToPinPtr = &boToPin;

    auto ret = pinBB.pin(&boToPinPtr, 1u, device->getDefaultEngine().osContext, 0u, 0u);

    EXPECT_FALSE(boToPin.bindInfo[0u][0u]);
    EXPECT_TRUE(ret);
}

HWTEST_F(DrmMemoryOperationsHandlerBindTest, givenCsrTagAllocatorsWhenDestructingCsrThenAllInternalAllocationsAreUnbound) {
    debugManager.flags.UseVmBind.set(1);
    mock->bindAvailable = true;
    auto csr = std::make_unique<UltCommandStreamReceiver<FamilyType>>(*executionEnvironment, 0, DeviceBitfield(1));
    auto osContext = memoryManager->createAndRegisterOsContext(csr.get(), EngineDescriptorHelper::getDefaultDescriptor());
    csr->setupContext(*osContext);

    auto timestampStorageAlloc = csr->getTimestampPacketAllocator()->getTag()->getBaseGraphicsAllocation()->getDefaultGraphicsAllocation();
    auto hwTimeStampsAlloc = csr->getEventTsAllocator()->getTag()->getBaseGraphicsAllocation()->getDefaultGraphicsAllocation();
    auto hwPerfCounterAlloc = csr->getEventPerfCountAllocator(4)->getTag()->getBaseGraphicsAllocation()->getDefaultGraphicsAllocation();

    operationHandler->makeResident(device, std::span<GraphicsAllocation *>(&timestampStorageAlloc, 1), false, false);
    operationHandler->makeResident(device, std::span<GraphicsAllocation *>(&hwTimeStampsAlloc, 1), false, false);
    operationHandler->makeResident(device, std::span<GraphicsAllocation *>(&hwPerfCounterAlloc, 1), false, false);

    csr.reset();

    EXPECT_EQ(mock->getMockIoctlHelper()->vmBindCalled, mock->getMockIoctlHelper()->vmUnbindCalled);
}

HWTEST_F(DrmMemoryOperationsHandlerBindTest, givenPatIndexProgrammingEnabledWhenVmBindCalledThenSetPatIndexExtension) {
    debugManager.flags.UseVmBind.set(1);
    mock->bindAvailable = true;

    auto csr = std::make_unique<UltCommandStreamReceiver<FamilyType>>(*executionEnvironment, 0, DeviceBitfield(1));
    auto osContext = memoryManager->createAndRegisterOsContext(csr.get(), EngineDescriptorHelper::getDefaultDescriptor());
    csr->setupContext(*osContext);

    auto &productHelper = executionEnvironment->rootDeviceEnvironments[0]->getHelper<ProductHelper>();
    const bool usesTwoWayCoherentPat = productHelper.isL3FlushAfterPostSyncSupported() &&
                                       !debugManager.flags.Disable2WayCoherencyOverride.get() &&
                                       !CacheSettingsHelper::isAppTransientCoherentPatRequired(*executionEnvironment->rootDeviceEnvironments[0]->getHardwareInfo());
    const auto expectedGmmPatIndex = usesTwoWayCoherentPat ? MockGmmClientContextBase::MockPatIndex::twoWayCoherent
                                                           : MockGmmClientContextBase::MockPatIndex::cached;

    uint64_t gpuAddress = 0x123000;
    size_t size = 1;
    BufferObject bo(0, mock, static_cast<uint64_t>(MockGmmClientContextBase::MockPatIndex::cached), 0, 1, 1);
    DrmAllocation allocation(0, 1, AllocationType::buffer, &bo, nullptr, gpuAddress, size, MemoryPool::system4KBPages);

    auto allocationPtr = static_cast<GraphicsAllocation *>(&allocation);

    mock->getMockIoctlHelper()->receivedVmBindPatIndex.reset();
    mock->getMockIoctlHelper()->receivedVmUnbindPatIndex.reset();

    auto gmm = mock->createBufferGmm(allocation.getAllocationType(), CachePolicy::writeBack, true, size);
    bo.setPatIndex(mock->getPatIndex(*gmm, allocation.getAllocationType(), CachePolicy::writeBack, true));

    operationHandler->makeResident(device, std::span<GraphicsAllocation *>(&allocationPtr, 1), false, false);

    if (!productHelper.isVmBindPatIndexProgrammingSupported()) {
        EXPECT_FALSE(mock->getMockIoctlHelper()->receivedVmBindPatIndex);

        operationHandler->evict(device, allocation);
        EXPECT_FALSE(mock->getMockIoctlHelper()->receivedVmUnbindPatIndex);
        return;
    }

    auto expectedIndex = productHelper.overridePatIndex(false, static_cast<uint64_t>(expectedGmmPatIndex), allocation.getAllocationType());
    expectedIndex = mock->overrideSystemMemoryPatIndex(expectedIndex);

    EXPECT_EQ(expectedIndex, mock->getMockIoctlHelper()->receivedVmBindPatIndex.value());

    operationHandler->evict(device, allocation);
    EXPECT_EQ(expectedIndex, mock->getMockIoctlHelper()->receivedVmUnbindPatIndex.value());
}

HWTEST_F(DrmMemoryOperationsHandlerBindTest, givenPatIndexErrorAndUncachedDebugFlagSetWhenGetPatIndexCalledThenAbort) {
    debugManager.flags.UseVmBind.set(1);
    debugManager.flags.ForceAllResourcesUncached.set(1);
    mock->bindAvailable = true;
    auto csr = std::make_unique<UltCommandStreamReceiver<FamilyType>>(*executionEnvironment, 0, DeviceBitfield(1));
    auto osContext = memoryManager->createAndRegisterOsContext(csr.get(), EngineDescriptorHelper::getDefaultDescriptor());
    csr->setupContext(*osContext);
    auto &productHelper = executionEnvironment->rootDeviceEnvironments[0]->getHelper<ProductHelper>();
    const auto &hwInfo = *executionEnvironment->rootDeviceEnvironments[0]->getHardwareInfo();
    bool closSupported = (hwInfo.caps.numCacheRegions > 0);
    bool patIndexProgrammingSupported = productHelper.isVmBindPatIndexProgrammingSupported();
    if (!closSupported || !patIndexProgrammingSupported) {
        GTEST_SKIP();
    }

    static_cast<MockGmmClientContextBase *>(executionEnvironment->rootDeviceEnvironments[0]->getGmmClientContext())->returnErrorOnPatIndexQuery = true;

    MockGmm gmm(executionEnvironment->rootDeviceEnvironments[0]->getGmmHelper());
    EXPECT_ANY_THROW(mock->getPatIndex(gmm, AllocationType::buffer, CachePolicy::writeBack, false));
}

HWTEST_F(DrmMemoryOperationsHandlerBindTest, givenUncachedDebugFlagSetWhenVmBindCalledThenSetCorrectPatIndexExtension) {
    debugManager.flags.UseVmBind.set(1);
    debugManager.flags.ForceAllResourcesUncached.set(1);
    mock->bindAvailable = true;

    auto csr = std::make_unique<UltCommandStreamReceiver<FamilyType>>(*executionEnvironment, 0, DeviceBitfield(1));
    auto osContext = memoryManager->createAndRegisterOsContext(csr.get(), EngineDescriptorHelper::getDefaultDescriptor());
    csr->setupContext(*osContext);

    auto &productHelper = executionEnvironment->rootDeviceEnvironments[0]->getHelper<ProductHelper>();

    if (!productHelper.isVmBindPatIndexProgrammingSupported()) {
        GTEST_SKIP();
    }

    mock->getMockIoctlHelper()->receivedVmBindPatIndex.reset();
    mock->getMockIoctlHelper()->receivedVmUnbindPatIndex.reset();

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize});
    operationHandler->makeResident(device, std::span<GraphicsAllocation *>(&allocation, 1), false, false);

    auto expectedIndex = productHelper.overridePatIndex(true, static_cast<uint64_t>(MockGmmClientContextBase::MockPatIndex::uncached), allocation->getAllocationType());

    EXPECT_EQ(expectedIndex, mock->getMockIoctlHelper()->receivedVmBindPatIndex.value());

    operationHandler->evict(device, *allocation);
    EXPECT_EQ(expectedIndex, mock->getMockIoctlHelper()->receivedVmUnbindPatIndex.value());
    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_F(DrmMemoryOperationsHandlerBindTest, givenDebugFlagSetWhenVmBindCalledThenOverridePatIndex) {
    debugManager.flags.UseVmBind.set(1);
    debugManager.flags.OverridePatIndex.set(1);

    mock->bindAvailable = true;
    mock->vmBindPatIndexProgrammingSupported = true;

    auto csr = std::make_unique<UltCommandStreamReceiver<FamilyType>>(*executionEnvironment, 0, DeviceBitfield(1));
    auto osContext = memoryManager->createAndRegisterOsContext(csr.get(), EngineDescriptorHelper::getDefaultDescriptor());
    csr->setupContext(*osContext);

    auto timestampStorageAlloc = csr->getTimestampPacketAllocator()->getTag()->getBaseGraphicsAllocation()->getDefaultGraphicsAllocation();

    operationHandler->makeResident(device, std::span<GraphicsAllocation *>(&timestampStorageAlloc, 1), false, false);

    EXPECT_EQ(1u, mock->getMockIoctlHelper()->receivedVmBindPatIndex.value());

    operationHandler->evict(device, *timestampStorageAlloc);

    EXPECT_EQ(1u, mock->getMockIoctlHelper()->receivedVmUnbindPatIndex.value());
}

HWTEST_F(DrmMemoryOperationsHandlerBindTest, givenDebugFlagSetWhenVmBindCalledThenOverridePatIndexForDeviceMem) {
    debugManager.flags.UseVmBind.set(1);
    debugManager.flags.OverridePatIndex.set(1);
    debugManager.flags.OverridePatIndexForDeviceMemory.set(2);
    debugManager.flags.OverridePatIndexForSystemMemory.set(3);

    mock->bindAvailable = true;
    mock->vmBindPatIndexProgrammingSupported = true;

    auto csr = std::make_unique<UltCommandStreamReceiver<FamilyType>>(*executionEnvironment, 0, DeviceBitfield(1));
    auto osContext = memoryManager->createAndRegisterOsContext(csr.get(), EngineDescriptorHelper::getDefaultDescriptor());
    csr->setupContext(*osContext);

    MockGmm gmm(executionEnvironment->rootDeviceEnvironments[0]->getGmmHelper());
    auto patIndex = mock->getPatIndex(gmm, AllocationType::buffer, CachePolicy::writeBack, false);
    EXPECT_EQ(2u, patIndex);

    MockBufferObject bo(0, mock, patIndex, 0, 0, 1);
    DrmAllocation allocation(0, 1u /*num gmms*/, AllocationType::buffer, &bo, nullptr, 0x1234000, 1, MemoryPool::localMemory);

    GraphicsAllocation *allocPtr = &allocation;

    operationHandler->makeResident(device, std::span<GraphicsAllocation *>(&allocPtr, 1), false, false);

    EXPECT_EQ(2u, mock->getMockIoctlHelper()->receivedVmBindPatIndex.value());

    operationHandler->evict(device, allocation);

    EXPECT_EQ(2u, mock->getMockIoctlHelper()->receivedVmUnbindPatIndex.value());
}

HWTEST_F(DrmMemoryOperationsHandlerBindTest, givenDebugFlagSetWhenVmBindCalledThenOverridePatIndexForSystemMem) {
    debugManager.flags.UseVmBind.set(1);
    debugManager.flags.OverridePatIndex.set(1);
    debugManager.flags.OverridePatIndexForDeviceMemory.set(2);
    debugManager.flags.OverridePatIndexForSystemMemory.set(3);

    mock->bindAvailable = true;
    mock->vmBindPatIndexProgrammingSupported = true;

    auto csr = std::make_unique<UltCommandStreamReceiver<FamilyType>>(*executionEnvironment, 0, DeviceBitfield(1));
    auto osContext = memoryManager->createAndRegisterOsContext(csr.get(), EngineDescriptorHelper::getDefaultDescriptor());
    csr->setupContext(*osContext);

    MockGmm gmm(executionEnvironment->rootDeviceEnvironments[0]->getGmmHelper());
    auto patIndex = mock->getPatIndex(gmm, AllocationType::buffer, CachePolicy::writeBack, true);
    EXPECT_EQ(3u, patIndex);

    MockBufferObject bo(0, mock, patIndex, 0, 0, 1);
    DrmAllocation allocation(0, 1u /*num gmms*/, AllocationType::buffer, &bo, nullptr, 0x1234000, 1, MemoryPool::system4KBPages);

    GraphicsAllocation *allocPtr = &allocation;

    operationHandler->makeResident(device, std::span<GraphicsAllocation *>(&allocPtr, 1), false, false);

    EXPECT_EQ(3u, mock->getMockIoctlHelper()->receivedVmBindPatIndex.value());

    operationHandler->evict(device, allocation);

    EXPECT_EQ(3u, mock->getMockIoctlHelper()->receivedVmUnbindPatIndex.value());
}

HWTEST_F(DrmMemoryOperationsHandlerBindTest, givenDebugFlagSetWhenVmBindCalledThenOverridePatIndexForAllocationsMatchingBitmask) {
    debugManager.flags.UseVmBind.set(1);
    debugManager.flags.OverridePatIndex.set(7);
    debugManager.flags.OverridePatIndexForAllocations.set(1 << static_cast<int32_t>(AllocationType::buffer));

    mock->bindAvailable = true;
    mock->vmBindPatIndexProgrammingSupported = true;

    auto csr = std::make_unique<UltCommandStreamReceiver<FamilyType>>(*executionEnvironment, 0, DeviceBitfield(1));
    auto osContext = memoryManager->createAndRegisterOsContext(csr.get(), EngineDescriptorHelper::getDefaultDescriptor());
    csr->setupContext(*osContext);

    MockGmm gmm(executionEnvironment->rootDeviceEnvironments[0]->getGmmHelper());
    auto patIndex = mock->getPatIndex(gmm, AllocationType::buffer, CachePolicy::writeBack, false);
    EXPECT_EQ(7u, patIndex);

    MockBufferObject bo(0, mock, patIndex, 0, 0, 1);
    DrmAllocation allocation(0, 1u /*num gmms*/, AllocationType::buffer, &bo, nullptr, 0x1234000, 1, MemoryPool::localMemory);

    GraphicsAllocation *allocPtr = &allocation;

    operationHandler->makeResident(device, std::span<GraphicsAllocation *>(&allocPtr, 1), false, false);

    EXPECT_EQ(7u, mock->getMockIoctlHelper()->receivedVmBindPatIndex.value());

    operationHandler->evict(device, allocation);

    EXPECT_EQ(7u, mock->getMockIoctlHelper()->receivedVmUnbindPatIndex.value());
}

HWTEST_F(DrmMemoryOperationsHandlerBindTest, givenDebugFlagSetWhenVmBindCalledThenDoNotOverridePatIndexForAllocationsNotMatchingBitmask) {
    debugManager.flags.UseVmBind.set(1);
    debugManager.flags.OverridePatIndex.set(7);
    // bitmask matches AllocationType::bufferHostMemory, not AllocationType::buffer queried below
    debugManager.flags.OverridePatIndexForAllocations.set(1 << static_cast<int32_t>(AllocationType::bufferHostMemory));

    mock->bindAvailable = true;
    mock->vmBindPatIndexProgrammingSupported = true;

    MockGmm gmm(executionEnvironment->rootDeviceEnvironments[0]->getGmmHelper());
    EXPECT_NE(7u, mock->getPatIndex(gmm, AllocationType::buffer, CachePolicy::writeBack, false));
}

template <uint32_t numRootDevices, bool perContextVms>
struct DrmMemoryOperationsHandlerBindClosFixture : public DrmMemoryOperationsHandlerBindFixture<numRootDevices> {
    void SetUp() override {
        DrmMemoryOperationsHandlerBindFixture<numRootDevices>::setUp(perContextVms);
        if (this->executionEnvironment->rootDeviceEnvironments[0]->getHardwareInfo()->caps.numCacheRegions == 0) {
            GTEST_SKIP();
        }
        debugManager.flags.UseVmBind.set(1);
        this->mock->bindAvailable = true;

        CacheReservationParameters l2CacheParameters{};
        CacheReservationParameters l3CacheParameters{};
        l3CacheParameters.maxSize = 64 * MemoryConstants::kiloByte;
        l3CacheParameters.maxNumRegions = 2;
        l3CacheParameters.maxNumWays = 32;
        this->mock->getMockIoctlHelper()->closSupported = true;
        this->mock->cacheInfo.reset(new CacheInfo(*this->mock->getIoctlHelper(), l2CacheParameters, l3CacheParameters));
    }

    DrmAllocation *allocateResidentAllocation() {
        auto allocation = this->memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{this->device->getRootDeviceIndex(), MemoryConstants::pageSize});
        EXPECT_EQ(MemoryOperationsStatus::success, this->operationHandler->makeResident(this->device, std::span<GraphicsAllocation *>(&allocation, 1), false, false));
        return static_cast<DrmAllocation *>(allocation);
    }

    MemoryOperationsStatus setCacheAdvice(DrmAllocation &allocation, CacheRegion cacheRegion) {
        return allocation.setCacheAdvice(this->mock, cacheRegionSize, cacheRegion, false, [this, &allocation] {
            EngineCompletionSnapshot completionSnapshot;
            this->memoryManager->captureEngineCompletionSnapshot(allocation, completionSnapshot);
            return !isEngineCompletionSnapshotReady(completionSnapshot);
        });
    }

    uint64_t getClosPatIndex(CacheRegion cacheRegion) const {
        return this->executionEnvironment->rootDeviceEnvironments[0]->template getHelper<ProductHelper>().getPatIndex(cacheRegion, CachePolicy::writeBack);
    }

    uint32_t countBindings(DrmAllocation &allocation) const {
        std::set<std::pair<uint32_t, uint32_t>> bindings;
        for (const auto &engine : this->memoryManager->getRegisteredEngines(allocation.getRootDeviceIndex())) {
            const auto &deviceBitfield = engine.osContext->getDeviceBitfield();
            for (uint32_t vmHandleId = 0u; vmHandleId < deviceBitfield.size(); vmHandleId++) {
                if (!deviceBitfield.test(vmHandleId)) {
                    continue;
                }
                auto bo = allocation.getBOForVmHandle(vmHandleId);
                const auto bindInfoContextId = bo->getOsContextId(engine.osContext);
                if (bo->getBindInfo()[bindInfoContextId][vmHandleId]) {
                    bindings.insert({bindInfoContextId, vmHandleId});
                }
            }
        }
        return static_cast<uint32_t>(bindings.size());
    }

    static constexpr size_t cacheRegionSize = 32 * MemoryConstants::kiloByte;
};

using DrmMemoryOperationsHandlerBindClosTest = DrmMemoryOperationsHandlerBindClosFixture<1u, false>;

TEST_F(DrmMemoryOperationsHandlerBindClosTest, givenClosEnabledAndAllocationToBeCachedInCacheRegionWhenVmBindIsCalledThenSetPatIndexCorrespondingToRequestedRegion) {
    auto csr = std::make_unique<MockCommandStreamReceiver>(*executionEnvironment, 0, 1);
    auto osContext = memoryManager->createAndRegisterOsContext(csr.get(), EngineDescriptorHelper::getDefaultDescriptor());
    csr->setupContext(*osContext);

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize});

    for (auto cacheRegion : {CacheRegion::region1, CacheRegion::region2}) {
        EXPECT_EQ(MemoryOperationsStatus::success, setCacheAdvice(*static_cast<DrmAllocation *>(allocation), cacheRegion));

        mock->getMockIoctlHelper()->receivedVmBindPatIndex.reset();
        operationHandler->makeResident(device, std::span<GraphicsAllocation *>(&allocation, 1), false, false);

        auto patIndex = getClosPatIndex(cacheRegion);

        EXPECT_EQ(patIndex, mock->getMockIoctlHelper()->receivedVmBindPatIndex.value());

        mock->getMockIoctlHelper()->receivedVmUnbindPatIndex.reset();
        operationHandler->evict(device, *allocation);

        EXPECT_EQ(patIndex, mock->getMockIoctlHelper()->receivedVmUnbindPatIndex.value());
    }

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindClosTest, givenResidentAllocationWhenCacheAdviceIsSetThenAllocationIsBoundAgainWithClosPatIndex) {
    auto allocation = allocateResidentAllocation();
    const auto bindings = countBindings(*allocation);
    ASSERT_NE(0u, bindings);
    auto ioctlHelper = mock->getMockIoctlHelper();
    ioctlHelper->receivedVmBindPatIndex.reset();

    EXPECT_EQ(MemoryOperationsStatus::success, setCacheAdvice(*allocation, CacheRegion::region1));

    EXPECT_EQ(getClosPatIndex(CacheRegion::region1), ioctlHelper->receivedVmBindPatIndex.value());
    EXPECT_EQ(bindings, countBindings(*allocation));

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindClosTest, givenAdvisedResidentAllocationWhenSameCacheAdviceIsSetAgainThenAllocationIsNotBoundAgain) {
    auto allocation = allocateResidentAllocation();
    EXPECT_EQ(MemoryOperationsStatus::success, setCacheAdvice(*allocation, CacheRegion::region1));
    auto ioctlHelper = mock->getMockIoctlHelper();
    const auto vmBindCalledBefore = ioctlHelper->vmBindCalled;
    const auto vmUnbindCalledBefore = ioctlHelper->vmUnbindCalled;

    EXPECT_EQ(MemoryOperationsStatus::success, setCacheAdvice(*allocation, CacheRegion::region1));

    EXPECT_EQ(vmBindCalledBefore, ioctlHelper->vmBindCalled);
    EXPECT_EQ(vmUnbindCalledBefore, ioctlHelper->vmUnbindCalled);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindClosTest, givenResidentAllocationWhenBindWithClosPatIndexFailsThenCacheAdviceFailsAndAllocationIsBoundWithPreviousPatIndex) {
    constexpr uint32_t bindAttemptsPerFailedBind = 2u;
    auto allocation = allocateResidentAllocation();
    auto bo = allocation->getBO();
    const auto creationPatIndex = bo->peekPatIndex();
    const auto bindings = countBindings(*allocation);
    auto ioctlHelper = mock->getMockIoctlHelper();
    ioctlHelper->vmBindFailuresToInject = bindAttemptsPerFailedBind;

    EXPECT_EQ(MemoryOperationsStatus::failed, setCacheAdvice(*allocation, CacheRegion::region1));

    EXPECT_EQ(creationPatIndex, bo->peekPatIndex());
    EXPECT_EQ(CacheRegion::defaultRegion, bo->peekCacheRegion());
    EXPECT_EQ(creationPatIndex, ioctlHelper->receivedVmBindPatIndex.value());
    EXPECT_EQ(bindings, countBindings(*allocation));

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindClosTest, givenResidentAllocationNeverAdvisedWhenCacheAdviceForDefaultRegionIsSetThenAllocationIsNotBoundAgain) {
    auto allocation = allocateResidentAllocation();
    const auto creationPatIndex = allocation->getBO()->peekPatIndex();
    auto ioctlHelper = mock->getMockIoctlHelper();
    const auto vmBindCalledBefore = ioctlHelper->vmBindCalled;
    const auto vmUnbindCalledBefore = ioctlHelper->vmUnbindCalled;

    EXPECT_EQ(MemoryOperationsStatus::success, setCacheAdvice(*allocation, CacheRegion::defaultRegion));

    EXPECT_EQ(vmBindCalledBefore, ioctlHelper->vmBindCalled);
    EXPECT_EQ(vmUnbindCalledBefore, ioctlHelper->vmUnbindCalled);
    EXPECT_EQ(creationPatIndex, allocation->getBO()->peekPatIndex());

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindClosTest, givenResidentAllocationAdvisedToReservedRegionWhenCacheAdviceForDefaultRegionIsSetThenAllocationIsBoundAgainWithCreationPatIndex) {
    auto allocation = allocateResidentAllocation();
    const auto creationPatIndex = allocation->getBO()->peekPatIndex();
    ASSERT_NE(getClosPatIndex(CacheRegion::region1), creationPatIndex);
    EXPECT_EQ(MemoryOperationsStatus::success, setCacheAdvice(*allocation, CacheRegion::region1));
    auto ioctlHelper = mock->getMockIoctlHelper();
    ioctlHelper->receivedVmBindPatIndex.reset();

    EXPECT_EQ(MemoryOperationsStatus::success, setCacheAdvice(*allocation, CacheRegion::defaultRegion));

    EXPECT_EQ(creationPatIndex, ioctlHelper->receivedVmBindPatIndex.value());
    EXPECT_EQ(CacheRegion::defaultRegion, allocation->getBO()->peekCacheRegion());

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindClosTest, givenBindFailureWhenAdvisedAllocationIsMovedToDefaultRegionThenItStaysInReservedRegionAndLaterMoveRestoresCreationPatIndex) {
    constexpr uint32_t bindAttemptsPerFailedBind = 2u;
    auto allocation = allocateResidentAllocation();
    auto bo = allocation->getBO();
    const auto creationPatIndex = bo->peekPatIndex();
    const auto closPatIndex = getClosPatIndex(CacheRegion::region1);
    EXPECT_EQ(MemoryOperationsStatus::success, setCacheAdvice(*allocation, CacheRegion::region1));
    auto ioctlHelper = mock->getMockIoctlHelper();
    ioctlHelper->vmBindFailuresToInject = bindAttemptsPerFailedBind;

    EXPECT_EQ(MemoryOperationsStatus::failed, setCacheAdvice(*allocation, CacheRegion::defaultRegion));
    EXPECT_EQ(closPatIndex, bo->peekPatIndex());
    EXPECT_EQ(CacheRegion::region1, bo->peekCacheRegion());

    EXPECT_EQ(MemoryOperationsStatus::success, setCacheAdvice(*allocation, CacheRegion::defaultRegion));
    EXPECT_EQ(creationPatIndex, bo->peekPatIndex());
    EXPECT_EQ(CacheRegion::defaultRegion, bo->peekCacheRegion());

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindClosTest, givenResidentAllocationInUseWhenCacheAdviceIsSetThenInUseIsReturnedAndAllocationIsNotBoundAgain) {
    auto allocation = allocateResidentAllocation();
    auto bo = allocation->getBO();
    const auto creationPatIndex = bo->peekPatIndex();
    const auto &engine = device->getDefaultEngine();
    const auto completedTaskCount = static_cast<TaskCountType>(*engine.commandStreamReceiver->getTagAddress());
    allocation->updateTaskCount(completedTaskCount + 1, engine.osContext->getContextId());
    auto ioctlHelper = mock->getMockIoctlHelper();
    const auto vmBindCalledBefore = ioctlHelper->vmBindCalled;
    const auto vmUnbindCalledBefore = ioctlHelper->vmUnbindCalled;

    EXPECT_EQ(MemoryOperationsStatus::inUse, setCacheAdvice(*allocation, CacheRegion::region1));

    EXPECT_EQ(vmUnbindCalledBefore, ioctlHelper->vmUnbindCalled);
    EXPECT_EQ(vmBindCalledBefore, ioctlHelper->vmBindCalled);
    EXPECT_EQ(CacheRegion::defaultRegion, bo->peekCacheRegion());
    EXPECT_EQ(creationPatIndex, bo->peekPatIndex());

    allocation->updateTaskCount(completedTaskCount, engine.osContext->getContextId());
    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_F(DrmMemoryOperationsHandlerBindClosTest, givenAllocationTaskCountCompletedOnlyOnFirstPartitionWhenCacheAdviceIsSetThenInUseIsReturnedUntilSecondPartitionCompletes) {
    auto allocation = allocateResidentAllocation();
    auto bo = allocation->getBO();
    auto &csr = device->getUltCommandStreamReceiver<FamilyType>();
    csr.setActivePartitions(2u);
    csr.immWritePostSyncWriteOffset = static_cast<uint32_t>(sizeof(TagAddressType));
    const TaskCountType allocationTaskCount = 7u;
    auto tagAddress = csr.getTagAddress();
    tagAddress[0] = allocationTaskCount;
    tagAddress[1] = allocationTaskCount - 1;
    allocation->updateTaskCount(allocationTaskCount, csr.getOsContext().getContextId());
    auto ioctlHelper = mock->getMockIoctlHelper();
    const auto vmBindCalledBefore = ioctlHelper->vmBindCalled;
    const auto vmUnbindCalledBefore = ioctlHelper->vmUnbindCalled;

    EXPECT_EQ(MemoryOperationsStatus::inUse, setCacheAdvice(*allocation, CacheRegion::region1));
    EXPECT_EQ(vmUnbindCalledBefore, ioctlHelper->vmUnbindCalled);
    EXPECT_EQ(vmBindCalledBefore, ioctlHelper->vmBindCalled);
    EXPECT_EQ(CacheRegion::defaultRegion, bo->peekCacheRegion());

    tagAddress[1] = allocationTaskCount;
    EXPECT_EQ(MemoryOperationsStatus::success, setCacheAdvice(*allocation, CacheRegion::region1));
    EXPECT_EQ(CacheRegion::region1, bo->peekCacheRegion());

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindClosTest, givenAdvisedAllocationInUseWhenSameCacheAdviceIsSetAgainThenSuccessIsReturnedAndAllocationIsNotBoundAgain) {
    auto allocation = allocateResidentAllocation();
    EXPECT_EQ(MemoryOperationsStatus::success, setCacheAdvice(*allocation, CacheRegion::region1));
    const auto &engine = device->getDefaultEngine();
    const auto contextId = engine.osContext->getContextId();
    const auto completedTaskCount = static_cast<TaskCountType>(*engine.commandStreamReceiver->getTagAddress());
    allocation->updateTaskCount(completedTaskCount + 1, contextId);
    auto ioctlHelper = mock->getMockIoctlHelper();
    const auto vmBindCalledBefore = ioctlHelper->vmBindCalled;
    const auto vmUnbindCalledBefore = ioctlHelper->vmUnbindCalled;

    EXPECT_EQ(MemoryOperationsStatus::success, setCacheAdvice(*allocation, CacheRegion::region1));

    EXPECT_EQ(vmUnbindCalledBefore, ioctlHelper->vmUnbindCalled);
    EXPECT_EQ(vmBindCalledBefore, ioctlHelper->vmBindCalled);

    allocation->updateTaskCount(completedTaskCount, contextId);
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindClosTest, givenResidentAllocationWithCompletedTaskCountWhenCacheAdviceIsSetThenAllocationIsBoundAgainWithClosPatIndex) {
    auto allocation = allocateResidentAllocation();
    const auto &engine = device->getDefaultEngine();
    allocation->updateTaskCount(*engine.commandStreamReceiver->getTagAddress(), engine.osContext->getContextId());
    auto ioctlHelper = mock->getMockIoctlHelper();
    ioctlHelper->receivedVmBindPatIndex.reset();

    EXPECT_EQ(MemoryOperationsStatus::success, setCacheAdvice(*allocation, CacheRegion::region1));

    EXPECT_EQ(getClosPatIndex(CacheRegion::region1), ioctlHelper->receivedVmBindPatIndex.value());

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, whenIoctlFailDuringLockingThenOutOfMemoryIsThrown) {
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize});

    mock->getMockIoctlHelper()->vmBindResult = -1;
    EXPECT_EQ(operationHandler->isResident(device, *allocation), MemoryOperationsStatus::memoryNotFound);
    EXPECT_EQ(operationHandler->lock(device, std::span<GraphicsAllocation *>(&allocation, 1)), MemoryOperationsStatus::outOfMemory);
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, whenLockingDrmAllocationThenBosRequireExplicitLockedMemory) {

    BufferObjects bos;
    MockBufferObject mockBo1(0, mock, 3, 0, 0, 1), mockBo2(0, mock, 3, 0, 0, 1);
    mockBo1.setSize(1024);
    mockBo2.setSize(1024);
    bos.push_back(&mockBo1);
    bos.push_back(&mockBo2);
    GraphicsAllocation *mockDrmAllocation = new MockDrmAllocation(AllocationType::unknown, MemoryPool::localMemory, bos);
    mockDrmAllocation->storageInfo.memoryBanks = 3;
    EXPECT_EQ(2u, mockDrmAllocation->storageInfo.getNumBanks());

    mock->getMockIoctlHelper()->vmBindResult = 0;
    EXPECT_EQ(operationHandler->isResident(device, *mockDrmAllocation), MemoryOperationsStatus::memoryNotFound);

    EXPECT_EQ(operationHandler->lock(device, std::span<GraphicsAllocation *>(&mockDrmAllocation, 1)), MemoryOperationsStatus::success);
    EXPECT_EQ(operationHandler->isResident(device, *mockDrmAllocation), MemoryOperationsStatus::success);
    EXPECT_TRUE(mockDrmAllocation->isLockedMemory());
    EXPECT_TRUE(mockBo1.isExplicitLockedMemoryRequired());
    EXPECT_TRUE(mockBo2.isExplicitLockedMemoryRequired());

    delete mockDrmAllocation;
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenPreviouslyLockedMemoryWhenCallingResidentMemoryThenBosDoNotRequireExplicitLockedMemory) {

    BufferObjects bos;
    MockBufferObject mockBo(0, mock, 3, 0, 0, 1);
    mockBo.setSize(1024);
    bos.push_back(&mockBo);
    GraphicsAllocation *mockDrmAllocation = new MockDrmAllocation(AllocationType::unknown, MemoryPool::localMemory, bos);

    mock->getMockIoctlHelper()->vmBindResult = 0;
    mock->getMockIoctlHelper()->vmUnbindResult = 0;
    EXPECT_EQ(operationHandler->isResident(device, *mockDrmAllocation), MemoryOperationsStatus::memoryNotFound);

    EXPECT_EQ(operationHandler->lock(device, std::span<GraphicsAllocation *>(&mockDrmAllocation, 1)), MemoryOperationsStatus::success);
    EXPECT_EQ(operationHandler->isResident(device, *mockDrmAllocation), MemoryOperationsStatus::success);

    EXPECT_EQ(operationHandler->evict(device, *mockDrmAllocation), MemoryOperationsStatus::success);
    EXPECT_EQ(operationHandler->isResident(device, *mockDrmAllocation), MemoryOperationsStatus::memoryNotFound);
    EXPECT_FALSE(mockDrmAllocation->isLockedMemory());

    EXPECT_EQ(operationHandler->makeResident(device, std::span<GraphicsAllocation *>(&mockDrmAllocation, 1), false, false), MemoryOperationsStatus::success);
    EXPECT_EQ(operationHandler->isResident(device, *mockDrmAllocation), MemoryOperationsStatus::success);
    EXPECT_FALSE(mockDrmAllocation->isLockedMemory());
    EXPECT_FALSE(mockBo.isExplicitLockedMemoryRequired());

    delete mockDrmAllocation;
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenLockedAndResidentAllocationsWhenCallingEvictUnusedMemoryThenBothAllocationsAreNotEvicted) {
    auto allocation1 = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize});
    auto allocation2 = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize});
    allocation1->setAllocationType(AllocationType::buffer);
    allocation2->setAllocationType(AllocationType::buffer);

    EXPECT_EQ(operationHandler->isResident(device, *allocation1), MemoryOperationsStatus::memoryNotFound);
    EXPECT_EQ(operationHandler->isResident(device, *allocation2), MemoryOperationsStatus::memoryNotFound);

    EXPECT_EQ(operationHandler->lock(device, std::span<GraphicsAllocation *>(&allocation1, 1)), MemoryOperationsStatus::success);
    EXPECT_EQ(operationHandler->isResident(device, *allocation1), MemoryOperationsStatus::success);

    EXPECT_EQ(operationHandler->makeResident(device, std::span<GraphicsAllocation *>(&allocation2, 1), false, false), MemoryOperationsStatus::success);
    EXPECT_EQ(operationHandler->isResident(device, *allocation2), MemoryOperationsStatus::success);

    operationHandler->useBaseEvictUnused = true;
    EXPECT_EQ(operationHandler->evictUnusedCalled, 0u);
    EXPECT_EQ(operationHandler->evictUnusedAllocations(false, true), MemoryOperationsStatus::success);
    EXPECT_EQ(operationHandler->evictUnusedCalled, 1u);

    EXPECT_EQ(operationHandler->isResident(device, *allocation1), MemoryOperationsStatus::success);
    EXPECT_EQ(operationHandler->isResident(device, *allocation2), MemoryOperationsStatus::success);

    memoryManager->freeGraphicsMemory(allocation2);
    memoryManager->freeGraphicsMemory(allocation1);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, whenCallingMakeResidentThenVerifyImmediateBindingIsRequired) {
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize});
    EXPECT_EQ(operationHandler->makeResident(device, std::span<NEO::GraphicsAllocation *>(&allocation, 1), false, false), MemoryOperationsStatus::success);

    auto bo = static_cast<DrmAllocation *>(allocation)->getBO();
    EXPECT_TRUE(bo->isImmediateBindingRequired());
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenDrmMemoryOperationBindWhenCallingEvictAfterCallingResidentThenVerifyImmediateBindingIsNotRequired) {
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize});

    EXPECT_EQ(operationHandler->makeResident(device, std::span<NEO::GraphicsAllocation *>(&allocation, 1), false, false), MemoryOperationsStatus::success);

    auto bo = static_cast<DrmAllocation *>(allocation)->getBO();
    EXPECT_TRUE(bo->isImmediateBindingRequired());

    EXPECT_EQ(operationHandler->evict(device, *allocation), MemoryOperationsStatus::success);
    EXPECT_FALSE(bo->isImmediateBindingRequired());

    memoryManager->freeGraphicsMemory(allocation);
}

static void markCompressed(GraphicsAllocation &allocation, GmmHelper *gmmHelper) {
    if (allocation.getNumGmms() == 0u) {
        allocation.resizeGmms(1u);
    }
    if (allocation.getDefaultGmm() == nullptr) {
        allocation.setGmm(std::make_unique<MockGmm>(gmmHelper), 0u);
    }
    allocation.getDefaultGmm()->setCompressionEnabled(true);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenMultipleBufferObjectsAllocationWhenDecompressCalledThenDecompressFlagsAreCleared) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableLocalMemory.set(1);

    BufferObjects bos;
    MockBufferObject mockBo1(0, mock, 3, 0, 0, 1), mockBo2(0, mock, 3, 0, 0, 1);
    mockBo1.setSize(1024);
    mockBo2.setSize(1024);
    mockBo1.requireResourceDecompress(true);
    mockBo2.requireResourceDecompress(true);
    bos.push_back(&mockBo1);
    bos.push_back(&mockBo2);
    GraphicsAllocation *mockDrmAllocation = new MockDrmAllocation(AllocationType::unknown, MemoryPool::localMemory, bos);
    mockDrmAllocation->storageInfo.memoryBanks = 3;
    EXPECT_EQ(2u, mockDrmAllocation->storageInfo.getNumBanks());

    auto drmAllocation = static_cast<DrmAllocation *>(mockDrmAllocation);
    markCompressed(*mockDrmAllocation, device->getGmmHelper());

    auto status = operationHandler->decompress(device, *mockDrmAllocation);
    EXPECT_EQ(MemoryOperationsStatus::success, status);

    for (uint32_t vmHandleId = 0; vmHandleId < drmAllocation->getBOs().size(); vmHandleId++) {
        auto bo = drmAllocation->getBOs()[vmHandleId];
        if (bo) {
            EXPECT_FALSE(bo->isResourceDecompressRequired());
        }
    }
    delete mockDrmAllocation;
}

struct ScopedExtraEngine {
    ScopedExtraEngine(MockDevice *device, EngineControl engineControl) : device(device) {
        device->allEngines.push_back(engineControl);
    }
    ~ScopedExtraEngine() {
        device->allEngines.pop_back();
    }
    MockDevice *device;
};

HWTEST_F(DrmMemoryOperationsHandlerBindTest, givenAllocationSharedAcrossEnginesWhenDecompressCalledThenVmBindIssuedOncePerUniqueVmNotPerEngine) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableLocalMemory.set(1);

    VariableBackup<uint32_t> maxOsContextCountBackup(&MemoryManager::maxOsContextCount, MemoryManager::maxOsContextCount + 1);
    auto csr = std::make_unique<UltCommandStreamReceiver<FamilyType>>(*executionEnvironment, device->getRootDeviceIndex(), device->getDeviceBitfield());
    auto osContext = memoryManager->createAndRegisterOsContext(csr.get(), EngineDescriptorHelper::getDefaultDescriptor(device->getDeviceBitfield()));
    csr->setupContext(*osContext);
    csr->initializeResources(device->getPreemptionMode());
    ScopedExtraEngine extraEngine(device, EngineControl{csr.get(), osContext});

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize});
    ASSERT_NE(nullptr, allocation);
    markCompressed(*allocation, device->getGmmHelper());

    auto &engines = device->getAllEngines();
    ASSERT_GT(engines.size(), 1u);

    std::set<uint32_t> expectedVmIds;
    uint32_t preFixBindCount = 0u;
    for (auto &engine : engines) {
        auto deviceBitfield = engine.osContext->getDeviceBitfield();
        for (uint32_t vmHandleId = 0u; vmHandleId < deviceBitfield.size(); vmHandleId++) {
            if (deviceBitfield.test(vmHandleId)) {
                expectedVmIds.insert(mock->getVmIdForContext(*engine.osContext, vmHandleId));
                preFixBindCount++;
            }
        }
    }
    ASSERT_LT(expectedVmIds.size(), preFixBindCount);

    auto vmBindCalledBefore = mock->getMockIoctlHelper()->vmBindCalled;

    auto status = operationHandler->decompress(device, *allocation);
    EXPECT_EQ(MemoryOperationsStatus::success, status);

    EXPECT_EQ(vmBindCalledBefore + expectedVmIds.size(), mock->getMockIoctlHelper()->vmBindCalled);

    memoryManager->freeGraphicsMemory(allocation);
}

using DrmMemoryOperationsHandlerBindPerContextVmDecompressTest = DrmMemoryOperationsHandlerBindWithPerContextVms;

HWTEST_F(DrmMemoryOperationsHandlerBindPerContextVmDecompressTest, givenPerContextVmsWhenDecompressCalledThenVmBindIssuedOncePerDistinctRealVm) {
    mock->bindAvailable = true;
    mock->incrementVmId = true;

    VariableBackup<uint32_t> maxOsContextCountBackup(&MemoryManager::maxOsContextCount, MemoryManager::maxOsContextCount + 1);
    auto csr = std::make_unique<UltCommandStreamReceiver<FamilyType>>(*executionEnvironment, device->getRootDeviceIndex(), device->getDeviceBitfield());
    auto osContext = memoryManager->createAndRegisterOsContext(csr.get(), EngineDescriptorHelper::getDefaultDescriptor(device->getDeviceBitfield()));
    csr->setupContext(*osContext);
    csr->initializeResources(device->getPreemptionMode());
    ScopedExtraEngine extraEngine(device, EngineControl{csr.get(), osContext});

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize});
    ASSERT_NE(nullptr, allocation);
    markCompressed(*allocation, device->getGmmHelper());

    auto &engines = device->getAllEngines();
    ASSERT_GT(engines.size(), 1u);

    std::set<uint32_t> expectedVmIds;
    uint32_t preFixBindCount = 0u;
    for (auto &engine : engines) {
        auto deviceBitfield = engine.osContext->getDeviceBitfield();
        for (uint32_t vmHandleId = 0u; vmHandleId < deviceBitfield.size(); vmHandleId++) {
            if (deviceBitfield.test(vmHandleId)) {
                expectedVmIds.insert(mock->getVmIdForContext(*engine.osContext, vmHandleId));
                preFixBindCount++;
            }
        }
    }
    ASSERT_EQ(expectedVmIds.size(), preFixBindCount);

    auto vmBindCalledBefore = mock->getMockIoctlHelper()->vmBindCalled;

    auto status = operationHandler->decompress(device, *allocation);
    EXPECT_EQ(MemoryOperationsStatus::success, status);

    EXPECT_EQ(vmBindCalledBefore + expectedVmIds.size(), mock->getMockIoctlHelper()->vmBindCalled);

    memoryManager->freeGraphicsMemory(allocation);
}

using DrmMemoryOperationsHandlerBindPerContextVmClosTest = DrmMemoryOperationsHandlerBindClosFixture<2u, true>;

TEST_F(DrmMemoryOperationsHandlerBindPerContextVmClosTest, givenAllocationResidentInEveryContextAndTileWhenCacheAdviceIsSetThenItIsBoundAgainInEachOfThem) {
    auto allocation = allocateResidentAllocation();
    const auto bindings = countBindings(*allocation);
    ASSERT_LT(1u, device->getNumSubDevices());
    ASSERT_LT(device->getNumSubDevices(), bindings);
    auto ioctlHelper = mock->getMockIoctlHelper();
    const auto vmBindCalledBefore = ioctlHelper->vmBindCalled;
    const auto vmUnbindCalledBefore = ioctlHelper->vmUnbindCalled;

    EXPECT_EQ(MemoryOperationsStatus::success, setCacheAdvice(*allocation, CacheRegion::region1));

    EXPECT_EQ(vmUnbindCalledBefore + bindings, ioctlHelper->vmUnbindCalled);
    EXPECT_EQ(vmBindCalledBefore + bindings, ioctlHelper->vmBindCalled);
    EXPECT_EQ(bindings, countBindings(*allocation));

    memoryManager->freeGraphicsMemory(allocation);
}

template <typename FamilyType>
struct RegisteredOsContextNotInDeviceEngines {
    RegisteredOsContextNotInDeviceEngines(ExecutionEnvironment &executionEnvironment, MemoryManager &memoryManager, Device &device)
        : csr(executionEnvironment, device.getRootDeviceIndex(), device.getDeviceBitfield()) {
        osContext = memoryManager.createAndRegisterOsContext(&csr, EngineDescriptorHelper::getDefaultDescriptor(device.getDeviceBitfield()));
        csr.setupContext(*osContext);
    }

    VariableBackup<uint32_t> maxOsContextCountBackup{&MemoryManager::maxOsContextCount, MemoryManager::maxOsContextCount + 1};
    UltCommandStreamReceiver<FamilyType> csr;
    OsContext *osContext = nullptr;
};

using DrmMemoryOperationsHandlerBindPerContextVmResidencyTest = DrmMemoryOperationsHandlerBindWithPerContextVms;

HWTEST_F(DrmMemoryOperationsHandlerBindPerContextVmResidencyTest, givenPerContextVmsAndContextNotInDeviceEnginesWhenMakeResidentAndEvictOnDeviceThenResidencyIsUpdatedInAllRegisteredContexts) {
    RegisteredOsContextNotInDeviceEngines<FamilyType> extraContext(*executionEnvironment, *memoryManager, *device);
    auto osContext = extraContext.osContext;

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize});
    ASSERT_NE(nullptr, allocation);

    auto &registeredEngines = memoryManager->getRegisteredEngines(device->getRootDeviceIndex());
    ASSERT_GT(registeredEngines.size(), device->getAllEngines().size());

    EXPECT_EQ(MemoryOperationsStatus::success, operationHandler->makeResident(device, std::span<GraphicsAllocation *>(&allocation, 1), false, false));
    EXPECT_TRUE(osContext->isInitialized());
    for (const auto &engine : registeredEngines) {
        EXPECT_TRUE(allocation->isAlwaysResident(engine.osContext->getContextId()));
    }
    EXPECT_EQ(MemoryOperationsStatus::success, operationHandler->isResident(device, *allocation));

    EXPECT_EQ(MemoryOperationsStatus::success, operationHandler->evict(device, *allocation));
    for (const auto &engine : registeredEngines) {
        EXPECT_FALSE(allocation->isAlwaysResident(engine.osContext->getContextId()));
    }
    EXPECT_EQ(MemoryOperationsStatus::memoryNotFound, operationHandler->isResident(device, *allocation));

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindPerContextVmResidencyTest, givenPerContextVmsWhenMakeResidentOnSubDeviceThenAllocationIsResidentInRegisteredContextsUsingItsTileOnly) {
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize});
    ASSERT_NE(nullptr, allocation);
    auto subDevice = device->getSubDevice(1u);

    EXPECT_EQ(MemoryOperationsStatus::success, operationHandler->makeResident(subDevice, std::span<GraphicsAllocation *>(&allocation, 1), false, false));

    for (const auto &engine : memoryManager->getRegisteredEngines(device->getRootDeviceIndex())) {
        EXPECT_EQ(engine.osContext->getDeviceBitfield().test(1u), allocation->isAlwaysResident(engine.osContext->getContextId()));
    }
    EXPECT_EQ(MemoryOperationsStatus::success, operationHandler->isResident(subDevice, *allocation));
    EXPECT_EQ(MemoryOperationsStatus::memoryNotFound, operationHandler->isResident(device->getSubDevice(0u), *allocation));

    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_F(DrmMemoryOperationsHandlerBindTest, givenSharedVmAndContextNotInDeviceEnginesWhenMakeResidentOnDeviceThenOnlyDeviceEnginesAreHandled) {
    RegisteredOsContextNotInDeviceEngines<FamilyType> extraContext(*executionEnvironment, *memoryManager, *device);
    auto osContext = extraContext.osContext;

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize});
    ASSERT_NE(nullptr, allocation);

    EXPECT_EQ(MemoryOperationsStatus::success, operationHandler->makeResident(device, std::span<GraphicsAllocation *>(&allocation, 1), false, false));

    EXPECT_FALSE(osContext->isInitialized());
    EXPECT_FALSE(allocation->isAlwaysResident(osContext->getContextId()));
    for (const auto &engine : device->getAllEngines()) {
        EXPECT_TRUE(allocation->isAlwaysResident(engine.osContext->getContextId()));
    }

    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_F(DrmMemoryOperationsHandlerBindTest, givenAllocationWithPendingGpuWorkWhenDecompressCalledThenItDoesNotWaitForEnginesAndIssuesDecompressBind) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableLocalMemory.set(1);

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize});
    ASSERT_NE(nullptr, allocation);

    auto &engine = device->getAllEngines()[0];
    auto csr = static_cast<UltCommandStreamReceiver<FamilyType> *>(engine.commandStreamReceiver);
    csr->callBaseWaitForCompletionWithTimeout = false;
    *csr->getTagAddress() = 0u;
    allocation->updateTaskCount(1u, engine.osContext->getContextId());
    markCompressed(*allocation, device->getGmmHelper());

    auto waitCalledBefore = csr->waitForCompletionWithTimeoutTaskCountCalled.load();
    auto vmBindCalledBefore = mock->getMockIoctlHelper()->vmBindCalled;

    auto status = operationHandler->decompress(device, *allocation);

    EXPECT_EQ(waitCalledBefore, csr->waitForCompletionWithTimeoutTaskCountCalled.load());
    EXPECT_EQ(MemoryOperationsStatus::success, status);
    EXPECT_LT(vmBindCalledBefore, mock->getMockIoctlHelper()->vmBindCalled);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenDecompressCalledThenPagingFenceIsForcedAndWaitedOnPerBind) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableLocalMemory.set(1);

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize});
    ASSERT_NE(nullptr, allocation);

    markCompressed(*allocation, device->getGmmHelper());
    ASSERT_EQ(MemoryOperationsStatus::success, operationHandler->decompress(device, *allocation));

    auto vmBindCalledBefore = mock->getMockIoctlHelper()->vmBindCalled;
    auto waitUserFenceCalledBefore = mock->getMockIoctlHelper()->waitUserFenceCalled;
    markCompressed(*allocation, device->getGmmHelper());

    auto status = operationHandler->decompress(device, *allocation);
    EXPECT_EQ(MemoryOperationsStatus::success, status);

    auto vmBindIssued = mock->getMockIoctlHelper()->vmBindCalled - vmBindCalledBefore;
    ASSERT_GT(vmBindIssued, 0u);

    EXPECT_EQ(waitUserFenceCalledBefore + vmBindIssued, mock->getMockIoctlHelper()->waitUserFenceCalled);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenPatIndexProgrammingSupportedWhenDecompressCalledThenBindUsesUncompressedPatIndexQueriedWithResourceInfoOfAllocationGmm) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableLocalMemory.set(1);
    constexpr uint64_t boPatIndex = 0xba;

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize});
    ASSERT_NE(nullptr, allocation);
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    allocation->setDefaultGmm(std::make_unique<Gmm>(executionEnvironment->rootDeviceEnvironments[0]->getGmmHelper(), nullptr, MemoryConstants::pageSize, 0, GmmResourceUsageType::oclBufferCachelineMisaligned, StorageInfo{}, gmmRequirements));
    auto gmm = allocation->getDefaultGmm();
    gmm->setCompressionEnabled(true);

    auto drmAllocation = static_cast<DrmAllocation *>(allocation);
    for (auto bo : drmAllocation->getBOs()) {
        if (bo) {
            bo->setPatIndex(boPatIndex);
        }
    }
    mock->vmBindPatIndexProgrammingSupported = true;
    mock->getMockIoctlHelper()->receivedVmBind.reset();
    auto mockClientContext = static_cast<MockGmmClientContextBase *>(executionEnvironment->rootDeviceEnvironments[0]->getGmmClientContext());

    EXPECT_EQ(MemoryOperationsStatus::success, operationHandler->decompress(device, *allocation));

    EXPECT_EQ(gmm->gmmResourceInfo.get(), mockClientContext->passedResourceInfoForGetPatIndexQuery);
    EXPECT_FALSE(mockClientContext->passedCompressedSettingForGetPatIndexQuery);
    EXPECT_EQ(gmm->gmmResourceInfo->isCacheable(), mockClientContext->passedCpuCacheableSettingForGetPatIndexQuery);
    ASSERT_TRUE(mockClientContext->passedUsageTypeForGetPatIndexQuery.has_value());
    EXPECT_EQ(GmmResourceUsageType::oclBufferCachelineMisaligned, mockClientContext->passedUsageTypeForGetPatIndexQuery.value());
    ASSERT_TRUE(mock->getMockIoctlHelper()->receivedVmBind.has_value());
    EXPECT_EQ(static_cast<uint64_t>(MockGmmClientContextBase::MockPatIndex::uncached), mock->getMockIoctlHelper()->receivedVmBind->patIndex);
    for (auto bo : drmAllocation->getBOs()) {
        if (bo) {
            EXPECT_FALSE(bo->isResourceDecompressRequired());
            EXPECT_EQ(static_cast<uint64_t>(MockGmmClientContextBase::MockPatIndex::uncached), bo->peekPatIndex());
        }
    }

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenCompressedPatWhenDecompressSucceedsThenBindsAfterEvictionKeepNoCompressionPat) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableLocalMemory.set(1);
    mock->vmBindPatIndexProgrammingSupported = true;

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize});
    ASSERT_NE(nullptr, allocation);
    auto bo = static_cast<DrmAllocation *>(allocation)->getBO();
    const uint64_t noCompressionPat = device->getRootDeviceEnvironment().getGmmClientContext()->cachePolicyGetPATIndex(*allocation->getDefaultGmm()->gmmResourceInfo, GmmResourceUsageType::oclBuffer, false, false);
    const uint64_t compressedPat = noCompressionPat + 1;
    bo->setPatIndex(compressedPat);
    markCompressed(*allocation, device->getGmmHelper());

    mock->getMockIoctlHelper()->vmBindResult = -1;
    EXPECT_EQ(MemoryOperationsStatus::failed, operationHandler->decompress(device, *allocation));
    EXPECT_EQ(compressedPat, bo->peekPatIndex());
    EXPECT_TRUE(allocation->isCompressionEnabled());

    mock->getMockIoctlHelper()->vmBindResult = 0;
    EXPECT_EQ(MemoryOperationsStatus::success, operationHandler->decompress(device, *allocation));
    EXPECT_EQ(noCompressionPat, bo->peekPatIndex());
    EXPECT_FALSE(allocation->isCompressionEnabled());

    EXPECT_EQ(MemoryOperationsStatus::success, operationHandler->evict(device, *allocation));
    EXPECT_EQ(MemoryOperationsStatus::success, operationHandler->makeResident(device, std::span<GraphicsAllocation *>(&allocation, 1), false, false));
    ASSERT_TRUE(mock->getMockIoctlHelper()->receivedVmBind.has_value());
    EXPECT_EQ(noCompressionPat, mock->getMockIoctlHelper()->receivedVmBind->patIndex);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindClosTest, givenAllocationAdvisedToReservedRegionWhenItIsDecompressedThenClosPatIndexIsKeptAndMoveToDefaultRegionBindsNoCompressionPatIndex) {
    mock->vmBindPatIndexProgrammingSupported = true;
    auto allocation = allocateResidentAllocation();
    markCompressed(*allocation, device->getGmmHelper());
    auto bo = allocation->getBO();
    const auto closPatIndex = getClosPatIndex(CacheRegion::region1);
    const auto noCompressionPatIndex = mock->getDecompressPatIndex(*allocation->getDefaultGmm());
    const auto compressedPatIndex = noCompressionPatIndex + 1;
    ASSERT_NE(closPatIndex, noCompressionPatIndex);
    ASSERT_NE(closPatIndex, compressedPatIndex);
    bo->setPatIndex(compressedPatIndex);
    EXPECT_EQ(MemoryOperationsStatus::success, setCacheAdvice(*allocation, CacheRegion::region1));

    EXPECT_EQ(MemoryOperationsStatus::success, operationHandler->decompress(device, *allocation));
    EXPECT_EQ(closPatIndex, bo->peekPatIndex());

    auto ioctlHelper = mock->getMockIoctlHelper();
    ioctlHelper->receivedVmBindPatIndex.reset();
    EXPECT_EQ(MemoryOperationsStatus::success, setCacheAdvice(*allocation, CacheRegion::defaultRegion));
    EXPECT_EQ(noCompressionPatIndex, ioctlHelper->receivedVmBindPatIndex.value());
    EXPECT_EQ(noCompressionPatIndex, bo->peekPatIndex());

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenDecompressedAllocationWhenDecompressCalledAgainThenSuccessIsReturnedWithoutBinding) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableLocalMemory.set(1);

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize});
    ASSERT_NE(nullptr, allocation);
    markCompressed(*allocation, device->getGmmHelper());
    ASSERT_EQ(MemoryOperationsStatus::success, operationHandler->decompress(device, *allocation));
    EXPECT_FALSE(allocation->isCompressionEnabled());

    auto vmBindCalledBefore = mock->getMockIoctlHelper()->vmBindCalled;
    EXPECT_EQ(MemoryOperationsStatus::success, operationHandler->decompress(device, *allocation));
    EXPECT_EQ(vmBindCalledBefore, mock->getMockIoctlHelper()->vmBindCalled);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenAllocationWhenMakeResidentAsyncThenAllocationIsBoundAndMarkedAsAlwaysResident) {
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize});

    auto osContext = device->getDefaultEngine().osContext;
    EXPECT_EQ(mock->getMockIoctlHelper()->vmBindCalled, 0u);

    auto result = operationHandler->makeResidentAsync(osContext, allocation);
    EXPECT_EQ(MemoryOperationsStatus::success, result);

    EXPECT_TRUE(mock->getMockIoctlHelper()->vmBindCalled > 0u);
    EXPECT_TRUE(allocation->isAlwaysResident(osContext->getContextId()));

    auto drmAllocation = static_cast<DrmAllocation *>(allocation);
    auto bo = drmAllocation->getBO();
    EXPECT_TRUE(bo->isAsyncPagingFenceRequired());
    EXPECT_TRUE(bo->isImmediateBindingRequired());

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenChunkedAllocationWhenMakeResidentAsyncThenCorrectBoIsUsed) {
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize});
    allocation->storageInfo.isChunked = true;

    auto osContext = device->getDefaultEngine().osContext;
    auto result = operationHandler->makeResidentAsync(osContext, allocation);
    EXPECT_EQ(MemoryOperationsStatus::success, result);

    auto drmAllocation = static_cast<DrmAllocation *>(allocation);
    auto bo = drmAllocation->getBO();
    EXPECT_TRUE(bo->isAsyncPagingFenceRequired());

    result = operationHandler->waitForAsyncResidency(osContext, allocation);
    EXPECT_EQ(MemoryOperationsStatus::success, result);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenVmBindFailureWhenMakeResidentAsyncThenEvictUnusedAndRetry) {
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize});
    operationHandler->useBaseEvictUnused = false;

    mock->getMockIoctlHelper()->vmBindResult = -1;
    mock->baseErrno = false;
    mock->errnoRetVal = ENOSPC;

    auto osContext = device->getDefaultEngine().osContext;
    EXPECT_EQ(operationHandler->evictUnusedCalled, 0u);

    auto result = operationHandler->makeResidentAsync(osContext, allocation);
    EXPECT_EQ(MemoryOperationsStatus::outOfMemory, result);
    EXPECT_GT(operationHandler->evictUnusedCalled, 0u);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenVmBindFailureThenSuccessOnRetryWhenMakeResidentAsyncThenSucceeds) {
    struct MockDrmMemoryOperationsHandlerBindRetry : public DrmMemoryOperationsHandlerBind {
        using DrmMemoryOperationsHandlerBind::DrmMemoryOperationsHandlerBind;

        uint32_t evictUnusedCalled = 0;
        MockIoctlHelperWithCapture *mockIoctlHelper = nullptr;

        MemoryOperationsStatus evictUnusedAllocations(bool waitForCompletion, bool isLockNeeded) override {
            evictUnusedCalled++;
            if (mockIoctlHelper) {
                mockIoctlHelper->vmBindResult = 0;
            }
            return MemoryOperationsStatus::success;
        }
    };

    auto retryHandler = new MockDrmMemoryOperationsHandlerBindRetry(*executionEnvironment->rootDeviceEnvironments[0].get(), 0);
    retryHandler->mockIoctlHelper = mock->getMockIoctlHelper();
    executionEnvironment->rootDeviceEnvironments[0]->memoryOperationsInterface.reset(retryHandler);

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize});

    mock->getMockIoctlHelper()->vmBindResult = -1;
    mock->baseErrno = false;
    mock->errnoRetVal = ENOSPC;

    auto osContext = device->getDefaultEngine().osContext;
    auto result = retryHandler->makeResidentAsync(osContext, allocation);
    EXPECT_EQ(MemoryOperationsStatus::success, result);
    EXPECT_GT(retryHandler->evictUnusedCalled, 0u);

    mock->getMockIoctlHelper()->vmBindResult = 0;
    mock->baseErrno = true;

    memoryManager->freeGraphicsMemory(allocation);

    executionEnvironment->rootDeviceEnvironments[0]->memoryOperationsInterface.reset(new MockDrmMemoryOperationsHandlerBind(*executionEnvironment->rootDeviceEnvironments[0].get(), 0));
    operationHandler = static_cast<MockDrmMemoryOperationsHandlerBind *>(executionEnvironment->rootDeviceEnvironments[0]->memoryOperationsInterface.get());
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenLockedAllocationWhenMakeResidentAsyncThenExplicitLockedMemoryIsSet) {
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize});
    allocation->setLockedMemory(true);

    auto osContext = device->getDefaultEngine().osContext;
    auto result = operationHandler->makeResidentAsync(osContext, allocation);
    EXPECT_EQ(MemoryOperationsStatus::success, result);

    auto drmAllocation = static_cast<DrmAllocation *>(allocation);
    auto bo = drmAllocation->getBO();
    EXPECT_TRUE(bo->isExplicitLockedMemoryRequired());

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenAllocationWhenWaitForAsyncResidencyThenWaitOnPagingFenceIsCalled) {
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize});

    auto osContext = device->getDefaultEngine().osContext;

    auto result = operationHandler->makeResidentAsync(osContext, allocation);
    EXPECT_EQ(MemoryOperationsStatus::success, result);

    auto initialWaitUserFenceCalls = mock->getMockIoctlHelper()->waitUserFenceCalled;

    result = operationHandler->waitForAsyncResidency(osContext, allocation);
    EXPECT_EQ(MemoryOperationsStatus::success, result);

    EXPECT_GT(mock->getMockIoctlHelper()->waitUserFenceCalled, initialWaitUserFenceCalls);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenWaitOnPagingFenceFailsWhenWaitForAsyncResidencyThenGpuHangIsReturned) {
    struct MockDrmWaitFenceFail : public DrmMockForBindHandler {
        using DrmMockForBindHandler::DrmMockForBindHandler;

        int waitUserFence(uint32_t ctxId, uint64_t address, uint64_t value, ValueWidth dataWidth, int64_t timeout, uint16_t flags, bool userInterrupt, uint32_t externalInterruptId, GraphicsAllocation *allocForInterruptWait) override {
            return -1;
        }
    };

    auto osContext = device->getDefaultEngine().osContext;
    BufferObjects bos;
    auto mockDrm = std::make_unique<MockDrmWaitFenceFail>(*executionEnvironment->rootDeviceEnvironments[0]);
    mockDrm->setBindAvailable();
    BufferObject mockBo(device->getRootDeviceIndex(), mockDrm.get(), 3, 1, 0, 1);
    mockBo.setAsyncPagingFenceRequired();
    mockBo.incAsyncFenceVal(osContext, 0u);
    bos.push_back(&mockBo);

    MockDrmAllocation drmAlloc(AllocationType::unknown, MemoryPool::localMemory, bos);
    auto result = operationHandler->waitForAsyncResidency(osContext, &drmAlloc);
    EXPECT_EQ(MemoryOperationsStatus::gpuHangDetectedDuringOperation, result);
}

HWTEST_F(DrmMemoryOperationsHandlerBindWithPerContextVms, givenPerContextVMsWhenWaitForAsyncResidencyThenFenceAddressFromOsContextIsUsed) {
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize});
    auto osContext = device->getDefaultEngine().osContext;

    auto result = operationHandler->makeResidentAsync(osContext, allocation);
    EXPECT_EQ(MemoryOperationsStatus::success, result);

    mock->waitUserFenceParams.clear();

    result = operationHandler->waitForAsyncResidency(osContext, allocation);
    EXPECT_EQ(MemoryOperationsStatus::success, result);

    ASSERT_FALSE(mock->waitUserFenceParams.empty());
    auto bo = static_cast<DrmAllocation *>(allocation)->getBO();
    auto osContextLinux = static_cast<OsContextLinux *>(osContext);
    auto expectedAsyncFenceAddr = castToUint64(bo->getAsyncFenceAddr(osContext, 0u));
    auto regularFenceAddr = castToUint64(osContextLinux->getFenceAddr(0u));

    EXPECT_EQ(expectedAsyncFenceAddr, mock->waitUserFenceParams[0].address);
    EXPECT_NE(regularFenceAddr, mock->waitUserFenceParams[0].address);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenMultiBankAllocationWhenMakeResidentAsyncAndWaitForAsyncResidencyThenPerBankBoIsUsed) {
    BufferObjects bos;
    MockBufferObject mockBo0(0, mock, 3, 0, 0, 1);
    MockBufferObject mockBo1(0, mock, 3, 0, 0, 1);
    mockBo0.setSize(1024);
    mockBo1.setSize(1024);
    bos.push_back(&mockBo0);
    bos.push_back(&mockBo1);

    auto drmAlloc = new MockDrmAllocation(AllocationType::unknown, MemoryPool::localMemory, bos);
    drmAlloc->storageInfo.memoryBanks = 3;
    EXPECT_EQ(2u, drmAlloc->storageInfo.getNumBanks());

    auto osContext = device->getDefaultEngine().osContext;

    auto result = operationHandler->makeResidentAsync(osContext, drmAlloc);
    EXPECT_EQ(MemoryOperationsStatus::success, result);

    EXPECT_TRUE(mockBo0.isAsyncPagingFenceRequired());
    EXPECT_TRUE(mockBo1.isAsyncPagingFenceRequired());

    mock->waitUserFenceParams.clear();

    result = operationHandler->waitForAsyncResidency(osContext, drmAlloc);
    EXPECT_EQ(MemoryOperationsStatus::success, result);

    EXPECT_GE(mock->waitUserFenceParams.size(), 2u);

    delete drmAlloc;
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenSecondTileOsContextWhenMakeResidentAsyncThenFirstDrmIteratorIsSkipped) {
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize});
    auto osContext = device->getSubDevice(1u)->getDefaultEngine().osContext;
    EXPECT_FALSE(osContext->getDeviceBitfield().test(0));
    EXPECT_TRUE(osContext->getDeviceBitfield().test(1));

    auto result = operationHandler->makeResidentAsync(osContext, allocation);
    EXPECT_EQ(MemoryOperationsStatus::success, result);

    auto initialWaitUserFenceCalls = mock->getMockIoctlHelper()->waitUserFenceCalled;
    result = operationHandler->waitForAsyncResidency(osContext, allocation);
    EXPECT_EQ(MemoryOperationsStatus::success, result);
    EXPECT_GT(mock->getMockIoctlHelper()->waitUserFenceCalled, initialWaitUserFenceCalls);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenUsmHostAllocationBackedByFragmentsWhenMadeResidentAndEvictedThenFragmentsStayBoundInEveryVmUntilAllocationIsFreed) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableUsmHostPtrFragments.set(1);
    auto hostPtrBase = reinterpret_cast<void *>(0x100000);
    AllocationProperties properties(device->getRootDeviceIndex(), false, 2 * MemoryConstants::pageSize, AllocationType::bufferHostMemory, false, device->getDeviceBitfield());
    properties.flags.isUSMHostAllocation = true;
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(properties, ptrOffset(hostPtrBase, 0x40));
    ASSERT_NE(nullptr, allocation);
    ASSERT_EQ(3u, allocation->getFragmentCount());

    EXPECT_EQ(MemoryOperationsStatus::success, operationHandler->makeResident(device, std::span<GraphicsAllocation *>(&allocation, 1), false, false));
    EXPECT_EQ(6u, mock->getMockIoctlHelper()->vmBindCalled);

    EXPECT_EQ(MemoryOperationsStatus::success, operationHandler->evict(device, *allocation));
    EXPECT_EQ(0u, mock->getMockIoctlHelper()->vmUnbindCalled);

    memoryManager->freeGraphicsMemory(allocation);
    EXPECT_EQ(6u, mock->getMockIoctlHelper()->vmUnbindCalled);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenUsmHostAllocationBackedByFragmentsWhenMadeResidentAsyncThenEveryFragmentWaitsForPagingFence) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableUsmHostPtrFragments.set(1);
    auto hostPtrBase = reinterpret_cast<void *>(0x100000);
    AllocationProperties properties(device->getRootDeviceIndex(), false, 2 * MemoryConstants::pageSize, AllocationType::bufferHostMemory, false, device->getDeviceBitfield());
    properties.flags.isUSMHostAllocation = true;
    auto allocation = static_cast<DrmAllocation *>(memoryManager->allocateGraphicsMemoryWithProperties(properties, ptrOffset(hostPtrBase, 0x40)));
    ASSERT_NE(nullptr, allocation);
    ASSERT_EQ(3u, allocation->getFragmentCount());

    auto osContext = device->getDefaultEngine().osContext;
    EXPECT_EQ(MemoryOperationsStatus::success, operationHandler->makeResidentAsync(osContext, allocation));
    for (auto fragmentId = 0u; fragmentId < allocation->getFragmentCount(); fragmentId++) {
        auto bo = static_cast<OsHandleLinux *>(allocation->fragmentsStorage->fragmentStorageData[fragmentId].osHandleStorage)->bo;
        EXPECT_TRUE(bo->isAsyncPagingFenceRequired());
    }
    EXPECT_EQ(MemoryOperationsStatus::success, operationHandler->waitForAsyncResidency(osContext, allocation));

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenDriverInternalAllocationWhenMergedWithResidencyContainerThenItIsAlwaysResidentOnlyInThatContext) {
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize, AllocationType::commandBuffer});
    ASSERT_NE(nullptr, allocation);
    auto osContext = device->getDefaultEngine().osContext;
    ResidencyContainer residency{allocation};

    EXPECT_EQ(MemoryOperationsStatus::success, operationHandler->mergeWithResidencyContainer(osContext, residency));

    EXPECT_TRUE(allocation->isAlwaysResident(osContext->getContextId()));
    for (const auto &engine : device->getAllEngines()) {
        if (engine.osContext != osContext) {
            EXPECT_FALSE(allocation->isAlwaysResident(engine.osContext->getContextId()));
        }
    }

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenInternalHostMemoryAndHostFunctionAllocationsWhenMergedWithResidencyContainerThenTheyAreAlwaysResident) {
    auto internalHostMemory = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize, AllocationType::internalHostMemory});
    ASSERT_NE(nullptr, internalHostMemory);
    auto hostFunction = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize, AllocationType::hostFunction});
    ASSERT_NE(nullptr, hostFunction);
    auto osContext = device->getDefaultEngine().osContext;
    ResidencyContainer residency{internalHostMemory, hostFunction};

    EXPECT_EQ(MemoryOperationsStatus::success, operationHandler->mergeWithResidencyContainer(osContext, residency));

    EXPECT_TRUE(internalHostMemory->isAlwaysResident(osContext->getContextId()));
    EXPECT_TRUE(hostFunction->isAlwaysResident(osContext->getContextId()));

    memoryManager->freeGraphicsMemory(internalHostMemory);
    memoryManager->freeGraphicsMemory(hostFunction);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenUserAllocationWhenMergedWithResidencyContainerThenItIsNotAlwaysResident) {
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize, AllocationType::buffer});
    ASSERT_NE(nullptr, allocation);
    auto osContext = device->getDefaultEngine().osContext;
    ResidencyContainer residency{allocation};

    EXPECT_EQ(MemoryOperationsStatus::success, operationHandler->mergeWithResidencyContainer(osContext, residency));

    EXPECT_FALSE(allocation->isAlwaysResident(osContext->getContextId()));

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenKeepDriverAllocationsResidentDisabledWhenDriverInternalAllocationIsMergedThenItIsNotAlwaysResident) {
    debugManager.flags.KeepDriverAllocationsResident.set(0);
    MockDrmMemoryOperationsHandlerBind handler(*executionEnvironment->rootDeviceEnvironments[0], 0u);
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize, AllocationType::linearStream});
    ASSERT_NE(nullptr, allocation);
    auto osContext = device->getDefaultEngine().osContext;
    ResidencyContainer residency{allocation};

    EXPECT_EQ(MemoryOperationsStatus::success, handler.mergeWithResidencyContainer(osContext, residency));

    EXPECT_FALSE(allocation->isAlwaysResident(osContext->getContextId()));

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenHandlerCreatedWithAubDumpWhenDriverInternalAllocationIsMergedThenItIsNotAlwaysResident) {
    mock->callBaseIsVmBindAvailable = false;
    mock->setBindAvailable();
    auto handler = DrmMemoryOperationsHandler::create(*mock, 0u, true);
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize, AllocationType::internalHeap});
    ASSERT_NE(nullptr, allocation);
    auto osContext = device->getDefaultEngine().osContext;
    ResidencyContainer residency{allocation};

    EXPECT_EQ(MemoryOperationsStatus::success, handler->mergeWithResidencyContainer(osContext, residency));

    EXPECT_NE(0u, mock->getMockIoctlHelper()->vmBindCalled);
    EXPECT_FALSE(allocation->isAlwaysResident(osContext->getContextId()));

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenHandlerCreatedWithAubDumpAndKeepDriverAllocationsResidentEnabledWhenDriverInternalAllocationIsMergedThenItIsAlwaysResident) {
    debugManager.flags.KeepDriverAllocationsResident.set(1);
    mock->callBaseIsVmBindAvailable = false;
    mock->setBindAvailable();
    auto handler = DrmMemoryOperationsHandler::create(*mock, 0u, true);
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize, AllocationType::internalHeap});
    ASSERT_NE(nullptr, allocation);
    auto osContext = device->getDefaultEngine().osContext;
    ResidencyContainer residency{allocation};

    EXPECT_EQ(MemoryOperationsStatus::success, handler->mergeWithResidencyContainer(osContext, residency));

    EXPECT_NE(0u, mock->getMockIoctlHelper()->vmBindCalled);
    EXPECT_TRUE(allocation->isAlwaysResident(osContext->getContextId()));

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenBindFailureWhenDriverInternalAllocationIsMergedThenItIsNotAlwaysResident) {
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize, AllocationType::tagBuffer});
    ASSERT_NE(nullptr, allocation);
    auto osContext = device->getDefaultEngine().osContext;
    ResidencyContainer residency{allocation};
    mock->getMockIoctlHelper()->vmBindResult = -1;

    EXPECT_EQ(MemoryOperationsStatus::outOfMemory, operationHandler->mergeWithResidencyContainer(osContext, residency));

    EXPECT_FALSE(allocation->isAlwaysResident(osContext->getContextId()));

    mock->getMockIoctlHelper()->vmBindResult = 0;
    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_F(DrmMemoryOperationsHandlerBindTest, givenDriverInternalAllocationMergedOnceWhenCsrMakesItResidentAgainThenItIsNotAddedToResidencyListAndNotBoundAgain) {
    auto &csr = device->getUltCommandStreamReceiver<FamilyType>();
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize, AllocationType::globalFence});
    ASSERT_NE(nullptr, allocation);

    csr.makeResident(*allocation);
    ASSERT_EQ(1u, csr.getResidencyAllocations().size());
    EXPECT_EQ(MemoryOperationsStatus::success, operationHandler->mergeWithResidencyContainer(&csr.getOsContext(), csr.getResidencyAllocations()));
    csr.makeSurfacePackNonResident(csr.getResidencyAllocations(), true);
    auto vmBindCalls = mock->getMockIoctlHelper()->vmBindCalled;

    csr.makeResident(*allocation);

    EXPECT_EQ(0u, csr.getResidencyAllocations().size());
    EXPECT_TRUE(allocation->isAlwaysResident(csr.getOsContext().getContextId()));
    EXPECT_EQ(MemoryOperationsStatus::success, operationHandler->mergeWithResidencyContainer(&csr.getOsContext(), csr.getResidencyAllocations()));
    EXPECT_EQ(vmBindCalls, mock->getMockIoctlHelper()->vmBindCalled);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryOperationsHandlerBindTest, givenDriverInternalViewAllocationWhenMergedWithResidencyContainerThenViewAndParentAllocationAreAlwaysResident) {
    auto parentAllocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), MemoryConstants::pageSize64k, AllocationType::commandBuffer});
    ASSERT_NE(nullptr, parentAllocation);
    std::unique_ptr<GraphicsAllocation> view(parentAllocation->createView(MemoryConstants::pageSize, MemoryConstants::pageSize));
    auto osContext = device->getDefaultEngine().osContext;
    ResidencyContainer residency{view.get()};

    EXPECT_EQ(MemoryOperationsStatus::success, operationHandler->mergeWithResidencyContainer(osContext, residency));

    EXPECT_TRUE(view->isAlwaysResident(osContext->getContextId()));
    EXPECT_TRUE(parentAllocation->isAlwaysResident(osContext->getContextId()));

    view.reset();
    memoryManager->freeGraphicsMemory(parentAllocation);
}
