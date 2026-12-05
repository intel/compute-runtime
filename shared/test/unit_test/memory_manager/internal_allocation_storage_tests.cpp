/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/device/sub_device.h"
#include "shared/source/memory_manager/internal_allocation_storage.h"
#include "shared/source/os_interface/os_context.h"
#include "shared/test/common/fixtures/memory_allocator_fixture.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/libult/ult_command_stream_receiver.h"
#include "shared/test/common/mocks/mock_allocation_properties.h"
#include "shared/test/common/mocks/mock_allocations_list.h"
#include "shared/test/common/mocks/mock_command_stream_receiver.h"
#include "shared/test/common/mocks/mock_graphics_allocation.h"
#include "shared/test/common/mocks/ult_device_factory.h"
#include "shared/test/common/test_macros/hw_test.h"

struct InternalAllocationStorageTest : public MemoryAllocatorFixture,
                                       public ::testing::Test {
    void SetUp() override {
        MemoryAllocatorFixture::setUp();
        storage = csr->getInternalAllocationStorage();
    }

    void TearDown() override {
        MemoryAllocatorFixture::tearDown();
    }
    InternalAllocationStorage *storage;
};

TEST_F(InternalAllocationStorageTest, givenDebugFlagThatDisablesAllocationReuseWhenStoreReusableAllocationIsCalledThenAllocationIsReleased) {
    DebugManagerStateRestore stateRestorer;
    debugManager.flags.DisableResourceRecycling.set(true);

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr->getRootDeviceIndex(), MemoryConstants::pageSize});

    storage->storeAllocation(std::unique_ptr<GraphicsAllocation>(allocation), REUSABLE_ALLOCATION);
    EXPECT_NE(allocation, MockAllocationsList::whiteboxCast(csr->getAllocationsForReuse()).peekFront());
    EXPECT_TRUE(csr->getAllocationsForReuse().peekIsEmpty());
}

TEST_F(InternalAllocationStorageTest, givenRequiredSizeWhenDetachingThenOnlyTheFirstMatchingAllocationIsRemoved) {
    auto first = std::make_unique<MockGraphicsAllocation>(nullptr, MemoryConstants::pageSize);
    auto second = std::make_unique<MockGraphicsAllocation>(nullptr, MemoryConstants::pageSize64k);
    auto third = std::make_unique<MockGraphicsAllocation>(nullptr, MemoryConstants::pageSize64k);
    auto firstPtr = first.get();
    auto secondPtr = second.get();
    auto thirdPtr = third.get();
    const auto allocationType = first->getAllocationType();
    MockAllocationsList allocations;
    allocations.pushTailOne(*first.release());
    allocations.pushTailOne(*second.release());
    allocations.pushTailOne(*third.release());

    auto detached = allocations.detachAllocation(MemoryConstants::pageSize64k, nullptr, nullptr, allocationType);
    ASSERT_EQ(secondPtr, detached.get());
    EXPECT_EQ(firstPtr, allocations.peekFront());
    EXPECT_EQ(thirdPtr, allocations.peekBack());
    EXPECT_EQ(2u, allocations.peekSize());
    EXPECT_EQ(firstPtr, allocations.peekAt(0));
    EXPECT_EQ(thirdPtr, allocations.peekAt(1));
    EXPECT_FALSE(allocations.peekContains(*detached));

    EXPECT_EQ(nullptr, allocations.detachAllocation(MemoryConstants::pageSize64k + 1, nullptr, nullptr, allocationType));
    EXPECT_EQ(firstPtr, allocations.peekFront());
    EXPECT_EQ(thirdPtr, allocations.peekBack());
    EXPECT_EQ(firstPtr, allocations.detachAllocation(0, nullptr, nullptr, allocationType).get());
    EXPECT_EQ(thirdPtr, allocations.detachAllocation(0, nullptr, nullptr, allocationType).get());
    EXPECT_TRUE(allocations.peekIsEmpty());
    EXPECT_EQ(nullptr, allocations.detachAllocation(0, nullptr, nullptr, allocationType));
}

TEST_F(InternalAllocationStorageTest, givenAllocationsListWhenCheckingIfThereIsNothingToCleanThenListContentAndCleanupInProgressAreConsidered) {
    MockAllocationsList allocations;
    EXPECT_TRUE(allocations.peekHasNothingToClean());

    allocations.cleanupsInProgress = 1;
    EXPECT_FALSE(allocations.peekHasNothingToClean());
    allocations.cleanupsInProgress = 0;

    allocations.pushTailOne(*new MockGraphicsAllocation(nullptr, MemoryConstants::pageSize));
    EXPECT_FALSE(allocations.peekHasNothingToClean());

    allocations.freeOrKeepAllocations([](GraphicsAllocation &) { return true; }, [](GraphicsAllocation *allocation) { delete allocation; });
    EXPECT_EQ(0u, allocations.cleanupsInProgress);
    EXPECT_TRUE(allocations.peekHasNothingToClean());
}

TEST_F(InternalAllocationStorageTest, givenEmptyAllocationsListWhenSplicingItIntoAnotherListThenTargetListIsNotChanged) {
    MockAllocationsList source;
    MockAllocationsList target;
    auto allocation = new MockGraphicsAllocation(nullptr, MemoryConstants::pageSize);
    target.pushTailOne(*allocation);

    target.spliceFrom(source);
    EXPECT_EQ(1u, target.peekSize());
    EXPECT_EQ(allocation, target.peekFront());
}

