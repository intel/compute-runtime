/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/helpers/hw_info.h"
#include "shared/source/helpers/ptr_math.h"
#include "shared/source/os_interface/linux/drm_memory_operations_handler.h"
#include "shared/source/os_interface/linux/drm_neo.h"
#include "shared/source/os_interface/os_interface.h"
#include "shared/test/common/helpers/default_hw_info.h"
#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/libult/linux/drm_mock.h"
#include "shared/test/common/mocks/linux/mock_drm_command_stream_receiver.h"
#include "shared/test/common/mocks/linux/mock_drm_memory_manager.h"
#include "shared/test/common/mocks/mock_device.h"
#include "shared/test/common/mocks/mock_execution_environment.h"
#include "shared/test/common/mocks/mock_host_ptr_manager.h"
#include "shared/test/common/mocks/mock_internal_allocation_storage.h"
#include "shared/test/common/os_interface/linux/drm_memory_manager_fixture.h"
#include "shared/test/common/os_interface/linux/sys_calls_linux_ult.h"
#include "shared/test/common/test_macros/hw_test.h"

#include "gtest/gtest.h"

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace NEO {
extern bool disableBindDefaultInTests;
}
using namespace NEO;

struct DrmMemoryManagerMtTest : ::testing::Test {

    VariableBackup<bool> disableBindBackup{&disableBindDefaultInTests, false};
};

