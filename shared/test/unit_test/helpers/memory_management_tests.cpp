/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/memory_manager/compression_selector.h"
#include "shared/test/common/fixtures/memory_management_fixture.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/helpers/memory_leak_listener.h"
#include "shared/test/common/helpers/memory_management.h"
#include "shared/test/common/helpers/variable_backup.h"

#include "gtest/gtest-spi.h"
#include "gtest/gtest.h"

#include <new>

using MemoryManagement::AllocationEvent;
using MemoryManagement::eventsAllocated;
using MemoryManagement::eventsDeallocated;
using MemoryManagement::failingAllocation;
using MemoryManagement::indexAllocation;
using MemoryManagement::indexDeallocation;
using MemoryManagement::numAllocations;

TEST(allocation, GivenFailingAllocationNegativeOneWhenCreatingAllocationThenAllocationIsCreatedSuccessfully) {
    ASSERT_EQ(failingAllocation, static_cast<size_t>(-1));
    auto ptr = new (std::nothrow) char;
    EXPECT_NE(nullptr, ptr);
    delete ptr;
}

TEST(allocation, GivenFailingAllocationOneWhenCreatingAllocationsThenOnlyOneAllocationIsCreatedSuccessfully) {
    MemoryManagement::detailedAllocationLoggingActive = true;
    ASSERT_EQ(static_cast<size_t>(-1), failingAllocation);
    auto previousAllocations = numAllocations.load();
    MemoryManagement::indexAllocation = 0;

    failingAllocation = 1;
    auto ptr1 = new (std::nothrow) char;
    auto ptr2 = new (std::nothrow) char;
    delete ptr1;
    delete ptr2;
    auto currentAllocations = numAllocations.load();
    failingAllocation = -1;

    EXPECT_NE(nullptr, ptr1);
    EXPECT_EQ(nullptr, ptr2); // NOLINT(clang-analyzer-cplusplus.NewDelete)
    EXPECT_EQ(previousAllocations, currentAllocations);
    MemoryManagement::detailedAllocationLoggingActive = false;
}

TEST(allocation, GivenSizeAboveMaxAllowedAllocationSizeWhenCallingThrowingOperatorNewThenBadAllocIsThrown) {
    const auto size = MemoryManagement::maxAllowedAllocationSize + 1;
    void *ptr = nullptr;
    void *arrayPtr = nullptr;
    EXPECT_THROW(ptr = ::operator new(size), std::bad_alloc);
    EXPECT_THROW(arrayPtr = ::operator new[](size), std::bad_alloc);
    ::operator delete(ptr);
    ::operator delete[](arrayPtr);
}

TEST(allocation, GivenFailedAllocationWhenEnumeratingLeaksThenFailedAllocationIsNotReportedAsLeak) {
    ASSERT_EQ(static_cast<size_t>(-1), failingAllocation);
    MemoryManagement::detailedAllocationLoggingActive = true;
    MemoryManagement::indexAllocation = 0;

    failingAllocation = 0;
    auto ptr = new (std::nothrow) char;
    failingAllocation = -1;
    MemoryManagement::detailedAllocationLoggingActive = false;

    EXPECT_EQ(nullptr, ptr);
    EXPECT_EQ(MemoryManagement::invalidLeakIndex, MemoryManagement::enumerateLeak(1, 0, false, false));
}

struct MemoryManagementTest : public MemoryManagementFixture,
                              public ::testing::Test {
    void SetUp() override {
        MemoryManagementFixture::setUp();
    }

    void TearDown() override {
        MemoryManagementFixture::tearDown();
    }
};

TEST_F(MemoryManagementTest, GivenFailingAllocationOneWhenCreatingAllocationsThenOnlyOneAllocationIsCreatedSuccessfully) {
    setFailingAllocation(1);
    auto ptr1 = new (std::nothrow) char;
    auto ptr2 = new (std::nothrow) char;
    delete ptr1;
    delete ptr2;
    clearFailingAllocation();

    EXPECT_NE(nullptr, ptr1);
    EXPECT_EQ(nullptr, ptr2); // NOLINT(clang-analyzer-cplusplus.NewDelete)
}