TEST_F(InternalAllocationStorageTest, whenCleanAllocationListThenRemoveOnlyCompletedAllocations) {

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr->getRootDeviceIndex(), MemoryConstants::pageSize});
    auto allocation2 = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr->getRootDeviceIndex(), MemoryConstants::pageSize});
    auto allocation3 = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr->getRootDeviceIndex(), MemoryConstants::pageSize});

    allocation->updateTaskCount(10, csr->getOsContext().getContextId());
    allocation2->updateTaskCount(5, csr->getOsContext().getContextId());
    allocation3->updateTaskCount(15, csr->getOsContext().getContextId());

    storage->storeAllocation(std::unique_ptr<GraphicsAllocation>(allocation), TEMPORARY_ALLOCATION);
    storage->storeAllocation(std::unique_ptr<GraphicsAllocation>(allocation2), TEMPORARY_ALLOCATION);
    storage->storeAllocation(std::unique_ptr<GraphicsAllocation>(allocation3), TEMPORARY_ALLOCATION);

    // head point to alloc 2, tail points to alloc3
    EXPECT_TRUE(MockAllocationsList::whiteboxCast(csr->getTemporaryAllocations()).peekContains(*allocation));
    EXPECT_TRUE(MockAllocationsList::whiteboxCast(csr->getTemporaryAllocations()).peekContains(*allocation2));
    EXPECT_TRUE(MockAllocationsList::whiteboxCast(csr->getTemporaryAllocations()).peekContains(*allocation3));
    ASSERT_EQ(3u, MockAllocationsList::whiteboxCast(csr->getTemporaryAllocations()).peekSize());
    EXPECT_EQ(allocation, MockAllocationsList::whiteboxCast(csr->getTemporaryAllocations()).peekAt(0));
    EXPECT_EQ(allocation2, MockAllocationsList::whiteboxCast(csr->getTemporaryAllocations()).peekAt(1));
    EXPECT_EQ(allocation3, MockAllocationsList::whiteboxCast(csr->getTemporaryAllocations()).peekAt(2));

    // now remove element form the middle
    storage->cleanAllocationList(6, TEMPORARY_ALLOCATION);
    EXPECT_TRUE(MockAllocationsList::whiteboxCast(csr->getTemporaryAllocations()).peekContains(*allocation));
    EXPECT_FALSE(MockAllocationsList::whiteboxCast(csr->getTemporaryAllocations()).peekContains(*allocation2));
    EXPECT_TRUE(MockAllocationsList::whiteboxCast(csr->getTemporaryAllocations()).peekContains(*allocation3));
    ASSERT_EQ(2u, MockAllocationsList::whiteboxCast(csr->getTemporaryAllocations()).peekSize());
    EXPECT_EQ(allocation, MockAllocationsList::whiteboxCast(csr->getTemporaryAllocations()).peekAt(0));
    EXPECT_EQ(allocation3, MockAllocationsList::whiteboxCast(csr->getTemporaryAllocations()).peekAt(1));

    // now remove head
    storage->cleanAllocationList(11, TEMPORARY_ALLOCATION);
    EXPECT_FALSE(MockAllocationsList::whiteboxCast(csr->getTemporaryAllocations()).peekContains(*allocation));
    EXPECT_FALSE(MockAllocationsList::whiteboxCast(csr->getTemporaryAllocations()).peekContains(*allocation2));
    EXPECT_TRUE(MockAllocationsList::whiteboxCast(csr->getTemporaryAllocations()).peekContains(*allocation3));

    // now remove tail
    storage->cleanAllocationList(16, TEMPORARY_ALLOCATION);
    EXPECT_TRUE(csr->getTemporaryAllocations().peekIsEmpty());
}

TEST_F(InternalAllocationStorageTest, whenAllocationIsStoredAsReusableButIsStillUsedThenCannotBeObtained) {
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(AllocationProperties{0, MemoryConstants::pageSize, AllocationType::buffer, mockDeviceBitfield});

    storage->storeAllocationWithTaskCount(std::unique_ptr<GraphicsAllocation>(allocation), REUSABLE_ALLOCATION, 2u);

    auto *hwTag = csr->getTagAddress();

    *hwTag = 1u;
    auto newAllocation = storage->obtainReusableAllocation(1, AllocationType::buffer);
    EXPECT_EQ(nullptr, newAllocation);
    storage->cleanAllocationList(2u, REUSABLE_ALLOCATION);
}

TEST_F(InternalAllocationStorageTest, whenGetDeferredAllocationsThenReturnDeferredAllocationsListFromInternalStorage) {
    EXPECT_EQ(&csr->getDeferredAllocations(), &csr->getInternalAllocationStorage()->getDeferredAllocations());
}

TEST_F(InternalAllocationStorageTest, whenAllocationIsStoredAsTemporaryAndIsStillUsedThenCanBeObtained) {
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(AllocationProperties{0, MemoryConstants::pageSize, AllocationType::buffer, mockDeviceBitfield});

    storage->storeAllocationWithTaskCount(std::unique_ptr<GraphicsAllocation>(allocation), TEMPORARY_ALLOCATION, 2u);

    auto *hwTag = csr->getTagAddress();

    *hwTag = 1u;
    auto newAllocation = storage->obtainTemporaryAllocationWithPtr(1, allocation->getUnderlyingBuffer(), AllocationType::buffer);
    EXPECT_EQ(allocation, newAllocation.get());
    EXPECT_TRUE(csr->getTemporaryAllocations().peekIsEmpty());
    memoryManager->freeGraphicsMemory(newAllocation.release());
}

TEST_F(InternalAllocationStorageTest, givenTemporaryAllocationWhenAllocationIsObtainedThenItsTaskCountIsSetToNotReady) {
    const uint32_t initialTaskCount = 37u;
    const uint32_t contextId = csr->getOsContext().getContextId();

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(AllocationProperties{0, MemoryConstants::pageSize, AllocationType::buffer, mockDeviceBitfield});
    storage->storeAllocationWithTaskCount(std::unique_ptr<GraphicsAllocation>(allocation), TEMPORARY_ALLOCATION, initialTaskCount);
    ASSERT_EQ(initialTaskCount, allocation->getTaskCount(contextId));

    auto newAllocation = storage->obtainTemporaryAllocationWithPtr(1, allocation->getUnderlyingBuffer(), AllocationType::buffer);
    EXPECT_EQ(allocation, newAllocation.get());
    EXPECT_EQ(CompletionStamp::notReady, allocation->getTaskCount(contextId));
    memoryManager->freeGraphicsMemory(newAllocation.release());
}

TEST_F(InternalAllocationStorageTest, whenObtainAllocationFromEmptyReuseListThenReturnNullptr) {
    auto allocation2 = storage->obtainReusableAllocation(1, AllocationType::buffer);
    EXPECT_EQ(nullptr, allocation2);
}