TEST_F(DrmMemoryManagerMtTest, givenDrmMemoryManagerWhenSharedAllocationIsCreatedFromMultipleThreadsThenSingleBoIsReused) {
    class MockDrm : public Drm {
      public:
        using Drm::setupIoctlHelper;
        MockDrm(int fd, RootDeviceEnvironment &rootDeviceEnvironment) : Drm(std::make_unique<HwDeviceIdDrm>(fd, ""), rootDeviceEnvironment) {}

        int ioctl(DrmIoctl request, void *arg) override {
            if (request == DrmIoctl::primeFdToHandle) {
                auto *primeToHandleParams = static_cast<PrimeHandle *>(arg);
                primeToHandleParams->handle = 10;
            }
            return 0;
        }
    };
    MockExecutionEnvironment executionEnvironment(defaultHwInfo.get());
    executionEnvironment.rootDeviceEnvironments[0]->osInterface = std::make_unique<OSInterface>();
    auto mock = new MockDrm(0, *executionEnvironment.rootDeviceEnvironments[0]);
    mock->setupIoctlHelper(defaultHwInfo->platform.eProductFamily);
    executionEnvironment.rootDeviceEnvironments[0]->osInterface->setDriverModel(std::unique_ptr<DriverModel>(mock));
    executionEnvironment.rootDeviceEnvironments[0]->memoryOperationsInterface = DrmMemoryOperationsHandler::create(*mock, 0u, false);

    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(executionEnvironment);

    TestedDrmMemoryManager::OsHandleData osHandleData{3u};
    constexpr size_t maxThreads = 10;

    GraphicsAllocation *createdAllocations[maxThreads];
    std::thread threads[maxThreads];
    std::atomic<size_t> index(0);
    std::atomic<size_t> allocateCount(0);

    auto createFunction = [&]() {
        size_t indexFree = index++;
        AllocationProperties properties(0, false, MemoryConstants::pageSize, AllocationType::sharedBuffer, false, {});
        createdAllocations[indexFree] = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, true, nullptr);
        EXPECT_NE(nullptr, createdAllocations[indexFree]);
        EXPECT_GE(1u, memoryManager->peekSharedBosSize());
        allocateCount++;
    };

    for (size_t i = 0; i < maxThreads; i++) {
        threads[i] = std::thread(createFunction);
    }

    while (allocateCount < maxThreads) {
        EXPECT_GE(1u, memoryManager->peekSharedBosSize());
    }

    for (size_t i = 0; i < maxThreads; i++) {
        threads[i].join();
        memoryManager->freeGraphicsMemory(createdAllocations[i]);
    }
}
TEST_F(DrmMemoryManagerMtTest, givenTwoBufferObjectsSharingHandleWhenFirstIsUnreferencedThenItDropsHandleOwnershipUnderSharingLockAndSecondClosesHandle) {
    class MockDrm : public Drm {
      public:
        using Drm::setupIoctlHelper;
        MockDrm(int fd, RootDeviceEnvironment &rootDeviceEnvironment) : Drm(std::make_unique<HwDeviceIdDrm>(fd, ""), rootDeviceEnvironment) {}

        int ioctl(DrmIoctl request, void *arg) override {
            if (request == DrmIoctl::gemClose) {
                gemCloseCalls++;
            }
            return 0;
        }
        std::atomic<uint32_t> gemCloseCalls{0u};
    };
    struct SharingLockExposingMemoryManager : public TestedDrmMemoryManager {
        using DrmMemoryManager::mtx;
        using TestedDrmMemoryManager::TestedDrmMemoryManager;
    };
    struct ObservedBufferObject : public BufferObject {
        using BufferObject::BufferObject;
        ~ObservedBufferObject() override {
            if (onDestroy) {
                onDestroy();
            }
        }
        std::function<void()> onDestroy;
    };

    MockExecutionEnvironment executionEnvironment(defaultHwInfo.get());
    executionEnvironment.rootDeviceEnvironments[0]->osInterface = std::make_unique<OSInterface>();
    auto mock = new MockDrm(0, *executionEnvironment.rootDeviceEnvironments[0]);
    mock->setupIoctlHelper(defaultHwInfo->platform.eProductFamily);
    executionEnvironment.rootDeviceEnvironments[0]->osInterface->setDriverModel(std::unique_ptr<DriverModel>(mock));
    executionEnvironment.rootDeviceEnvironments[0]->memoryOperationsInterface = DrmMemoryOperationsHandler::create(*mock, 0u, false);

    auto memoryManager = std::make_unique<SharingLockExposingMemoryManager>(executionEnvironment);

    constexpr int boHandle = 5;
    BufferObjectHandleWrapper firstOwner{boHandle, 0u};
    auto secondOwner = firstOwner.acquireSharedOwnership();
    auto firstBo = new ObservedBufferObject(0u, mock, 0u, std::move(firstOwner), MemoryConstants::pageSize, 1u);
    auto secondBo = new ObservedBufferObject(0u, mock, 0u, std::move(secondOwner), MemoryConstants::pageSize, 1u);
    firstBo->markAsSharedBoHandle();
    secondBo->markAsSharedBoHandle();

    bool sharingLockHeldOnDestroy = false;
    firstBo->onDestroy = [&]() {
        std::thread([&]() {
            std::unique_lock lock(memoryManager->mtx, std::try_to_lock);
            sharingLockHeldOnDestroy = !lock.owns_lock();
        }).join();
    };

    const auto gemCloseCallsBefore = mock->gemCloseCalls.load();
    memoryManager->unreference(firstBo, false);
    EXPECT_TRUE(sharingLockHeldOnDestroy);
    EXPECT_EQ(gemCloseCallsBefore, mock->gemCloseCalls.load());

    memoryManager->unreference(secondBo, false);
    EXPECT_EQ(gemCloseCallsBefore + 1u, mock->gemCloseCalls.load());
}