TEST_F(MemoryManagementTest, GivenNoFailingAllocationWhenCreatingAllocationThenMemoryIsNotLeaked) {
    auto indexAllocationTop = indexAllocation.load();
    auto indexDellocationTop = indexDeallocation.load();
    EXPECT_PRED_FORMAT1(assertNoLeak, MemoryManagement::enumerateLeak(indexAllocationTop, indexDellocationTop, false, false));
}

TEST_F(MemoryManagementTest, GivenOneFailingAllocationWhenCreatingAllocationThenMemoryIsLeaked) {
    size_t sizeBuffer = 10;
    std::unique_ptr<char[]> ptr(new (std::nothrow) char[sizeBuffer]);
    auto indexAllocationTop = indexAllocation.load();
    auto indexDeallocationTop = indexDeallocation.load();
    auto leakIndex = MemoryManagement::enumerateLeak(indexAllocationTop, indexDeallocationTop, false, false);
    ASSERT_NE(static_cast<size_t>(-1), leakIndex);
    EXPECT_EQ(ptr.get(), eventsAllocated[leakIndex].address);
    EXPECT_EQ(sizeBuffer, eventsAllocated[leakIndex].size);

    EXPECT_PRED_FORMAT1(assertNoLeak, MemoryManagement::enumerateLeak(indexAllocationTop, indexDeallocationTop, false, false));
}

TEST_F(MemoryManagementTest, GivenFourEventsWhenCreatingAllocationThenMemoryIsLeakedOnce) {
    size_t sizeBuffer = 10;
    delete new (std::nothrow) char;
    std::unique_ptr<char[]> ptr(new (std::nothrow) char[sizeBuffer]);
    delete new (std::nothrow) char;
    auto indexAllocationTop = indexAllocation.load();
    auto indexDeallocationTop = indexDeallocation.load();
    auto leakIndex = MemoryManagement::enumerateLeak(indexAllocationTop, indexDeallocationTop, false, false);
    ASSERT_NE(static_cast<size_t>(-1), leakIndex);
    EXPECT_EQ(ptr.get(), eventsAllocated[leakIndex].address);
    EXPECT_EQ(sizeBuffer, eventsAllocated[leakIndex].size);

    EXPECT_PRED_FORMAT1(assertNoLeak, MemoryManagement::enumerateLeak(indexAllocationTop, indexDeallocationTop, false, false));
}

TEST_F(MemoryManagementTest, GivenTwoFailingAllocationsWhenCreatingAllocationThenMemoryIsLeaked) {
    size_t sizeBuffer = 10;
    std::unique_ptr<char[]> ptr1(new (std::nothrow) char[sizeBuffer]);
    std::unique_ptr<char[]> ptr2(new (std::nothrow) char[sizeBuffer]);
    auto indexAllocationTop = indexAllocation.load();
    auto indexDeallocationTop = indexDeallocation.load();
    auto leakIndex1 = MemoryManagement::enumerateLeak(indexAllocationTop, indexDeallocationTop, false, false);
    auto leakIndex2 = MemoryManagement::enumerateLeak(indexAllocationTop, indexDeallocationTop, false, false);
    ASSERT_NE(static_cast<size_t>(-1), leakIndex1);
    EXPECT_EQ(ptr1.get(), eventsAllocated[leakIndex1].address);
    EXPECT_EQ(sizeBuffer, eventsAllocated[leakIndex1].size);

    ASSERT_NE(static_cast<size_t>(-1), leakIndex2);
    EXPECT_EQ(ptr2.get(), eventsAllocated[leakIndex2].address);
    EXPECT_EQ(sizeBuffer, eventsAllocated[leakIndex2].size);

    EXPECT_PRED_FORMAT1(assertNoLeak, MemoryManagement::enumerateLeak(indexAllocationTop, indexDeallocationTop, false, false));
}

TEST_F(MemoryManagementTest, WhenDeletingNullPtrThenLeakIsNotReported) {
    char *ptr = nullptr;
    delete ptr;
}