TEST_F(InternalAllocationStorageTest, whenCompletedAllocationIsStoredAsReusableAndThenCanBeObtained) {
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(AllocationProperties{0, MemoryConstants::pageSize, AllocationType::buffer, mockDeviceBitfield});
    EXPECT_NE(nullptr, allocation);

    storage->storeAllocationWithTaskCount(std::unique_ptr<GraphicsAllocation>(allocation), REUSABLE_ALLOCATION, 2u);
    EXPECT_FALSE(csr->getAllocationsForReuse().peekIsEmpty());

    auto *hwTag = csr->getTagAddress();

    *hwTag = 2u;
    auto reusedAllocation = storage->obtainReusableAllocation(1, AllocationType::buffer).release();

    EXPECT_EQ(allocation, reusedAllocation);
    EXPECT_TRUE(csr->getAllocationsForReuse().peekIsEmpty());
    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_F(InternalAllocationStorageTest, whenNotUsedAllocationIsStoredAsReusableAndThenCanBeObtained) {

    auto ultCsr = reinterpret_cast<UltCommandStreamReceiver<FamilyType> *>(csr);
    if (ultCsr->heaplessPrologProgrammed) {
        ultCsr->taskCount.store(0);
    }

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(AllocationProperties{0, MemoryConstants::pageSize, AllocationType::buffer, mockDeviceBitfield});
    EXPECT_NE(nullptr, allocation);
    EXPECT_FALSE(allocation->isUsed());
    EXPECT_EQ(0u, csr->peekTaskCount());
    *csr->getTagAddress() = 0; // initial hw tag for dll

    storage->storeAllocation(std::unique_ptr<GraphicsAllocation>(allocation), REUSABLE_ALLOCATION);
    EXPECT_EQ(0u, allocation->getTaskCount(csr->getOsContext().getContextId()));
    EXPECT_FALSE(csr->getAllocationsForReuse().peekIsEmpty());

    auto reusedAllocation = storage->obtainReusableAllocation(1, AllocationType::buffer).release();

    EXPECT_EQ(allocation, reusedAllocation);
    EXPECT_TRUE(csr->getAllocationsForReuse().peekIsEmpty());
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(InternalAllocationStorageTest, whenObtainAllocationFromMidlleOfReusableListThenItIsDetachedFromLinkedList) {
    auto &reusableAllocations = MockAllocationsList::whiteboxCast(csr->getAllocationsForReuse());
    EXPECT_TRUE(reusableAllocations.peekIsEmpty());

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(AllocationProperties{0, 1, AllocationType::buffer, mockDeviceBitfield});
    auto allocation2 = memoryManager->allocateGraphicsMemoryWithProperties(AllocationProperties{0, 10000, AllocationType::buffer, mockDeviceBitfield});
    auto allocation3 = memoryManager->allocateGraphicsMemoryWithProperties(AllocationProperties{0, 1, AllocationType::buffer, mockDeviceBitfield});

    EXPECT_TRUE(reusableAllocations.peekIsEmpty());

    storage->storeAllocation(std::unique_ptr<GraphicsAllocation>(allocation), REUSABLE_ALLOCATION);

    EXPECT_TRUE(reusableAllocations.peekContains(*allocation));
    EXPECT_FALSE(reusableAllocations.peekContains(*allocation2));
    EXPECT_FALSE(reusableAllocations.peekContains(*allocation3));

    storage->storeAllocation(std::unique_ptr<GraphicsAllocation>(allocation2), REUSABLE_ALLOCATION);

    EXPECT_TRUE(reusableAllocations.peekContains(*allocation));
    EXPECT_TRUE(reusableAllocations.peekContains(*allocation2));
    EXPECT_FALSE(reusableAllocations.peekContains(*allocation3));
    ASSERT_EQ(2u, reusableAllocations.peekSize());
    EXPECT_EQ(allocation, reusableAllocations.peekAt(0));
    EXPECT_EQ(allocation2, reusableAllocations.peekBack());

    storage->storeAllocation(std::unique_ptr<GraphicsAllocation>(allocation3), REUSABLE_ALLOCATION);

    EXPECT_TRUE(reusableAllocations.peekContains(*allocation));
    EXPECT_TRUE(reusableAllocations.peekContains(*allocation2));
    EXPECT_TRUE(reusableAllocations.peekContains(*allocation3));
    ASSERT_EQ(3u, reusableAllocations.peekSize());
    EXPECT_EQ(allocation, reusableAllocations.peekAt(0));
    EXPECT_EQ(allocation2, reusableAllocations.peekAt(1));
    EXPECT_EQ(allocation3, reusableAllocations.peekAt(2));

    auto reusableAllocation = storage->obtainReusableAllocation(10000, AllocationType::buffer).release();
    EXPECT_EQ(reusableAllocation, allocation2);
    ASSERT_EQ(2u, reusableAllocations.peekSize());
    EXPECT_EQ(allocation, reusableAllocations.peekAt(0));
    EXPECT_EQ(allocation3, reusableAllocations.peekAt(1));

    EXPECT_FALSE(reusableAllocations.peekContains(*reusableAllocation));
    EXPECT_TRUE(reusableAllocations.peekContains(*allocation));
    EXPECT_FALSE(reusableAllocations.peekContains(*allocation2));
    EXPECT_TRUE(reusableAllocations.peekContains(*allocation3));

    memoryManager->freeGraphicsMemory(allocation2);
    allocation->updateTaskCount(0u, csr->getOsContext().getContextId());
    allocation3->updateTaskCount(0u, csr->getOsContext().getContextId());
}

TEST_F(InternalAllocationStorageTest, givenAllocationWhenItIsPutOnReusableListWhenOtherAllocationTypeIsRequestedThenNullIsReturned) {
    EXPECT_TRUE(csr->getAllocationsForReuse().peekIsEmpty());

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(AllocationProperties{0, MemoryConstants::pageSize, AllocationType::buffer, mockDeviceBitfield});
    storage->storeAllocation(std::unique_ptr<GraphicsAllocation>(allocation), REUSABLE_ALLOCATION);

    EXPECT_FALSE(csr->getAllocationsForReuse().peekIsEmpty());

    auto internalAllocation = storage->obtainReusableAllocation(1, AllocationType::internalHeap);
    EXPECT_EQ(nullptr, internalAllocation);
}

HWTEST_F(InternalAllocationStorageTest, givenMultipleActivePartitionsWhenDetachingReusableAllocationThenCheckTaskCountFinishedOnAllTiles) {
    std::unique_ptr<UltDeviceFactory> deviceFactory(new UltDeviceFactory(1, 2));

    auto memoryManager = deviceFactory->rootDevices[0]->getMemoryManager();

    auto ultCsr = reinterpret_cast<UltCommandStreamReceiver<FamilyType> *>(deviceFactory->rootDevices[0]->getDefaultEngine().commandStreamReceiver);
    ultCsr->setActivePartitions(2);
    ultCsr->immWritePostSyncWriteOffset = 32;

    auto storage = ultCsr->getInternalAllocationStorage();

    auto tagAddress = ultCsr->getTagAddress();
    *tagAddress = 0xFF;
    tagAddress = ptrOffset(tagAddress, 32);
    *tagAddress = 0x0;

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr->getRootDeviceIndex(), MemoryConstants::pageSize});

    storage->storeAllocation(std::unique_ptr<GraphicsAllocation>(allocation), REUSABLE_ALLOCATION);
    EXPECT_EQ(allocation, MockAllocationsList::whiteboxCast(ultCsr->getAllocationsForReuse()).peekFront());
    EXPECT_FALSE(ultCsr->getAllocationsForReuse().peekIsEmpty());
    allocation->updateTaskCount(1u, ultCsr->getOsContext().getContextId());

    std::unique_ptr<GraphicsAllocation> allocationReusable = ultCsr->getAllocationsForReuse().detachAllocation(0, nullptr, ultCsr, AllocationType::internalHostMemory);
    EXPECT_EQ(nullptr, allocationReusable.get());

    *tagAddress = 0x1;
    allocationReusable = ultCsr->getAllocationsForReuse().detachAllocation(0, nullptr, ultCsr, AllocationType::internalHostMemory);
    EXPECT_EQ(allocation, allocationReusable.get());

    memoryManager->freeGraphicsMemory(allocationReusable.release());
}

