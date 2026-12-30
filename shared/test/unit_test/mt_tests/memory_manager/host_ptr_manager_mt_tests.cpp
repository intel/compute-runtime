/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/memory_manager/allocation_properties.h"
#include "shared/source/memory_manager/host_ptr_manager.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/helpers/default_hw_info.h"
#include "shared/test/common/helpers/engine_descriptor_helper.h"
#include "shared/test/common/libult/ult_command_stream_receiver.h"
#include "shared/test/common/mocks/mock_allocation_properties.h"
#include "shared/test/common/mocks/mock_execution_environment.h"
#include "shared/test/common/mocks/mock_host_ptr_manager.h"
#include "shared/test/common/mocks/mock_internal_allocation_storage.h"
#include "shared/test/common/mocks/mock_memory_manager.h"
#include "shared/test/common/test_macros/hw_test.h"

#include "gtest/gtest.h"

#include <array>
#include <atomic>
#include <mutex>
#include <thread>
#include <vector>

using namespace NEO;

namespace {
class HostPtrManagerLockProbingMemoryManager : public MockMemoryManager {
  public:
    using MockMemoryManager::MockMemoryManager;

    void cleanOsHandles(OsHandleStorage &handleStorage, uint32_t rootDeviceIndex) override {
        auto &allocationsMutex = static_cast<MockHostPtrManager *>(hostPtrManager.get())->allocationsMutex;
        std::thread probeThread([this, &allocationsMutex] {
            std::unique_lock<std::recursive_mutex> probeLock(allocationsMutex, std::try_to_lock);
            hostPtrManagerLockedDuringCleanup = !probeLock.owns_lock();
        });
        probeThread.join();
        MockMemoryManager::cleanOsHandles(handleStorage, rootDeviceIndex);
    }

    bool hostPtrManagerLockedDuringCleanup = false;
};
} // namespace

TEST(HostPtrManagerMtTest, givenUsmHostPtrFragmentsEnabledAndAllocationBackedByFragmentsWhenItIsFreedThenFragmentsAreCleanedWhileHostPtrManagerIsLocked) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableUsmHostPtrFragments.set(1);
    MockExecutionEnvironment executionEnvironment(defaultHwInfo.get());
    HostPtrManagerLockProbingMemoryManager memoryManager(executionEnvironment);
    void *cpuPtr = reinterpret_cast<void *>(0x100040);

    auto allocation = memoryManager.allocateGraphicsMemoryWithProperties(MockAllocationProperties{0u, false, MemoryConstants::pageSize, DeviceBitfield(1)}, cpuPtr);
    ASSERT_NE(nullptr, allocation);
    ASSERT_NE(0u, allocation->getFragmentCount());

    memoryManager.freeGraphicsMemory(allocation);
    EXPECT_TRUE(memoryManager.hostPtrManagerLockedDuringCleanup);
}

using HostPtrManagerHwMtTest = ::testing::Test;

HWTEST_F(HostPtrManagerHwMtTest, givenStoredFragmentOfTemporaryAllocationWhenPreparingOsStorageForBiggerOverlappingRangeThenHostPtrManagerIsUnlockedWhileWaitingForCompletion) {
    MockExecutionEnvironment executionEnvironment(defaultHwInfo.get());
    auto memoryManager = new MockMemoryManager(executionEnvironment);
    executionEnvironment.memoryManager.reset(memoryManager);
    UltCommandStreamReceiver<FamilyType> csr(executionEnvironment, 0u, DeviceBitfield(1));
    TagAddressType gpuTag = 1;
    csr.tagAddress = &gpuTag;
    csr.callBaseWaitForCompletionWithTimeout = false;
    auto osContext = memoryManager->createAndRegisterOsContext(&csr, EngineDescriptorHelper::getDefaultDescriptor());
    csr.setupContext(*osContext);

    void *storedPtr = reinterpret_cast<void *>(0x101000);
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{0u, false, MemoryConstants::pageSize, DeviceBitfield(1)}, storedPtr);
    ASSERT_NE(nullptr, allocation);

    const TaskCountType taskCountReady = 2;
    auto storage = new MockInternalAllocationStorage(csr);
    csr.internalAllocationStorage.reset(storage);
    storage->storeAllocationWithTaskCount(std::unique_ptr<GraphicsAllocation>(allocation), TEMPORARY_ALLOCATION, taskCountReady);
    storage->updateCompletionAfterCleaningList(taskCountReady);
    csr.latestSentTaskCount = taskCountReady - 1;

    AllocationData allocationData;
    allocationData.hostPtr = reinterpret_cast<void *>(0x100000);
    allocationData.size = 4 * MemoryConstants::pageSize;
    auto hostPtrManager = static_cast<MockHostPtrManager *>(memoryManager->getHostPtrManager());
    bool hostPtrManagerLockedDuringWait = true;
    csr.onWaitForCompletionWithTimeout = [&] {
        std::thread probeThread([&] {
            std::unique_lock<std::recursive_mutex> probeLock(hostPtrManager->allocationsMutex, std::try_to_lock);
            hostPtrManagerLockedDuringWait = !probeLock.owns_lock();
        });
        probeThread.join();
    };
    auto osStorage = hostPtrManager->prepareOsStorageForAllocation(*memoryManager, allocationData);
    EXPECT_EQ(1u, csr.waitForCompletionWithTimeoutTaskCountCalled);
    EXPECT_FALSE(hostPtrManagerLockedDuringWait);
    EXPECT_EQ(1u, osStorage.fragmentCount);

    hostPtrManager->releaseHandleStorage(0u, osStorage);
    memoryManager->cleanOsHandles(osStorage, 0u);
    EXPECT_EQ(0u, hostPtrManager->getFragmentCount());
}