TEST_F(DrmMemoryManagerMtTest, givenSharedHandleWhenImportingPhysicalMemoryThenPrimeFdToHandleIsIssuedUnderSharingLock) {
    class MockDrm : public Drm {
      public:
        using Drm::setupIoctlHelper;
        MockDrm(int fd, RootDeviceEnvironment &rootDeviceEnvironment) : Drm(std::make_unique<HwDeviceIdDrm>(fd, ""), rootDeviceEnvironment) {}

        int ioctl(DrmIoctl request, void *arg) override {
            if (request == DrmIoctl::primeFdToHandle) {
                static_cast<PrimeHandle *>(arg)->handle = 1;
                if (onPrimeFdToHandle) {
                    onPrimeFdToHandle();
                }
            }
            return 0;
        }
        std::function<void()> onPrimeFdToHandle;
    };
    struct SharingLockExposingMemoryManager : public TestedDrmMemoryManager {
        using DrmMemoryManager::mtx;
        using TestedDrmMemoryManager::TestedDrmMemoryManager;
    };

    VariableBackup<off_t> lseekBackup(&SysCalls::lseekReturn, static_cast<off_t>(MemoryConstants::pageSize));
    MockExecutionEnvironment executionEnvironment(defaultHwInfo.get());
    executionEnvironment.rootDeviceEnvironments[0]->osInterface = std::make_unique<OSInterface>();
    auto mock = new MockDrm(0, *executionEnvironment.rootDeviceEnvironments[0]);
    mock->setupIoctlHelper(defaultHwInfo->platform.eProductFamily);
    executionEnvironment.rootDeviceEnvironments[0]->osInterface->setDriverModel(std::unique_ptr<DriverModel>(mock));
    executionEnvironment.rootDeviceEnvironments[0]->memoryOperationsInterface = DrmMemoryOperationsHandler::create(*mock, 0u, false);

    auto memoryManager = std::make_unique<SharingLockExposingMemoryManager>(executionEnvironment);

    bool sharingLockHeldOnPrimeFdToHandle = false;
    mock->onPrimeFdToHandle = [&]() {
        std::thread([&]() {
            std::unique_lock lock(memoryManager->mtx, std::try_to_lock);
            sharingLockHeldOnPrimeFdToHandle = !lock.owns_lock();
        }).join();
    };

    AllocationProperties properties(0, false, MemoryConstants::pageSize, AllocationType::buffer, false, {});
    properties.flags.isHostInaccessibleAllocation = true;
    TestedDrmMemoryManager::OsHandleData osHandleData{3u};
    auto allocation = memoryManager->createPhysicalGraphicsMemoryFromSharedHandle(osHandleData, properties);
    ASSERT_NE(nullptr, allocation);
    EXPECT_TRUE(sharingLockHeldOnPrimeFdToHandle);

    mock->onPrimeFdToHandle = nullptr;
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerMtTest, givenMultipleThreadsWhenSharedAllocationIsCreatedThenPrimeFdToHandleDoesNotRaceWithClose) {
    class MockDrm : public Drm {
      public:
        using Drm::setupIoctlHelper;
        MockDrm(int fd, RootDeviceEnvironment &rootDeviceEnvironment) : Drm(std::make_unique<HwDeviceIdDrm>(fd, ""), rootDeviceEnvironment) {
            primeFdHandle = 1;
            closeHandle = 1;
        }
        std::atomic<int> primeFdHandle;
        std::atomic<int> closeHandle;

        int ioctl(DrmIoctl request, void *arg) override {
            if (request == DrmIoctl::primeFdToHandle) {
                auto *primeToHandleParams = static_cast<PrimeHandle *>(arg);
                primeToHandleParams->handle = primeFdHandle;

                // PrimeFdHandle should not be lower than closeHandle
                // GemClose shouldn't be executed concurrently with primtFdToHandle
                EXPECT_EQ(closeHandle.load(), primeFdHandle.load());
            }

            else if (request == DrmIoctl::gemClose) {
                closeHandle++;
                std::this_thread::yield();

                primeFdHandle.store(closeHandle.load());
            }

            return 0;
        }
    };

    MockExecutionEnvironment executionEnvironment(defaultHwInfo.get());
    executionEnvironment.rootDeviceEnvironments[0]->osInterface = std::make_unique<OSInterface>();
    auto mock = new MockDrm(0, *executionEnvironment.rootDeviceEnvironments[0]);
    mock->setupIoctlHelper(defaultHwInfo->platform.eProductFamily);
    executionEnvironment.rootDeviceEnvironments[0]->osInterface->setDriverModel(std::unique_ptr<DriverModel>(mock));
    executionEnvironment.rootDeviceEnvironments[0]->memoryOperationsInterface = DrmMemoryOperationsHandler::create(*mock, 0u, false);

    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(executionEnvironment);

    TestedDrmMemoryManager::OsHandleData osHandleData{3u};
    constexpr size_t maxThreads = 10;

    GraphicsAllocation *createdAllocations[maxThreads];
    std::thread threads[maxThreads];
    std::atomic<size_t> index(0);

    auto createFunction = [&]() {
        size_t indexFree = index++;
        AllocationProperties properties(0, false, MemoryConstants::pageSize, AllocationType::sharedBuffer, false, {});
        createdAllocations[indexFree] = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, true, nullptr);
        EXPECT_NE(nullptr, createdAllocations[indexFree]);

        std::this_thread::yield();

        memoryManager->freeGraphicsMemory(createdAllocations[indexFree]);
    };

    for (size_t i = 0; i < maxThreads; i++) {
        threads[i] = std::thread(createFunction);
    }

    for (size_t i = 0; i < maxThreads; i++) {
        threads[i].join();
    }
}