HWTEST_F(InternalAllocationStorageTest, givenSingleTempAllocationsListWhenStoringFromDifferentRootDeviceThenSelectCorrectly) {
    std::unique_ptr<UltDeviceFactory> deviceFactory(new UltDeviceFactory(2, 1));

    auto memoryManager = deviceFactory->rootDevices[0]->getMemoryManager();

    auto rootCsr0 = reinterpret_cast<UltCommandStreamReceiver<FamilyType> *>(deviceFactory->rootDevices[0]->getDefaultEngine().commandStreamReceiver);
    auto rootCsr1 = reinterpret_cast<UltCommandStreamReceiver<FamilyType> *>(deviceFactory->rootDevices[1]->getDefaultEngine().commandStreamReceiver);

    auto allocation0 = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{rootCsr0->getRootDeviceIndex(), MemoryConstants::pageSize});
    auto allocation1 = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{rootCsr1->getRootDeviceIndex(), MemoryConstants::pageSize});

    memoryManager->storeTemporaryAllocation(std::unique_ptr<GraphicsAllocation>(allocation0), rootCsr0->getOsContext().getContextId(), 0);
    memoryManager->storeTemporaryAllocation(std::unique_ptr<GraphicsAllocation>(allocation1), rootCsr1->getOsContext().getContextId(), 0);

    std::unique_ptr<GraphicsAllocation> allocationReusable = memoryManager->obtainTemporaryAllocationWithPtr(rootCsr1, MemoryConstants::pageSize, allocation0->getUnderlyingBuffer(), allocation0->getAllocationType());
    EXPECT_EQ(nullptr, allocationReusable.get());

    allocationReusable = memoryManager->obtainTemporaryAllocationWithPtr(rootCsr0, MemoryConstants::pageSize, allocation0->getUnderlyingBuffer(), allocation0->getAllocationType());
    EXPECT_NE(nullptr, allocationReusable.get());

    memoryManager->freeGraphicsMemory(allocationReusable.release());

    allocationReusable = memoryManager->obtainTemporaryAllocationWithPtr(rootCsr0, MemoryConstants::pageSize, allocation1->getUnderlyingBuffer(), allocation1->getAllocationType());
    EXPECT_EQ(nullptr, allocationReusable.get());

    allocationReusable = memoryManager->obtainTemporaryAllocationWithPtr(rootCsr1, MemoryConstants::pageSize, allocation1->getUnderlyingBuffer(), allocation1->getAllocationType());
    EXPECT_NE(nullptr, allocationReusable.get());

    memoryManager->freeGraphicsMemory(allocationReusable.release());
}

HWTEST_F(InternalAllocationStorageTest, givenSingleTempAllocationsListWhenStoringFromDifferentTileThenSelectCorrectly) {
    std::unique_ptr<UltDeviceFactory> deviceFactory(new UltDeviceFactory(1, 2));

    auto memoryManager = deviceFactory->rootDevices[0]->getMemoryManager();

    auto csr0 = reinterpret_cast<UltCommandStreamReceiver<FamilyType> *>(deviceFactory->rootDevices[0]->getDefaultEngine().commandStreamReceiver);
    auto csr1 = reinterpret_cast<UltCommandStreamReceiver<FamilyType> *>(deviceFactory->subDevices[0]->getDefaultEngine().commandStreamReceiver);

    auto allocation0 = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr0->getRootDeviceIndex(), MemoryConstants::pageSize});
    allocation0->storageInfo.subDeviceBitfield = csr0->deviceBitfield;
    auto allocation1 = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr1->getRootDeviceIndex(), MemoryConstants::pageSize});
    allocation1->storageInfo.subDeviceBitfield = csr1->deviceBitfield;

    memoryManager->storeTemporaryAllocation(std::unique_ptr<GraphicsAllocation>(allocation0), csr0->getOsContext().getContextId(), 0);
    memoryManager->storeTemporaryAllocation(std::unique_ptr<GraphicsAllocation>(allocation1), csr1->getOsContext().getContextId(), 0);

    std::unique_ptr<GraphicsAllocation> allocationReusable = memoryManager->obtainTemporaryAllocationWithPtr(csr1, MemoryConstants::pageSize, allocation0->getUnderlyingBuffer(), allocation0->getAllocationType());
    EXPECT_EQ(nullptr, allocationReusable.get());

    allocationReusable = memoryManager->obtainTemporaryAllocationWithPtr(csr0, MemoryConstants::pageSize, allocation0->getUnderlyingBuffer(), allocation0->getAllocationType());
    EXPECT_NE(nullptr, allocationReusable.get());

    memoryManager->freeGraphicsMemory(allocationReusable.release());

    allocationReusable = memoryManager->obtainTemporaryAllocationWithPtr(csr0, MemoryConstants::pageSize, allocation1->getUnderlyingBuffer(), allocation1->getAllocationType());
    EXPECT_EQ(nullptr, allocationReusable.get());

    allocationReusable = memoryManager->obtainTemporaryAllocationWithPtr(csr1, MemoryConstants::pageSize, allocation1->getUnderlyingBuffer(), allocation1->getAllocationType());
    EXPECT_NE(nullptr, allocationReusable.get());

    memoryManager->freeGraphicsMemory(allocationReusable.release());
}

HWTEST_F(InternalAllocationStorageTest, givenSingleTempAllocationsListWhenStoringSysMemThenObtainCorrectly) {
    std::unique_ptr<UltDeviceFactory> deviceFactory(new UltDeviceFactory(1, 2));

    auto memoryManager = deviceFactory->rootDevices[0]->getMemoryManager();

    auto csr = reinterpret_cast<UltCommandStreamReceiver<FamilyType> *>(deviceFactory->subDevices[0]->getDefaultEngine().commandStreamReceiver);

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr->getRootDeviceIndex(), MemoryConstants::pageSize});
    allocation->storageInfo.subDeviceBitfield = 0;

    memoryManager->storeTemporaryAllocation(std::unique_ptr<GraphicsAllocation>(allocation), csr->getOsContext().getContextId(), 0);

    std::unique_ptr<GraphicsAllocation> allocationReusable = memoryManager->obtainTemporaryAllocationWithPtr(csr, MemoryConstants::pageSize, allocation->getUnderlyingBuffer(), allocation->getAllocationType());
    EXPECT_NE(nullptr, allocationReusable.get());

    memoryManager->freeGraphicsMemory(allocationReusable.release());
}