HWTEST_F(HostPtrManagerHwMtTest, givenStoredFragmentOfTemporaryAllocationWhenMultipleThreadsPrepareOsStorageForBiggerOverlappingRangeThenAllWaitAtOnceAndShareOneFragment) {
    constexpr uint32_t threadCount = 4u;
    constexpr uint32_t roundCount = 8u;
    constexpr TaskCountType taskCountReady = 2;

    MockExecutionEnvironment executionEnvironment(defaultHwInfo.get());
    auto memoryManager = new MockMemoryManager(executionEnvironment);
    executionEnvironment.memoryManager.reset(memoryManager);
    UltCommandStreamReceiver<FamilyType> csr(executionEnvironment, 0u, DeviceBitfield(1));
    TagAddressType gpuTag = taskCountReady - 1;
    csr.tagAddress = &gpuTag;
    csr.callBaseWaitForCompletionWithTimeout = false;
    csr.latestSentTaskCount = taskCountReady - 1;
    auto osContext = memoryManager->createAndRegisterOsContext(&csr, EngineDescriptorHelper::getDefaultDescriptor());
    csr.setupContext(*osContext);

    std::atomic<uint32_t> threadsInWait{0u};
    std::atomic<bool> taskCompleted{false};
    csr.onWaitForCompletionWithTimeout = [&] {
        if (++threadsInWait == threadCount) {
            gpuTag = taskCountReady;
            taskCompleted = true;
        }
        while (!taskCompleted) {
            std::this_thread::yield();
        }
    };

    void *storedPtr = reinterpret_cast<void *>(0x101000);
    AllocationData allocationData;
    allocationData.hostPtr = reinterpret_cast<void *>(0x100000);
    allocationData.size = 4 * MemoryConstants::pageSize;
    auto hostPtrManager = static_cast<MockHostPtrManager *>(memoryManager->getHostPtrManager());

    for (auto round = 0u; round < roundCount; round++) {
        gpuTag = taskCountReady - 1;
        threadsInWait = 0u;
        taskCompleted = false;
        auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{0u, false, MemoryConstants::pageSize, DeviceBitfield(1)}, storedPtr);
        ASSERT_NE(nullptr, allocation);
        csr.getInternalAllocationStorage()->storeAllocationWithTaskCount(std::unique_ptr<GraphicsAllocation>(allocation), TEMPORARY_ALLOCATION, taskCountReady);

        std::array<OsHandleStorage, threadCount> osStorages;
        std::vector<std::thread> threads;
        for (auto threadId = 0u; threadId < threadCount; threadId++) {
            threads.emplace_back([&, threadId] {
                osStorages[threadId] = hostPtrManager->prepareOsStorageForAllocation(*memoryManager, allocationData);
            });
        }
        for (auto &thread : threads) {
            thread.join();
        }

        EXPECT_EQ(threadCount, threadsInWait.load());
        EXPECT_EQ(1u, hostPtrManager->getFragmentCount());
        auto fragment = hostPtrManager->getFragment({allocationData.hostPtr, 0u});
        ASSERT_NE(nullptr, fragment);
        EXPECT_EQ(static_cast<int>(threadCount), fragment->refCount);
        const auto sharedHandle = fragment->osInternalStorage;

        for (auto &osStorage : osStorages) {
            EXPECT_EQ(1u, osStorage.fragmentCount);
            EXPECT_EQ(sharedHandle, osStorage.fragmentStorageData[0].osHandleStorage);
            hostPtrManager->releaseHandleStorage(0u, osStorage);
            memoryManager->cleanOsHandles(osStorage, 0u);
        }
        EXPECT_EQ(0u, hostPtrManager->getFragmentCount());
    }
}