TEST_F(DrmMemoryManagerMtTest, givenLocalMemoryReservationsFromMultipleThreadsWhenOnlySomeFitThenExactlyThoseSucceed) {
    MockExecutionEnvironment executionEnvironment(defaultHwInfo.get());
    executionEnvironment.rootDeviceEnvironments[0]->osInterface = std::make_unique<OSInterface>();
    auto drm = new DrmMock(*executionEnvironment.rootDeviceEnvironments[0]);
    executionEnvironment.rootDeviceEnvironments[0]->osInterface->setDriverModel(std::unique_ptr<DriverModel>(drm));
    executionEnvironment.rootDeviceEnvironments[0]->memoryOperationsInterface = DrmMemoryOperationsHandler::create(*drm, 0u, false);

    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(executionEnvironment);

    constexpr size_t maxThreads = 10;
    constexpr size_t fittingReservations = 4;
    constexpr size_t allocationSize = MemoryConstants::pageSize64k;
    memoryManager->cachedMaxLocalMemory[0] = fittingReservations * allocationSize;

    std::vector<std::unique_ptr<DrmAllocation>> allocations;
    for (size_t i = 0; i < maxThreads; i++) {
        allocations.push_back(std::make_unique<DrmAllocation>(0u, 1u, AllocationType::buffer, nullptr, nullptr, 0u, allocationSize, MemoryPool::localMemory));
    }

    std::atomic<size_t> successfulReservations{0};
    std::vector<std::thread> threads;
    for (size_t i = 0; i < maxThreads; i++) {
        threads.emplace_back([&, i]() {
            if (memoryManager->reserveLocalMemory(*allocations[i])) {
                successfulReservations++;
            }
        });
    }
    for (auto &thread : threads) {
        thread.join();
    }

    EXPECT_EQ(fittingReservations, successfulReservations.load());
    EXPECT_EQ(fittingReservations * allocationSize, memoryManager->getUsedLocalMemorySize(0));

    for (auto &allocation : allocations) {
        memoryManager->releaseLocalMemoryReservation(*allocation);
    }
    EXPECT_EQ(0u, memoryManager->getUsedLocalMemorySize(0));
}

using DrmMemoryManagerUsmHostPtrFragmentsMtTest = Test<DrmMemoryManagerUsmHostPtrFragmentsFixture>;