TEST_F(InternalAllocationStorageTest, givenInternalAllocationWhenTaskCountMetsExpectationAndItHasBeenAssignedThenAllocIsRemoved) {
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr->getRootDeviceIndex(), MemoryConstants::pageSize});
    uint32_t expectedTaskCount = 10u;
    *csr->getTagAddress() = expectedTaskCount;
    allocation->updateTaskCount(expectedTaskCount, csr->getOsContext().getContextId());
    allocation->setHostPtrTaskCountAssignment(0);
    storage->storeAllocation(std::unique_ptr<GraphicsAllocation>(allocation), TEMPORARY_ALLOCATION);
    storage->cleanAllocationList(expectedTaskCount, TEMPORARY_ALLOCATION);
    EXPECT_TRUE(csr->getTemporaryAllocations().peekIsEmpty());
}

TEST_F(InternalAllocationStorageTest, givenInternalAllocationWhenTaskCountMetsExpectationAndItHasNotBeenAssignedThenAllocIsNotRemoved) {
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr->getRootDeviceIndex(), MemoryConstants::pageSize});
    uint32_t expectedTaskCount = 10u;
    *csr->getTagAddress() = expectedTaskCount;
    allocation->updateTaskCount(expectedTaskCount, csr->getOsContext().getContextId());
    allocation->setHostPtrTaskCountAssignment(1);
    storage->storeAllocation(std::unique_ptr<GraphicsAllocation>(allocation), TEMPORARY_ALLOCATION);
    storage->cleanAllocationList(expectedTaskCount, TEMPORARY_ALLOCATION);
    EXPECT_FALSE(csr->getTemporaryAllocations().peekIsEmpty());
    allocation->setHostPtrTaskCountAssignment(0);
}

struct InternalAllocationStorageTwoCsrsTest : public InternalAllocationStorageTest {
    void SetUp() override {
        InternalAllocationStorageTest::SetUp();
        secondCsr = std::make_unique<MockCommandStreamReceiver>(*executionEnvironment, csr->getRootDeviceIndex(), csr->getOsContext().getDeviceBitfield());
        auto secondContext = memoryManager->createAndRegisterOsContext(secondCsr.get(), EngineDescriptorHelper::getDefaultDescriptor());
        secondCsr->setupContext(*secondContext);
        memoryManager->callBaseAllocInUse = true;
        *csr->getTagAddress() = completedTaskCount;
        *secondCsr->getTagAddress() = completedTaskCount;
    }

    void TearDown() override {
        secondCsr.reset();
        InternalAllocationStorageTest::TearDown();
    }

    GraphicsAllocation *storeCompletedAllocationUsedByBothCsrs(AllocationType allocationType) {
        const auto secondContextId = secondCsr->getOsContext().getContextId();
        auto allocation = new MockGraphicsAllocation(csr->getRootDeviceIndex(), 1u, allocationType, nullptr, uint64_t{0}, uint64_t{0}, size_t{0}, MemoryPool::memoryNull, static_cast<size_t>(secondContextId) + 1u);
        allocation->updateTaskCount(completedTaskCount, secondContextId);
        storage->storeAllocationWithTaskCount(std::unique_ptr<GraphicsAllocation>(allocation), TEMPORARY_ALLOCATION, completedTaskCount);
        return allocation;
    }

    static constexpr TaskCountType completedTaskCount = 1u;
    std::unique_ptr<MockCommandStreamReceiver> secondCsr;
};

TEST_F(InternalAllocationStorageTwoCsrsTest, givenCompletedExternalHostPtrAllocationUsedByTwoCsrsWhenOneCsrIsBusyThenAllocationIsKeptUntilBothCsrsAreFree) {
    auto allocation = storeCompletedAllocationUsedByBothCsrs(AllocationType::externalHostPtr);
    EXPECT_TRUE(allocation->isUsedByManyOsContexts());

    secondCsr->tryObtainUniqueOwnershipFails = true;
    storage->cleanAllocationList(completedTaskCount, TEMPORARY_ALLOCATION);
    EXPECT_EQ(1u, secondCsr->tryObtainUniqueOwnershipCalled);
    EXPECT_EQ(allocation, MockAllocationsList::whiteboxCast(csr->getTemporaryAllocations()).peekFront());

    secondCsr->tryObtainUniqueOwnershipFails = false;
    storage->cleanAllocationList(completedTaskCount, TEMPORARY_ALLOCATION);
    EXPECT_EQ(2u, secondCsr->tryObtainUniqueOwnershipCalled);
    EXPECT_TRUE(csr->getTemporaryAllocations().peekIsEmpty());
}

TEST_F(InternalAllocationStorageTwoCsrsTest, givenCompletedHostCopyAllocationUsedByTwoCsrsWhenOneCsrIsBusyThenAllocationIsKeptUntilBothCsrsAreFree) {
    auto allocation = storeCompletedAllocationUsedByBothCsrs(AllocationType::internalHostMemory);

    secondCsr->tryObtainUniqueOwnershipFails = true;
    storage->cleanAllocationList(completedTaskCount, TEMPORARY_ALLOCATION);
    EXPECT_EQ(1u, secondCsr->tryObtainUniqueOwnershipCalled);
    EXPECT_EQ(allocation, MockAllocationsList::whiteboxCast(csr->getTemporaryAllocations()).peekFront());

    secondCsr->tryObtainUniqueOwnershipFails = false;
    storage->cleanAllocationList(completedTaskCount, TEMPORARY_ALLOCATION);
    EXPECT_TRUE(csr->getTemporaryAllocations().peekIsEmpty());
}

TEST_F(InternalAllocationStorageTwoCsrsTest, givenCompletedAllocationNotBackedByHostPtrUsedByTwoCsrsWhenOneCsrIsBusyThenAllocationIsFreedWithoutLockingCsrs) {
    storeCompletedAllocationUsedByBothCsrs(AllocationType::buffer);

    secondCsr->tryObtainUniqueOwnershipFails = true;
    storage->cleanAllocationList(completedTaskCount, TEMPORARY_ALLOCATION);
    EXPECT_EQ(0u, secondCsr->tryObtainUniqueOwnershipCalled);
    EXPECT_TRUE(csr->getTemporaryAllocations().peekIsEmpty());
}