TEST_F(MemoryManagementTest, WhenPointerIsDeletedThenAllocationShouldbeVisible) {
    size_t sizeBuffer = 10;
    auto index = MemoryManagement::indexAllocation.load();
    auto ptr = new (std::nothrow) char[sizeBuffer];
    EXPECT_EQ(ptr, eventsAllocated[index].address);
    EXPECT_EQ(sizeBuffer, eventsAllocated[index].size);

    index = MemoryManagement::indexDeallocation;
    uintptr_t ptrCopy = reinterpret_cast<uintptr_t>(ptr);
    delete[] ptr;
    EXPECT_EQ(ptrCopy, reinterpret_cast<uintptr_t>(eventsDeallocated[index].address));
}

TEST(FastLeakDetectionTest, GivenFastLeakDetectionEnabledWhenAllocatingAndFreeingThenBothEventsAreRecorded) {
    auto allocatedCount = MemoryManagement::fastEventsAllocatedCount.load();
    auto deallocatedCount = MemoryManagement::fastEventsDeallocatedCount.load();
    auto ptr = std::make_unique<char>();
    ASSERT_EQ(allocatedCount + 1, MemoryManagement::fastEventsAllocatedCount.load());
    EXPECT_EQ(ptr.get(), MemoryManagement::fastEventsAllocated[allocatedCount].load());
    ptr.reset();
    EXPECT_EQ(deallocatedCount + 1, MemoryManagement::fastEventsDeallocatedCount.load());
}

TEST(FastLeakDetectionTest, GivenFastEventsLimitReachedWhenAllocatingAndFreeingThenEventsAreCountedAndOverflowIsReported) {
    const auto allocatedCount = MemoryManagement::fastEventsAllocatedCount.load();
    const auto deallocatedCount = MemoryManagement::fastEventsDeallocatedCount.load();
    const auto overflowedBelowLimit = MemoryManagement::fastEventsOverflowed();

    MemoryManagement::fastEventsAllocatedCount = MemoryManagement::maxEvents;
    auto ptr = std::make_unique<char>();
    const auto allocatedCountBeyondLimit = MemoryManagement::fastEventsAllocatedCount.load();
    const auto overflowedOnAllocation = MemoryManagement::fastEventsOverflowed();
    MemoryManagement::fastEventsAllocatedCount = allocatedCount;

    MemoryManagement::fastEventsDeallocatedCount = MemoryManagement::maxEvents;
    ptr.reset();
    const auto deallocatedCountBeyondLimit = MemoryManagement::fastEventsDeallocatedCount.load();
    const auto overflowedOnDeallocation = MemoryManagement::fastEventsOverflowed();
    MemoryManagement::fastEventsDeallocatedCount = deallocatedCount;

    EXPECT_FALSE(overflowedBelowLimit);
    EXPECT_EQ(MemoryManagement::maxEvents + 1, allocatedCountBeyondLimit);
    EXPECT_TRUE(overflowedOnAllocation);
    EXPECT_EQ(MemoryManagement::maxEvents + 1, deallocatedCountBeyondLimit);
    EXPECT_TRUE(overflowedOnDeallocation);
}

struct WhiteboxMemoryLeakListener : public NEO::MemoryLeakListener {
    using NEO::MemoryLeakListener::OnTestEnd;
    using NEO::MemoryLeakListener::OnTestStart;
};

TEST(MemoryLeakListenerTest, GivenFastEventsOverflowedWhenTestEndsThenFailureIsReported) {
    WhiteboxMemoryLeakListener memoryLeakListener;
    const auto &currentTestInfo = *::testing::UnitTest::GetInstance()->current_test_info();

    MemoryManagement::fastEventsAllocatedCount = MemoryManagement::maxEvents + 1;
    EXPECT_NONFATAL_FAILURE(memoryLeakListener.OnTestEnd(currentTestInfo), "tracked allocation events");
    memoryLeakListener.OnTestStart(currentTestInfo);
}

#if ENABLE_ME_FOR_LEAK_TESTING
TEST_F(MemoryManagementTest, GivenEnableForLeakTestingThenDetectLeak) {
    // Useful reference : MemoryManagement::onAllocationEvent
    MemoryManagement::breakOnAllocationEvent = 1;
    MemoryManagement::breakOnDeallocationEvent = 0;
    delete new char;
    new char;

    MemoryManagement::breakOnAllocationEvent = -1;
    MemoryManagement::breakOnDeallocationEvent = -1;
}
#endif