HWTEST_TEMPLATED_F(DrmMemoryManagerUsmHostPtrFragmentsMtTest, givenStoredFragmentOfTemporaryAllocationWhenAllocatingBiggerOverlappingUsmHostAllocationThenHostPtrManagerIsUnlockedAfterWaitingAndImportRangeIsReserved) {
    mock->ioctlExpected.gemUserptr = 4;
    mock->ioctlExpected.gemWait = 5;
    mock->ioctlExpected.gemClose = 4;

    AllocationData allocationData;
    allocationData.size = MemoryConstants::pageSize;
    allocationData.rootDeviceIndex = rootDeviceIndex;
    allocationData.hostPtr = ptrOffset(hostPtrBase, MemoryConstants::pageSize);
    auto storedAlloc = memoryManager->allocateGraphicsMemoryWithHostPtr(allocationData);
    ASSERT_NE(nullptr, storedAlloc);
    ASSERT_EQ(1u, storedAlloc->getFragmentCount());

    auto &csr = *static_cast<TestedDrmCommandStreamReceiver<FamilyType> *>(device->getDefaultEngine().commandStreamReceiver);
    auto storage = new MockInternalAllocationStorage(csr);
    csr.internalAllocationStorage.reset(storage);
    const TaskCountType taskCountReady = 2;
    *csr.getTagAddress() = taskCountReady - 1;
    storage->storeAllocationWithTaskCount(std::unique_ptr<GraphicsAllocation>(storedAlloc), AllocationUsage::TEMPORARY_ALLOCATION, taskCountReady);
    csr.waitForCompletionWithTimeoutCallBase = false;
    const auto waitCallsBefore = csr.waitForCompletionWithTimeoutCalled;

    allocationData.size = 4 * MemoryConstants::pageSize - 0x80;
    allocationData.flags.isUSMHostAllocation = true;
    allocationData.hostPtr = ptrOffset(hostPtrBase, 0x40);
    const auto importKey = std::make_pair(rootDeviceIndex, reinterpret_cast<uintptr_t>(allocationData.hostPtr));
    auto &allocationsMutex = static_cast<MockHostPtrManager *>(memoryManager->getHostPtrManager())->allocationsMutex;

    bool cleaningAfterWaitHandled = false;
    bool hostPtrManagerLockedAfterWait = true;
    bool importRangeReservedAfterWait = false;
    GraphicsAllocation *overlappingAllocAfterWait = nullptr;
    storage->onCleanAllocationList = [&](TaskCountType waitTaskCount) {
        if (cleaningAfterWaitHandled || csr.waitForCompletionWithTimeoutCalled == waitCallsBefore) {
            return waitTaskCount;
        }
        cleaningAfterWaitHandled = true;
        std::thread probeThread([&] {
            std::unique_lock<std::recursive_mutex> probeLock(allocationsMutex, std::try_to_lock);
            hostPtrManagerLockedAfterWait = !probeLock.owns_lock();
        });
        probeThread.join();
        auto importRange = memoryManager->fragmentBackedImportRanges.find(importKey);
        importRangeReservedAfterWait = importRange != memoryManager->fragmentBackedImportRanges.end() && importRange->second.second == nullptr;
        overlappingAllocAfterWait = memoryManager->allocateGraphicsMemory(allocationData);
        *csr.getTagAddress() = taskCountReady;
        return taskCountReady;
    };

    auto usmHostAlloc = memoryManager->allocateGraphicsMemory(allocationData);
    storage->onCleanAllocationList = nullptr;
    ASSERT_NE(nullptr, usmHostAlloc);
    EXPECT_TRUE(cleaningAfterWaitHandled);
    EXPECT_FALSE(hostPtrManagerLockedAfterWait);
    EXPECT_TRUE(importRangeReservedAfterWait);
    EXPECT_EQ(nullptr, overlappingAllocAfterWait);
    EXPECT_EQ(waitCallsBefore + 1, csr.waitForCompletionWithTimeoutCalled);
    EXPECT_EQ(3u, usmHostAlloc->getFragmentCount());
    auto importRange = memoryManager->fragmentBackedImportRanges.find(importKey);
    ASSERT_NE(memoryManager->fragmentBackedImportRanges.end(), importRange);
    EXPECT_EQ(usmHostAlloc, importRange->second.second);

    memoryManager->freeGraphicsMemoryImpl(usmHostAlloc);
    EXPECT_TRUE(memoryManager->fragmentBackedImportRanges.empty());
}