TEST_F(InternalAllocationStorageTest, givenInternalAllocationWhenDetectingOverlapWithExternalHostPtrThenOverlapIsDetected) {
    constexpr size_t allocSize = MemoryConstants::pageSize;
    void *hostPtr = reinterpret_cast<void *>(0x1000);

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(AllocationProperties{0, allocSize, AllocationType::externalHostPtr, mockDeviceBitfield});
    allocation->setAllocationType(AllocationType::externalHostPtr);
    auto mockAllocation = static_cast<MockGraphicsAllocation *>(allocation);
    mockAllocation->cpuPtr = hostPtr;

    storage->storeAllocation(std::unique_ptr<GraphicsAllocation>(allocation), TEMPORARY_ALLOCATION);

    bool nonUsmHostPtrPartialOverlapFound = false;
    void *overlappingNonUsmHostPtr = reinterpret_cast<void *>(0x1800);
    auto result = storage->obtainTemporaryAllocationWithPtr(allocSize * 2, overlappingNonUsmHostPtr, AllocationType::externalHostPtr, &nonUsmHostPtrPartialOverlapFound);

    EXPECT_TRUE(nonUsmHostPtrPartialOverlapFound);
    EXPECT_EQ(nullptr, result);
}

TEST_F(InternalAllocationStorageTest, givenInternalAllocationWhenRequestedAllocationIsOutsideImportedPageBoundaryThenOverlapIsNotDetected) {
    constexpr size_t allocSize = MemoryConstants::pageSize;
    void *hostPtr = reinterpret_cast<void *>(0x1000);

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(AllocationProperties{0, allocSize, AllocationType::externalHostPtr, mockDeviceBitfield});
    allocation->setAllocationType(AllocationType::externalHostPtr);
    auto mockAllocation = static_cast<MockGraphicsAllocation *>(allocation);
    mockAllocation->cpuPtr = hostPtr;

    storage->storeAllocation(std::unique_ptr<GraphicsAllocation>(allocation), TEMPORARY_ALLOCATION);

    bool nonUsmHostPtrPartialOverlapFound = false;
    void *nonOverlappingNonUsmHostPtr = reinterpret_cast<void *>(0x3000);
    auto result = storage->obtainTemporaryAllocationWithPtr(allocSize * 2, nonOverlappingNonUsmHostPtr, AllocationType::externalHostPtr, &nonUsmHostPtrPartialOverlapFound);

    EXPECT_FALSE(nonUsmHostPtrPartialOverlapFound);
    EXPECT_EQ(nullptr, result);
}

TEST_F(InternalAllocationStorageTest, givenInternalAllocationWhenOverlapAtStartBoundaryThenOverlapIsDetected) {
    constexpr size_t allocSize = MemoryConstants::pageSize;
    void *hostPtr = reinterpret_cast<void *>(0x1000);

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(AllocationProperties{0, allocSize, AllocationType::externalHostPtr, mockDeviceBitfield});
    allocation->setAllocationType(AllocationType::externalHostPtr);
    auto mockAllocation = static_cast<MockGraphicsAllocation *>(allocation);
    mockAllocation->cpuPtr = hostPtr;

    storage->storeAllocation(std::unique_ptr<GraphicsAllocation>(allocation), TEMPORARY_ALLOCATION);

    bool nonUsmHostPtrPartialOverlapFound = false;
    void *overlappingNonUsmHostPtr = reinterpret_cast<void *>(0x800);
    auto result = storage->obtainTemporaryAllocationWithPtr(allocSize * 2, overlappingNonUsmHostPtr, AllocationType::externalHostPtr, &nonUsmHostPtrPartialOverlapFound);

    EXPECT_TRUE(nonUsmHostPtrPartialOverlapFound);
    EXPECT_EQ(nullptr, result);
}

TEST_F(InternalAllocationStorageTest, givenInternalAllocationWhenOverlapAtEndBoundaryThenOverlapIsDetected) {
    constexpr size_t allocSize = MemoryConstants::pageSize;
    void *hostPtr = reinterpret_cast<void *>(0x1000);

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(AllocationProperties{0, allocSize, AllocationType::externalHostPtr, mockDeviceBitfield});
    allocation->setAllocationType(AllocationType::externalHostPtr);
    auto mockAllocation = static_cast<MockGraphicsAllocation *>(allocation);
    mockAllocation->cpuPtr = hostPtr;

    storage->storeAllocation(std::unique_ptr<GraphicsAllocation>(allocation), TEMPORARY_ALLOCATION);

    bool nonUsmHostPtrPartialOverlapFound = false;
    void *overlappingNonUsmHostPtr = ptrOffset(hostPtr, allocSize - 0x100);
    auto result = storage->obtainTemporaryAllocationWithPtr(allocSize * 2, overlappingNonUsmHostPtr, AllocationType::externalHostPtr, &nonUsmHostPtrPartialOverlapFound);

    EXPECT_TRUE(nonUsmHostPtrPartialOverlapFound);
    EXPECT_EQ(nullptr, result);
}

TEST_F(InternalAllocationStorageTest, givenInternalAllocationWhennonUsmHostPtrPartialOverlapFoundIsNullptrThenNoOverlapDetection) {
    constexpr size_t allocSize = MemoryConstants::pageSize;
    void *hostPtr = reinterpret_cast<void *>(0x1000);

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(AllocationProperties{0, allocSize, AllocationType::externalHostPtr, mockDeviceBitfield});
    allocation->setAllocationType(AllocationType::externalHostPtr);
    auto mockAllocation = static_cast<MockGraphicsAllocation *>(allocation);
    mockAllocation->cpuPtr = hostPtr;

    storage->storeAllocation(std::unique_ptr<GraphicsAllocation>(allocation), TEMPORARY_ALLOCATION);

    void *overlappingNonUsmHostPtr = reinterpret_cast<void *>(0x1800);
    auto result = storage->obtainTemporaryAllocationWithPtr(allocSize * 2, overlappingNonUsmHostPtr, AllocationType::externalHostPtr, nullptr);

    EXPECT_EQ(nullptr, result);
}

TEST_F(InternalAllocationStorageTest, givenInternalAllocationWhenTypeMatchesButIsNotExternalHostPtrThenNoOverlapDetection) {
    constexpr size_t allocSize = MemoryConstants::pageSize;
    void *hostPtr = reinterpret_cast<void *>(0x1000);

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(AllocationProperties{0, allocSize, AllocationType::buffer, mockDeviceBitfield});
    auto mockAllocation = static_cast<MockGraphicsAllocation *>(allocation);
    mockAllocation->cpuPtr = hostPtr;

    storage->storeAllocation(std::unique_ptr<GraphicsAllocation>(allocation), TEMPORARY_ALLOCATION);

    bool nonUsmHostPtrPartialOverlapFound = false;
    void *overlappingNonUsmHostPtr = reinterpret_cast<void *>(0x1800);
    auto result = storage->obtainTemporaryAllocationWithPtr(allocSize * 2, overlappingNonUsmHostPtr, AllocationType::buffer, &nonUsmHostPtrPartialOverlapFound);

    EXPECT_FALSE(nonUsmHostPtrPartialOverlapFound);
    EXPECT_EQ(nullptr, result);
}

