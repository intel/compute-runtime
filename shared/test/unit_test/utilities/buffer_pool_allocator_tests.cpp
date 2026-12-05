/*
 * Copyright (C) 2023-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/utilities/buffer_pool_allocator.inl"
#include "shared/source/utilities/heap_allocator.h"
#include "shared/source/utilities/stackvec.h"
#include "shared/test/common/mocks/mock_execution_environment.h"
#include "shared/test/common/mocks/mock_graphics_allocation.h"
#include "shared/test/common/mocks/mock_memory_manager.h"
#include "shared/test/common/mocks/mock_product_helper.h"

#include "gtest/gtest.h"

#include <array>
#include <memory>
#include <utility>
#include <vector>

struct DummyBufferPool;

struct DummyBuffer {
    DummyBuffer(int v) : val{v} {}
    int val;
};

struct DummyBuffersPool : public NEO::AbstractBuffersPool<DummyBuffersPool, DummyBuffer> {
    using BaseType = NEO::AbstractBuffersPool<DummyBuffersPool, DummyBuffer>;
    static constexpr auto dummyPtr = 0xdeadbeef0000;

    static constexpr NEO::SmallBuffersParams defaultParams{
        .aggregatedSmallBuffersPoolSize = 32 * MemoryConstants::kiloByte,
        .smallBufferThreshold = 2 * MemoryConstants::kiloByte,
        .chunkAlignment = 1024u,
        .startingOffset = 1024u};

    explicit DummyBuffersPool(NEO::MemoryManager *memoryManager)
        : BaseType{memoryManager, defaultParams} {
        dummyAllocations.resize(2);
        dummyAllocations[0] = reinterpret_cast<NEO::GraphicsAllocation *>(dummyPtr);
        dummyAllocations[1] = nullptr; // makes sure nullptrs don't cause SEGFAULTs
    }

    BaseType::AllocsVecCRef getAllocationsVector() {
        return dummyAllocations;
    }

    StackVec<NEO::GraphicsAllocation *, 1> dummyAllocations;
};

struct DummyBuffersAllocator : public NEO::AbstractBuffersAllocator<DummyBuffersPool, DummyBuffer> {
    using BaseType = NEO::AbstractBuffersAllocator<DummyBuffersPool, DummyBuffer>;
    using BaseType::addNewBufferPool;
    using BaseType::bufferPools;
    using BaseType::isSizeWithinThreshold;

    DummyBuffersAllocator() : BaseType() {}
    DummyBuffersAllocator(const NEO::SmallBuffersParams &params) : BaseType(params) {}

    void drainUnderLock() {
        auto lock = std::unique_lock<std::mutex>(this->mutex);
        this->BaseType::drain();
    }
};

using NEO::MockExecutionEnvironment;
using NEO::MockMemoryManager;

struct AbstractSmallBuffersTest : public ::testing::Test {
    void SetUp() override {
        this->memoryManager.reset(new MockMemoryManager{this->executionEnvironment});
    }

    MockExecutionEnvironment executionEnvironment;
    std::unique_ptr<MockMemoryManager> memoryManager;
    static constexpr auto testVal = 0x1234;
};

TEST_F(AbstractSmallBuffersTest, givenBuffersPoolWhenCreatedAndMovedThenCtorsWorkCorrectly) {
    auto pool1 = DummyBuffersPool{this->memoryManager.get()};
    pool1.mainStorage.reset(new DummyBuffer(testVal));
    pool1.chunkAllocator.reset(new NEO::HeapAllocator{DummyBuffersPool::defaultParams.startingOffset,
                                                      DummyBuffersPool::defaultParams.aggregatedSmallBuffersPoolSize,
                                                      DummyBuffersPool::defaultParams.chunkAlignment,
                                                      DummyBuffersPool::defaultParams.smallBufferThreshold});

    EXPECT_EQ(pool1.memoryManager, this->memoryManager.get());

    auto pool2 = std::move(pool1);
    EXPECT_EQ(pool2.memoryManager, this->memoryManager.get());
    EXPECT_EQ(pool2.mainStorage->val, testVal);
    EXPECT_EQ(static_cast<DummyBuffersPool::BaseType &>(pool2).getAllocationsVector()[0], reinterpret_cast<NEO::GraphicsAllocation *>(DummyBuffersPool::dummyPtr));
    EXPECT_EQ(pool2.chunkAllocator->getUsedSize(), 0ul);
    EXPECT_EQ(pool2.chunkAllocator->getLeftSize(), DummyBuffersPool::defaultParams.aggregatedSmallBuffersPoolSize);
}

TEST_F(AbstractSmallBuffersTest, givenBuffersPoolWithChunksQueuedForFreeWhenMovedThenQueuedChunksArePreserved) {
    auto pool1 = DummyBuffersPool{this->memoryManager.get()};
    pool1.mainStorage.reset(new DummyBuffer(testVal));
    auto poolStorage = pool1.mainStorage.get();

    constexpr size_t chunkOffset = DummyBuffersPool::defaultParams.chunkAlignment;
    constexpr size_t chunkSize = DummyBuffersPool::defaultParams.chunkAlignment * 4;
    pool1.tryFreeFromPoolBuffer(poolStorage, chunkOffset, chunkSize);
    ASSERT_EQ(pool1.chunksToFree.size(), 1u);

    auto pool2 = std::move(pool1);
    ASSERT_EQ(pool2.chunksToFree.size(), 1u);
    auto [movedOffset, movedSize] = pool2.chunksToFree[0];
    EXPECT_EQ(movedOffset, chunkOffset);
    EXPECT_EQ(movedSize, chunkSize);
}

TEST_F(AbstractSmallBuffersTest, givenBuffersAllocatorWhenPoolWithoutMainStorageAddedThenItIsIgnored) {
    auto pool = DummyBuffersPool{this->memoryManager.get()};
    pool.mainStorage.reset(nullptr);
    auto buffersAllocator = DummyBuffersAllocator{};
    buffersAllocator.addNewBufferPool(std::move(pool));

    EXPECT_EQ(buffersAllocator.bufferPools.size(), 0u);
    EXPECT_EQ(buffersAllocator.getPoolsCount(), 0u);
}

TEST_F(AbstractSmallBuffersTest, givenBuffersAllocatorWhenNullptrTriedToBeFreedThenItIsNotConsideredValidBuffer) {
    auto pool = DummyBuffersPool{this->memoryManager.get()};
    pool.mainStorage.reset(new DummyBuffer(testVal));
    DummyBuffersAllocator buffersAllocator{pool.params};
    buffersAllocator.addNewBufferPool(std::move(pool));

    EXPECT_TRUE(buffersAllocator.isSizeWithinThreshold(pool.params.smallBufferThreshold));
    EXPECT_FALSE(buffersAllocator.isSizeWithinThreshold(pool.params.smallBufferThreshold + 1));

    auto &chunksToFree = buffersAllocator.bufferPools[0].chunksToFree;
    EXPECT_EQ(chunksToFree.size(), 0u);
    pool.tryFreeFromPoolBuffer(nullptr, 0x42, 42);
    EXPECT_EQ(chunksToFree.size(), 0u);
}

TEST_F(AbstractSmallBuffersTest, givenBuffersAllocatorWhenNonMainStorageTriedToBeFreedThenItIsNotRegisteredForFreeing) {
    auto pool = DummyBuffersPool{this->memoryManager.get()};
    pool.mainStorage.reset(new DummyBuffer(testVal));
    auto buffersAllocator = DummyBuffersAllocator{};
    buffersAllocator.addNewBufferPool(std::move(pool));
    auto otherBuffer = std::make_unique<DummyBuffer>(888);

    auto &chunksToFree = buffersAllocator.bufferPools[0].chunksToFree;
    EXPECT_EQ(chunksToFree.size(), 0u);
    buffersAllocator.tryFreeFromPoolBuffer(otherBuffer.get(), 0x88, 0x400);
    EXPECT_EQ(chunksToFree.size(), 0u);
}

TEST_F(AbstractSmallBuffersTest, givenBuffersAllocatorWithMultiplePoolsWhenSearchingForContributingBufferThenItIsFound) {
    auto pool1 = DummyBuffersPool{this->memoryManager.get()};
    auto pool2 = DummyBuffersPool{this->memoryManager.get()};
    pool1.mainStorage.reset(new DummyBuffer(testVal));
    pool2.mainStorage.reset(new DummyBuffer(testVal + 2));
    auto buffer1 = pool1.mainStorage.get();
    auto buffer2 = pool2.mainStorage.get();
    auto otherBuffer = std::make_unique<DummyBuffer>(888);

    auto buffersAllocator = DummyBuffersAllocator{};
    buffersAllocator.addNewBufferPool(std::move(pool1));
    buffersAllocator.addNewBufferPool(std::move(pool2));

    EXPECT_TRUE(buffersAllocator.isPoolBuffer(buffer1));
    EXPECT_TRUE(buffersAllocator.isPoolBuffer(buffer2));
    EXPECT_FALSE(buffersAllocator.isPoolBuffer(otherBuffer.get()));
}

TEST_F(AbstractSmallBuffersTest, givenBuffersAllocatorWhenChunkOfMainStorageTriedToBeFreedThenItIsEnlistedToBeFreed) {
    auto pool1 = DummyBuffersPool{this->memoryManager.get()};
    auto pool2 = DummyBuffersPool{this->memoryManager.get()};
    pool1.mainStorage.reset(new DummyBuffer(testVal));
    pool2.mainStorage.reset(new DummyBuffer(testVal + 2));
    auto poolStorage2 = pool2.mainStorage.get();

    auto buffersAllocator = DummyBuffersAllocator{};
    EXPECT_EQ(0u, buffersAllocator.getPoolsCount());
    buffersAllocator.addNewBufferPool(std::move(pool1));
    EXPECT_EQ(1u, buffersAllocator.getPoolsCount());
    buffersAllocator.addNewBufferPool(std::move(pool2));
    EXPECT_EQ(2u, buffersAllocator.getPoolsCount());

    auto &chunksToFree1 = buffersAllocator.bufferPools[0].chunksToFree;
    auto &chunksToFree2 = buffersAllocator.bufferPools[1].chunksToFree;
    EXPECT_EQ(chunksToFree1.size(), 0u);
    EXPECT_EQ(chunksToFree2.size(), 0u);
    auto chunkSize = DummyBuffersPool::defaultParams.chunkAlignment * 4;
    auto chunkOffset = DummyBuffersPool::defaultParams.chunkAlignment;
    buffersAllocator.tryFreeFromPoolBuffer(poolStorage2, chunkOffset, chunkSize);
    EXPECT_EQ(chunksToFree1.size(), 0u);
    EXPECT_EQ(chunksToFree2.size(), 1u);
    auto [effectiveChunkOffset, size] = chunksToFree2[0];
    EXPECT_EQ(effectiveChunkOffset, chunkOffset);
    EXPECT_EQ(size, chunkSize);

    buffersAllocator.releasePools();
    EXPECT_EQ(buffersAllocator.bufferPools.size(), 0u);
}

TEST_F(AbstractSmallBuffersTest, givenBuffersAllocatorWhenDrainingPoolsThenOnlyAPoolWithoutAllocationsInUseIsDrained) {
    struct ProxyHeapAllocator : public NEO::HeapAllocator {
        explicit ProxyHeapAllocator(const NEO::SmallBuffersParams &params)
            : HeapAllocator{params.startingOffset, params.aggregatedSmallBuffersPoolSize, params.chunkAlignment, params.smallBufferThreshold} {}

        void free(uint64_t address, size_t size) override {
            freedChunks.emplace_back(address, size);
            HeapAllocator::free(address, size);
        }

        std::vector<std::pair<uint64_t, size_t>> freedChunks;
    };

    auto busyMemoryManager = std::make_unique<MockMemoryManager>(this->executionEnvironment);
    NEO::MockGraphicsAllocation idleAllocation;
    NEO::MockGraphicsAllocation busyAllocation;
    auto idlePool = DummyBuffersPool{this->memoryManager.get()};
    auto busyPool = DummyBuffersPool{busyMemoryManager.get()};
    idlePool.dummyAllocations[0] = &idleAllocation;
    busyPool.dummyAllocations[0] = &busyAllocation;
    idlePool.mainStorage.reset(new DummyBuffer(testVal));
    busyPool.mainStorage.reset(new DummyBuffer(testVal + 2));
    auto *idleBuffer = idlePool.mainStorage.get();
    auto *busyBuffer = busyPool.mainStorage.get();

    auto idleAllocator = std::make_unique<ProxyHeapAllocator>(idlePool.params);
    auto busyAllocator = std::make_unique<ProxyHeapAllocator>(busyPool.params);
    auto *idleHeap = idleAllocator.get();
    auto *busyHeap = busyAllocator.get();
    idlePool.chunkAllocator = std::move(idleAllocator);
    busyPool.chunkAllocator = std::move(busyAllocator);

    auto buffersAllocator = DummyBuffersAllocator{};
    buffersAllocator.addNewBufferPool(std::move(idlePool));
    buffersAllocator.addNewBufferPool(std::move(busyPool));

    constexpr auto &params = DummyBuffersPool::defaultParams;
    constexpr std::array<size_t, 3> chunkSizes{3 * params.chunkAlignment, 4 * params.chunkAlignment, 5 * params.chunkAlignment};
    std::vector<std::pair<uint64_t, size_t>> expectedFrees;
    for (auto chunkSize : chunkSizes) {
        auto idleSize = chunkSize;
        auto busySize = chunkSize;
        const auto idleAddress = idleHeap->allocate(idleSize);
        const auto busyAddress = busyHeap->allocate(busySize);
        ASSERT_GE(idleAddress, params.startingOffset);
        ASSERT_GE(busyAddress, params.startingOffset);
        expectedFrees.emplace_back(idleAddress, idleSize);
        buffersAllocator.tryFreeFromPoolBuffer(idleBuffer, static_cast<size_t>(idleAddress - params.startingOffset), idleSize);
        buffersAllocator.tryFreeFromPoolBuffer(busyBuffer, static_cast<size_t>(busyAddress - params.startingOffset), busySize);
    }

    const auto &idleQueue = buffersAllocator.bufferPools[0].chunksToFree;
    const auto &busyQueue = buffersAllocator.bufferPools[1].chunksToFree;
    EXPECT_EQ(chunkSizes.size(), idleQueue.size());
    EXPECT_EQ(chunkSizes.size(), busyQueue.size());
    EXPECT_TRUE(idleHeap->freedChunks.empty());
    EXPECT_TRUE(busyHeap->freedChunks.empty());

    busyMemoryManager->deferAllocInUse = true;
    buffersAllocator.drainUnderLock();

    EXPECT_TRUE(idleQueue.empty());
    EXPECT_EQ(chunkSizes.size(), busyQueue.size());
    EXPECT_EQ(expectedFrees, idleHeap->freedChunks);
    EXPECT_TRUE(busyHeap->freedChunks.empty());
}

struct SmallBuffersParamsTest : public ::testing::Test {
    bool compareSmallBuffersParams(const NEO::SmallBuffersParams &first, const NEO::SmallBuffersParams &second) {
        return first.aggregatedSmallBuffersPoolSize == second.aggregatedSmallBuffersPoolSize &&
               first.smallBufferThreshold == second.smallBufferThreshold &&
               first.chunkAlignment == second.chunkAlignment &&
               first.startingOffset == second.startingOffset;
    }
};

TEST_F(SmallBuffersParamsTest, GivenBuffersAllocatorWhenSettingDifferentParamsThenGetParamsReturnsExpectedValues) {
    auto buffersAllocator = DummyBuffersAllocator{};

    const NEO::SmallBuffersParams params1{
        .aggregatedSmallBuffersPoolSize = 16 * MemoryConstants::kiloByte,
        .smallBufferThreshold = 1 * MemoryConstants::kiloByte,
        .chunkAlignment = 1024u,
        .startingOffset = 1024u};

    const NEO::SmallBuffersParams params2{
        .aggregatedSmallBuffersPoolSize = 32 * MemoryConstants::megaByte,
        .smallBufferThreshold = 2 * MemoryConstants::megaByte,
        .chunkAlignment = MemoryConstants::pageSize64k,
        .startingOffset = MemoryConstants::pageSize64k};

    buffersAllocator.setParams(params1);
    EXPECT_TRUE(compareSmallBuffersParams(params1, buffersAllocator.getParams()));

    buffersAllocator.setParams(params2);
    EXPECT_TRUE(compareSmallBuffersParams(params2, buffersAllocator.getParams()));
}
