/*
 * Copyright (C) 2025-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/os_interface/windows/wddm_allocation.h"
#include "shared/source/os_interface/windows/wddm_memory_operations_handler.h"
#include "shared/test/common/mocks/windows/mock_wddm_allocation.h"
#include "shared/test/common/os_interface/windows/wddm_fixture.h"

#include <span>

using namespace NEO;

struct WddmMemoryOperationsHandlerTest : public WddmTest {
    void SetUp() override {
        WddmTest::SetUp();
        wddmMemoryOperationsHandler = std::make_unique<WddmMemoryOperationsHandler>(wddm);
        wddmAllocation = std::make_unique<MockWddmAllocation>(rootDeviceEnvironment->getGmmHelper());
        wddmFragmentedAllocation = std::make_unique<MockWddmAllocation>(rootDeviceEnvironment->getGmmHelper());
        wddmAllocation->handle = 0x2u;

        osHandleStorageFirst = std::make_unique<OsHandleWin>();
        osHandleStorageSecond = std::make_unique<OsHandleWin>();

        wddmFragmentedAllocation->fragmentsStorage = std::make_unique<OsHandleStorage>();
        wddmFragmentedAllocation->fragmentsStorage->fragmentCount = 2;
        wddmFragmentedAllocation->fragmentsStorage->fragmentStorageData[0].osHandleStorage = osHandleStorageFirst.get();
        static_cast<OsHandleWin *>(wddmFragmentedAllocation->fragmentsStorage->fragmentStorageData[0].osHandleStorage)->handle = 0x3u;
        wddmFragmentedAllocation->fragmentsStorage->fragmentStorageData[1].osHandleStorage = osHandleStorageSecond.get();
        static_cast<OsHandleWin *>(wddmFragmentedAllocation->fragmentsStorage->fragmentStorageData[1].osHandleStorage)->handle = 0x4u;

        allocationPtr = wddmAllocation.get();

        allocationData.push_back(wddmAllocation.get());
        allocationData.push_back(wddmFragmentedAllocation.get());
    }

    std::unique_ptr<WddmMemoryOperationsHandler> wddmMemoryOperationsHandler;
    std::unique_ptr<MockWddmAllocation> wddmAllocation;
    std::unique_ptr<MockWddmAllocation> wddmFragmentedAllocation;
    std::unique_ptr<OsHandleWin> osHandleStorageFirst;
    std::unique_ptr<OsHandleWin> osHandleStorageSecond;
    GraphicsAllocation *allocationPtr;
    StackVec<GraphicsAllocation *, 2> allocationData;
};

TEST_F(WddmMemoryOperationsHandlerTest, givenRegularAllocationWhenMakingResidentAllocationThenMakeResidentIsCalledAndAllocationIsMarkedAsExplicitlyResident) {
    wddmAllocation->setExplicitlyMadeResident(false);
    EXPECT_EQ(wddmMemoryOperationsHandler->makeResident(nullptr, std::span<GraphicsAllocation *>(&allocationPtr, 1), false, false), MemoryOperationsStatus::success);
    EXPECT_EQ(wddmMemoryOperationsHandler->isResident(nullptr, *wddmAllocation), MemoryOperationsStatus::success);
    EXPECT_TRUE(wddmAllocation->isExplicitlyMadeResident());
}

TEST_F(WddmMemoryOperationsHandlerTest, givenFragmentedAllocationWhenMakingResidentAllocationThenMakeResidentIsCalledAndAllocationIsMarkedAsExplicitlyResident) {
    allocationPtr = wddmFragmentedAllocation.get();
    allocationPtr->setExplicitlyMadeResident(false);

    EXPECT_EQ(wddmMemoryOperationsHandler->makeResident(nullptr, std::span<GraphicsAllocation *>(&allocationPtr, 1), false, false), MemoryOperationsStatus::success);
    EXPECT_EQ(wddmMemoryOperationsHandler->isResident(nullptr, *wddmFragmentedAllocation), MemoryOperationsStatus::success);
    EXPECT_TRUE(allocationPtr->isExplicitlyMadeResident());
}

TEST_F(WddmMemoryOperationsHandlerTest, givenVariousAllocationsWhenMakingResidentAllocationThenMakeResidentCalled) {

    for (auto &allocation : allocationData) {
        allocation->setExplicitlyMadeResident(false);
    }

    EXPECT_EQ(wddmMemoryOperationsHandler->makeResident(nullptr, std::span<GraphicsAllocation *>(allocationData), false, false), MemoryOperationsStatus::success);
    EXPECT_EQ(wddmMemoryOperationsHandler->isResident(nullptr, *wddmAllocation), MemoryOperationsStatus::success);
    EXPECT_EQ(wddmMemoryOperationsHandler->isResident(nullptr, *wddmFragmentedAllocation), MemoryOperationsStatus::success);

    for (auto &allocation : allocationData) {
        EXPECT_TRUE(allocation->isExplicitlyMadeResident());
    }
}

TEST_F(WddmMemoryOperationsHandlerTest, givenAllocationsWithMoreHandlesThanOnStackCapacityWhenMakingResidentThenAllHandlesArePassedToWddm) {
    constexpr uint32_t allocationsCount = 256u;
    std::vector<std::unique_ptr<MockWddmAllocation>> allocations;
    std::vector<GraphicsAllocation *> allocationPtrs;
    std::vector<D3DKMT_HANDLE> expectedHandles;
    D3DKMT_HANDLE nextHandle = 0x100u;
    for (uint32_t allocationId = 0; allocationId < allocationsCount; allocationId++) {
        auto allocation = std::make_unique<MockWddmAllocation>(rootDeviceEnvironment->getGmmHelper());
        for (auto &handle : allocation->handles) {
            handle = nextHandle++;
            expectedHandles.push_back(handle);
        }
        allocationPtrs.push_back(allocation.get());
        allocations.push_back(std::move(allocation));
    }

    EXPECT_EQ(MemoryOperationsStatus::success, wddmMemoryOperationsHandler->makeResident(nullptr, std::span<GraphicsAllocation *>(allocationPtrs), false, false));
    EXPECT_EQ(expectedHandles.size(), wddm->makeResidentResult.handleCount);
    EXPECT_EQ(expectedHandles, wddm->makeResidentResult.handlePack);
}

TEST_F(WddmMemoryOperationsHandlerTest, givenRegularAllocationWhenEvictingResidentAllocationThenEvictCalled) {
    wddm->callBaseEvict = true;
    allocationPtr->setExplicitlyMadeResident(false);

    EXPECT_EQ(wddmMemoryOperationsHandler->makeResident(nullptr, std::span<GraphicsAllocation *>(&allocationPtr, 1), false, false), MemoryOperationsStatus::success);
    EXPECT_TRUE(allocationPtr->isExplicitlyMadeResident());

    EXPECT_EQ(wddmMemoryOperationsHandler->evict(nullptr, *wddmAllocation), MemoryOperationsStatus::success);
    EXPECT_FALSE(allocationPtr->isExplicitlyMadeResident());

    EXPECT_EQ(0u, gdi->getEvictArg().Flags.EvictOnlyIfNecessary);
    EXPECT_EQ(wddmMemoryOperationsHandler->isResident(nullptr, *wddmAllocation), MemoryOperationsStatus::memoryNotFound);
}

TEST_F(WddmMemoryOperationsHandlerTest, givenExplicitlyResidentAllocationWhenReleasingExplicitResidencyThenItIsEvicted) {
    wddm->callBaseEvict = true;
    allocationPtr->setExplicitlyMadeResident(false);
    EXPECT_EQ(wddmMemoryOperationsHandler->makeResident(nullptr, std::span<GraphicsAllocation *>(&allocationPtr, 1), false, false), MemoryOperationsStatus::success);

    EXPECT_EQ(wddmMemoryOperationsHandler->releaseExplicitResidency(nullptr, *wddmAllocation), MemoryOperationsStatus::success);

    EXPECT_FALSE(allocationPtr->isExplicitlyMadeResident());
    EXPECT_EQ(wddmMemoryOperationsHandler->isResident(nullptr, *wddmAllocation), MemoryOperationsStatus::memoryNotFound);
}

TEST_F(WddmMemoryOperationsHandlerTest, givenFragmentedAllocationWhenEvictingResidentAllocationThenEvictCalled) {
    allocationPtr = wddmFragmentedAllocation.get();
    allocationPtr->setExplicitlyMadeResident(false);

    EXPECT_EQ(wddmMemoryOperationsHandler->makeResident(nullptr, std::span<GraphicsAllocation *>(&allocationPtr, 1), false, false), MemoryOperationsStatus::success);
    EXPECT_TRUE(allocationPtr->isExplicitlyMadeResident());

    EXPECT_EQ(wddmMemoryOperationsHandler->evict(nullptr, *wddmFragmentedAllocation), MemoryOperationsStatus::success);
    EXPECT_FALSE(allocationPtr->isExplicitlyMadeResident());

    EXPECT_EQ(wddmMemoryOperationsHandler->isResident(nullptr, *wddmFragmentedAllocation), MemoryOperationsStatus::memoryNotFound);
}

TEST_F(WddmMemoryOperationsHandlerTest, givenVariousAllocationsWhenEvictingResidentAllocationThenEvictCalled) {
    for (auto &allocation : allocationData) {
        allocation->setExplicitlyMadeResident(false);
    }
    wddm->evictResult.called = 0;
    EXPECT_EQ(wddmMemoryOperationsHandler->makeResident(nullptr, std::span<GraphicsAllocation *>(allocationData), false, false), MemoryOperationsStatus::success);
    EXPECT_TRUE(wddmAllocation->isExplicitlyMadeResident());
    EXPECT_TRUE(wddmFragmentedAllocation->isExplicitlyMadeResident());

    EXPECT_EQ(wddmMemoryOperationsHandler->evict(nullptr, *wddmAllocation), MemoryOperationsStatus::success);
    EXPECT_FALSE(wddmAllocation->isExplicitlyMadeResident());
    EXPECT_TRUE(wddmFragmentedAllocation->isExplicitlyMadeResident());
    EXPECT_EQ(1u, wddm->evictResult.called);

    EXPECT_EQ(wddmMemoryOperationsHandler->isResident(nullptr, *wddmAllocation), MemoryOperationsStatus::memoryNotFound);

    EXPECT_EQ(wddmMemoryOperationsHandler->evict(nullptr, *wddmFragmentedAllocation), MemoryOperationsStatus::success);
    EXPECT_FALSE(wddmAllocation->isExplicitlyMadeResident());
    EXPECT_FALSE(wddmFragmentedAllocation->isExplicitlyMadeResident());
    EXPECT_EQ(2u, wddm->evictResult.called);

    EXPECT_EQ(wddmMemoryOperationsHandler->isResident(nullptr, *wddmFragmentedAllocation), MemoryOperationsStatus::memoryNotFound);
}

TEST_F(WddmMemoryOperationsHandlerTest, givenVariousAllocationsWhenFreeResidentAllocationThenAllocationIsRemovedButEvictIsNotCalled) {
    for (auto &allocation : allocationData) {
        allocation->setExplicitlyMadeResident(false);
    }
    wddm->evictResult.called = 0;
    EXPECT_EQ(wddmMemoryOperationsHandler->makeResident(nullptr, std::span<GraphicsAllocation *>(allocationData), false, false), MemoryOperationsStatus::success);
    EXPECT_TRUE(wddmAllocation->isExplicitlyMadeResident());
    EXPECT_TRUE(wddmFragmentedAllocation->isExplicitlyMadeResident());

    EXPECT_EQ(wddmMemoryOperationsHandler->free(nullptr, *wddmAllocation), MemoryOperationsStatus::success);
    EXPECT_TRUE(wddmAllocation->isExplicitlyMadeResident());
    EXPECT_TRUE(wddmFragmentedAllocation->isExplicitlyMadeResident());
    EXPECT_EQ(0u, wddm->evictResult.called);

    EXPECT_EQ(wddmMemoryOperationsHandler->isResident(nullptr, *wddmAllocation), MemoryOperationsStatus::memoryNotFound);

    EXPECT_EQ(wddmMemoryOperationsHandler->free(nullptr, *wddmFragmentedAllocation), MemoryOperationsStatus::success);
    EXPECT_TRUE(wddmAllocation->isExplicitlyMadeResident());
    EXPECT_TRUE(wddmFragmentedAllocation->isExplicitlyMadeResident());
    EXPECT_EQ(0u, wddm->evictResult.called);

    EXPECT_EQ(wddmMemoryOperationsHandler->isResident(nullptr, *wddmFragmentedAllocation), MemoryOperationsStatus::memoryNotFound);
}

TEST_F(WddmMemoryOperationsHandlerTest, givenResidentSharedPhysicalMemoryMappingsWithCommonHandleWhenFreeingOneThenTheOtherStaysResidentUntilItIsFreed) {
    MockWddmAllocation siblingMapping(rootDeviceEnvironment->getGmmHelper());
    siblingMapping.handle = wddmAllocation->handle;
    wddmAllocation->setSharedPhysicalMemoryMapping(true);
    siblingMapping.setSharedPhysicalMemoryMapping(true);
    GraphicsAllocation *siblingMappingPtr = &siblingMapping;

    EXPECT_EQ(MemoryOperationsStatus::success, wddmMemoryOperationsHandler->makeResident(nullptr, std::span<GraphicsAllocation *>(&allocationPtr, 1), false, false));
    EXPECT_EQ(MemoryOperationsStatus::success, wddmMemoryOperationsHandler->makeResident(nullptr, std::span<GraphicsAllocation *>(&siblingMappingPtr, 1), false, false));

    EXPECT_EQ(MemoryOperationsStatus::success, wddmMemoryOperationsHandler->free(nullptr, *wddmAllocation));
    EXPECT_EQ(MemoryOperationsStatus::success, wddmMemoryOperationsHandler->isResident(nullptr, siblingMapping));

    EXPECT_EQ(MemoryOperationsStatus::success, wddmMemoryOperationsHandler->free(nullptr, siblingMapping));
    EXPECT_EQ(MemoryOperationsStatus::memoryNotFound, wddmMemoryOperationsHandler->isResident(nullptr, siblingMapping));
}

TEST_F(WddmMemoryOperationsHandlerTest, givenNotResidentPhysicalAllocationWithHandlesSharedWithMappingsWhenFreeingItThenResidencyOfItsMappingsIsDropped) {
    MockWddmAllocation mapping(rootDeviceEnvironment->getGmmHelper());
    mapping.handle = wddmAllocation->handle;
    mapping.setSharedPhysicalMemoryMapping(true);
    GraphicsAllocation *mappingPtr = &mapping;
    EXPECT_EQ(MemoryOperationsStatus::success, wddmMemoryOperationsHandler->makeResident(nullptr, std::span<GraphicsAllocation *>(&mappingPtr, 1), false, false));

    wddmAllocation->setExplicitlyMadeResident(false);
    wddmAllocation->getPhysicalMappingsInfo().handlesSharedWithMappings = true;

    EXPECT_EQ(MemoryOperationsStatus::success, wddmMemoryOperationsHandler->free(nullptr, *wddmAllocation));
    EXPECT_EQ(MemoryOperationsStatus::memoryNotFound, wddmMemoryOperationsHandler->isResident(nullptr, mapping));
}

TEST_F(WddmMemoryOperationsHandlerTest, givenNotResidentPhysicalAllocationWithPhysicalMappingsInfoButHandlesNotSharedWithMappingsWhenFreeingItThenResidencyOfCommonHandleIsKept) {
    MockWddmAllocation mapping(rootDeviceEnvironment->getGmmHelper());
    mapping.handle = wddmAllocation->handle;
    mapping.setSharedPhysicalMemoryMapping(true);
    GraphicsAllocation *mappingPtr = &mapping;
    EXPECT_EQ(MemoryOperationsStatus::success, wddmMemoryOperationsHandler->makeResident(nullptr, std::span<GraphicsAllocation *>(&mappingPtr, 1), false, false));

    wddmAllocation->setExplicitlyMadeResident(false);
    ASSERT_FALSE(wddmAllocation->getPhysicalMappingsInfo().handlesSharedWithMappings);

    EXPECT_EQ(MemoryOperationsStatus::success, wddmMemoryOperationsHandler->free(nullptr, *wddmAllocation));
    EXPECT_EQ(MemoryOperationsStatus::success, wddmMemoryOperationsHandler->isResident(nullptr, mapping));

    EXPECT_EQ(MemoryOperationsStatus::success, wddmMemoryOperationsHandler->free(nullptr, mapping));
    EXPECT_EQ(MemoryOperationsStatus::memoryNotFound, wddmMemoryOperationsHandler->isResident(nullptr, mapping));
}

TEST_F(WddmMemoryOperationsHandlerTest, givenRegularAllocationWhenMakingAsyncResidentAllocationThenMakeResidentIsCalledAndAllocationIsMarkedAsExplicitlyResident) {
    wddmAllocation->setExplicitlyMadeResident(false);
    EXPECT_EQ(wddmMemoryOperationsHandler->makeResidentAsync(nullptr, allocationPtr), MemoryOperationsStatus::success);
    EXPECT_TRUE(wddmAllocation->isExplicitlyMadeResident());
    EXPECT_EQ(wddmMemoryOperationsHandler->isResident(nullptr, *wddmAllocation), MemoryOperationsStatus::success);
    EXPECT_EQ(wddmMemoryOperationsHandler->waitForAsyncResidency(nullptr, allocationPtr), MemoryOperationsStatus::success);
}

struct WddmMemoryOperationsHandlerProxy : public WddmMemoryOperationsHandler {
    using WddmMemoryOperationsHandler::residentAllocations;
};
struct WddmResidentAllocationsContainerProxy : public WddmResidentAllocationsContainer {
    using WddmResidentAllocationsContainer::isEvictionOnMakeResidentAllowed;
    using WddmResidentAllocationsContainer::resourceHandles;
};

TEST_F(WddmMemoryOperationsHandlerTest, givenExplicitlyResidentAllocationsWhenMakeResidentFailsThenNoEvictionIsPerformedAndOOMReturned) {
    for (auto &allocation : allocationData) {
        allocation->setExplicitlyMadeResident(false);
    }
    wddm->evictResult.called = 0U;
    wddm->makeResidentStatus = false;

    auto *resAlloc{static_cast<WddmMemoryOperationsHandlerProxy *>(wddmMemoryOperationsHandler.get())->residentAllocations.get()};
    auto *residentAllocations{static_cast<WddmResidentAllocationsContainerProxy *>(resAlloc)};
    residentAllocations->resourceHandles.push_back(0x42); // avoid quick-return for an empty vector

    EXPECT_EQ(wddmMemoryOperationsHandler->makeResident(nullptr, std::span<GraphicsAllocation *>(allocationData), false, false), MemoryOperationsStatus::outOfMemory);
    EXPECT_EQ(wddm->evictResult.called, 0U);
}