TEST_F(InternalAllocationStorageTest, givenInternalAllocationWhenAllocationUsageIsOtherThanTemporaryThenNoOverlapDetection) {
    constexpr size_t allocSize = MemoryConstants::pageSize;
    void *hostPtr = reinterpret_cast<void *>(0x1000);

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(AllocationProperties{0, allocSize, AllocationType::externalHostPtr, mockDeviceBitfield});
    allocation->setAllocationType(AllocationType::externalHostPtr);
    auto mockAllocation = static_cast<MockGraphicsAllocation *>(allocation);
    mockAllocation->cpuPtr = hostPtr;

    storage->storeAllocation(std::unique_ptr<GraphicsAllocation>(allocation), REUSABLE_ALLOCATION);

    bool nonUsmHostPtrPartialOverlapFound = false;
    void *overlappingNonUsmHostPtr = reinterpret_cast<void *>(0x1800);
    auto result = csr->getAllocationsForReuse().detachAllocation(allocSize * 2, overlappingNonUsmHostPtr, csr, AllocationType::externalHostPtr, &nonUsmHostPtrPartialOverlapFound);

    EXPECT_FALSE(nonUsmHostPtrPartialOverlapFound);
    EXPECT_EQ(nullptr, result);
}

TEST_F(InternalAllocationStorageTest, givenInternalAllocationWhenSystemMemoryFlagMismatchThenNoOverlapDetection) {
    constexpr size_t allocSize = MemoryConstants::pageSize;
    void *hostPtr = reinterpret_cast<void *>(0x1000);

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(AllocationProperties{0, allocSize, AllocationType::externalHostPtr, mockDeviceBitfield});
    allocation->setAllocationType(AllocationType::externalHostPtr);
    allocation->storageInfo.systemMemoryForced = true;
    auto mockAllocation = static_cast<MockGraphicsAllocation *>(allocation);
    mockAllocation->cpuPtr = hostPtr;

    storage->storeAllocation(std::unique_ptr<GraphicsAllocation>(allocation), TEMPORARY_ALLOCATION);

    bool nonUsmHostPtrPartialOverlapFound = false;
    void *overlappingNonUsmHostPtr = reinterpret_cast<void *>(0x1800);
    auto result = storage->obtainTemporaryAllocationWithPtr(allocSize * 2, overlappingNonUsmHostPtr, AllocationType::externalHostPtr, &nonUsmHostPtrPartialOverlapFound);

    EXPECT_FALSE(nonUsmHostPtrPartialOverlapFound);
    EXPECT_EQ(nullptr, result);
}

TEST_F(InternalAllocationStorageTest, givenInternalAllocationWhenImportedStartPtrIsGreaterThanRequiredEndPtrThenNoOverlapDetected) {
    constexpr size_t allocSize = MemoryConstants::pageSize;
    void *importedHostPtr = reinterpret_cast<void *>(0x4000);

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(AllocationProperties{0, allocSize, AllocationType::externalHostPtr, mockDeviceBitfield});
    allocation->setAllocationType(AllocationType::externalHostPtr);
    auto mockAllocation = static_cast<MockGraphicsAllocation *>(allocation);
    mockAllocation->cpuPtr = importedHostPtr;

    storage->storeAllocation(std::unique_ptr<GraphicsAllocation>(allocation), TEMPORARY_ALLOCATION);

    bool nonUsmHostPtrPartialOverlapFound = false;
    void *requiredHostPtr = reinterpret_cast<void *>(0x1000);
    auto result = storage->obtainTemporaryAllocationWithPtr(allocSize * 2, requiredHostPtr, AllocationType::externalHostPtr, &nonUsmHostPtrPartialOverlapFound);

    EXPECT_FALSE(nonUsmHostPtrPartialOverlapFound);
    EXPECT_EQ(nullptr, result);
}

TEST_F(InternalAllocationStorageTest, givenInternalAllocationWhenImportedEndPtrIsLessThanRequiredStartPtrThenNoOverlapDetected) {
    constexpr size_t allocSize = MemoryConstants::pageSize;
    void *importedHostPtr = reinterpret_cast<void *>(0x1000);

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(AllocationProperties{0, allocSize, AllocationType::externalHostPtr, mockDeviceBitfield});
    allocation->setAllocationType(AllocationType::externalHostPtr);
    auto mockAllocation = static_cast<MockGraphicsAllocation *>(allocation);
    mockAllocation->cpuPtr = importedHostPtr;

    storage->storeAllocation(std::unique_ptr<GraphicsAllocation>(allocation), TEMPORARY_ALLOCATION);

    bool nonUsmHostPtrPartialOverlapFound = false;
    void *requiredHostPtr = reinterpret_cast<void *>(0x4000);
    auto result = storage->obtainTemporaryAllocationWithPtr(allocSize * 2, requiredHostPtr, AllocationType::externalHostPtr, &nonUsmHostPtrPartialOverlapFound);

    EXPECT_FALSE(nonUsmHostPtrPartialOverlapFound);
    EXPECT_EQ(nullptr, result);
}

TEST_F(InternalAllocationStorageTest, givenInternalAllocationWhenImportedStartPtrIsLessThanRequiredEndPtrAndImportedEndPtrIsGreaterThanRequiredStartPtrThenOverlapDetected) {
    constexpr size_t allocSize = MemoryConstants::pageSize;
    void *importedHostPtr = reinterpret_cast<void *>(0x1000);

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(AllocationProperties{0, allocSize, AllocationType::externalHostPtr, mockDeviceBitfield});
    allocation->setAllocationType(AllocationType::externalHostPtr);
    auto mockAllocation = static_cast<MockGraphicsAllocation *>(allocation);
    mockAllocation->cpuPtr = importedHostPtr;

    storage->storeAllocation(std::unique_ptr<GraphicsAllocation>(allocation), TEMPORARY_ALLOCATION);

    bool nonUsmHostPtrPartialOverlapFound = false;
    void *requiredHostPtr = reinterpret_cast<void *>(0x1800);
    auto result = storage->obtainTemporaryAllocationWithPtr(allocSize * 2, requiredHostPtr, AllocationType::externalHostPtr, &nonUsmHostPtrPartialOverlapFound);

    EXPECT_TRUE(nonUsmHostPtrPartialOverlapFound);
    EXPECT_EQ(nullptr, result);
}

TEST_F(InternalAllocationStorageTest, givenExternalHostPtrAllocationWhenObtainedWithoutOverlapDetectionAndRequestedSizeExceedsUnderlyingSizeThenAllocationNotReused) {
    constexpr size_t underlyingSize = 256u;
    constexpr size_t requestedSize = 2048u;
    void *hostPtr = reinterpret_cast<void *>(MemoryConstants::pageSize);

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(AllocationProperties{0, underlyingSize, AllocationType::externalHostPtr, mockDeviceBitfield});
    allocation->setAllocationType(AllocationType::externalHostPtr);
    allocation->setSize(underlyingSize);
    auto mockAllocation = static_cast<MockGraphicsAllocation *>(allocation);
    mockAllocation->cpuPtr = hostPtr;

    storage->storeAllocation(std::unique_ptr<GraphicsAllocation>(allocation), TEMPORARY_ALLOCATION);

    auto result = storage->obtainTemporaryAllocationWithPtr(requestedSize, hostPtr, AllocationType::externalHostPtr, nullptr);

    EXPECT_EQ(nullptr, result);
    EXPECT_FALSE(csr->getTemporaryAllocations().peekIsEmpty());
}

TEST_F(InternalAllocationStorageTest, givenExternalHostPtrAllocationWhenObtainedWithoutOverlapDetectionAndRequestedSizeFitsUnderlyingSizeThenAllocationReused) {
    constexpr size_t underlyingSize = 2048u;
    constexpr size_t requestedSize = 256u;
    void *hostPtr = reinterpret_cast<void *>(MemoryConstants::pageSize);

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(AllocationProperties{0, underlyingSize, AllocationType::externalHostPtr, mockDeviceBitfield});
    allocation->setAllocationType(AllocationType::externalHostPtr);
    allocation->setSize(underlyingSize);
    auto mockAllocation = static_cast<MockGraphicsAllocation *>(allocation);
    mockAllocation->cpuPtr = hostPtr;

    storage->storeAllocation(std::unique_ptr<GraphicsAllocation>(allocation), TEMPORARY_ALLOCATION);

    auto result = storage->obtainTemporaryAllocationWithPtr(requestedSize, hostPtr, AllocationType::externalHostPtr, nullptr);

    EXPECT_EQ(allocation, result.get());
    EXPECT_TRUE(csr->getTemporaryAllocations().peekIsEmpty());
    memoryManager->freeGraphicsMemory(result.release());
}

TEST_F(InternalAllocationStorageTest, givenReadOnlyTemporaryAllocationWhenWritableAllocationIsRequiredThenItIsNotObtained) {
    constexpr uint64_t gpuAddress = 0x1000;
    auto cpuPtr = reinterpret_cast<void *>(gpuAddress);
    auto readOnlyAllocation = new MockGraphicsAllocation(cpuPtr, gpuAddress, MemoryConstants::pageSize);
    readOnlyAllocation->allocationType = AllocationType::externalHostPtr;
    readOnlyAllocation->readOnlyGpuResource = true;

    storage->storeAllocationWithTaskCount(std::unique_ptr<GraphicsAllocation>(readOnlyAllocation), TEMPORARY_ALLOCATION, 2u);
    *csr->getTagAddress() = 1u;

    auto writableAllocation = storage->obtainTemporaryAllocationWithPtr(MemoryConstants::pageSize, cpuPtr, AllocationType::externalHostPtr, nullptr, true);
    EXPECT_EQ(nullptr, writableAllocation);
    EXPECT_FALSE(csr->getTemporaryAllocations().peekIsEmpty());

    auto readableAllocation = storage->obtainTemporaryAllocationWithPtr(MemoryConstants::pageSize, cpuPtr, AllocationType::externalHostPtr, nullptr, false);
    EXPECT_EQ(readOnlyAllocation, readableAllocation.get());
    EXPECT_TRUE(csr->getTemporaryAllocations().peekIsEmpty());
}

TEST_F(InternalAllocationStorageTest, givenReadOnlyTemporaryAllocationOverlappingRequestWhenWritableAllocationIsRequiredThenOverlapIsReportedAndItIsNotObtained) {
    constexpr uint64_t gpuAddress = 0x1000;
    auto cpuPtr = reinterpret_cast<void *>(gpuAddress);
    auto readOnlyAllocation = new MockGraphicsAllocation(cpuPtr, gpuAddress, MemoryConstants::pageSize);
    readOnlyAllocation->allocationType = AllocationType::externalHostPtr;
    readOnlyAllocation->readOnlyGpuResource = true;

    storage->storeAllocationWithTaskCount(std::unique_ptr<GraphicsAllocation>(readOnlyAllocation), TEMPORARY_ALLOCATION, 2u);
    *csr->getTagAddress() = 1u;

    bool overlapFound = false;
    auto writableAllocation = storage->obtainTemporaryAllocationWithPtr(MemoryConstants::pageSize, cpuPtr, AllocationType::externalHostPtr, &overlapFound, true);
    EXPECT_EQ(nullptr, writableAllocation);
    EXPECT_TRUE(overlapFound);

    overlapFound = false;
    auto readableAllocation = storage->obtainTemporaryAllocationWithPtr(MemoryConstants::pageSize, cpuPtr, AllocationType::externalHostPtr, &overlapFound, false);
    EXPECT_EQ(readOnlyAllocation, readableAllocation.get());
    EXPECT_FALSE(overlapFound);
}

TEST_F(InternalAllocationStorageTest, givenReadOnlyAndWritableTemporaryAllocationsOfSamePtrWhenWritableAllocationIsRequiredThenWritableOneIsObtained) {
    constexpr uint64_t gpuAddress = 0x1000;
    auto cpuPtr = reinterpret_cast<void *>(gpuAddress);
    auto readOnlyAllocation = new MockGraphicsAllocation(cpuPtr, gpuAddress, MemoryConstants::pageSize);
    readOnlyAllocation->allocationType = AllocationType::externalHostPtr;
    readOnlyAllocation->readOnlyGpuResource = true;
    auto writableAllocation = new MockGraphicsAllocation(cpuPtr, gpuAddress, MemoryConstants::pageSize);
    writableAllocation->allocationType = AllocationType::externalHostPtr;

    storage->storeAllocationWithTaskCount(std::unique_ptr<GraphicsAllocation>(readOnlyAllocation), TEMPORARY_ALLOCATION, 2u);
    storage->storeAllocationWithTaskCount(std::unique_ptr<GraphicsAllocation>(writableAllocation), TEMPORARY_ALLOCATION, 2u);
    *csr->getTagAddress() = 1u;

    auto obtained = storage->obtainTemporaryAllocationWithPtr(MemoryConstants::pageSize, cpuPtr, AllocationType::externalHostPtr, nullptr, true);
    EXPECT_EQ(writableAllocation, obtained.get());

    auto remaining = storage->obtainTemporaryAllocationWithPtr(MemoryConstants::pageSize, cpuPtr, AllocationType::externalHostPtr);
    EXPECT_EQ(readOnlyAllocation, remaining.get());
}
