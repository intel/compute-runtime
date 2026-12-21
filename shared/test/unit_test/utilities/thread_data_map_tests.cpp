/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/utilities/thread_data_hash.h"
#include "shared/source/utilities/thread_data_map.h"

#include "gtest/gtest.h"

using namespace NEO;

TEST(ThreadDataTrackerTest, givenEmptyTrackerWhenGetCommonThreadDataThenZeroCountReturned) {
    ThreadDataTracker tracker;

    auto [hash, threadData] = tracker.getCommonThreadData();

    EXPECT_EQ(0u, hash);
    EXPECT_TRUE(threadData.empty());
}

TEST(ThreadDataTrackerTest, givenNewHashWhenRegisteringThreadDataThenEntryAddedWithCountOne) {
    ThreadDataTracker tracker;
    const uint8_t data[] = {1, 2, 3, 4};

    tracker.registerThreadData(42u, {data, sizeof(data)}, {});
    auto [hash, threadData] = tracker.getCommonThreadData();

    EXPECT_EQ(42u, hash);
    EXPECT_EQ(sizeof(data), threadData.size());
}

TEST(ThreadDataTrackerTest, givenExistingHashWhenRegisteringThreadDataThenCountIncremented) {
    ThreadDataTracker tracker;
    const uint8_t data[] = {1, 2, 3, 4};

    tracker.registerThreadData(42u, {data, sizeof(data)}, {});
    tracker.registerThreadData(42u, {data, sizeof(data)}, {});
    auto [hash, threadData] = tracker.getCommonThreadData();

    EXPECT_EQ(42u, hash);
    EXPECT_EQ(sizeof(data), threadData.size());
}

TEST(ThreadDataTrackerTest, givenMultipleHashesWhenGetCommonThreadDataThenMostFrequentReturned) {
    ThreadDataTracker tracker;
    const uint8_t dataA[] = {1, 2};
    const uint8_t dataB[] = {3, 4};
    const uint8_t dataC[] = {3, 4};
    tracker.registerThreadData(1u, {dataA, sizeof(dataA)}, {});
    tracker.registerThreadData(2u, {dataB, sizeof(dataB)}, {});
    tracker.registerThreadData(2u, {dataB, sizeof(dataB)}, {});
    tracker.registerThreadData(3u, {dataC, sizeof(dataC)}, {});

    auto [hash, threadData] = tracker.getCommonThreadData();

    EXPECT_EQ(2u, hash);
    EXPECT_EQ(sizeof(dataB), threadData.size());
}

TEST(ThreadDataTrackerTest, givenSameCountWhenGetCommonThreadDataThenLargestSizeIsReturned) {
    ThreadDataTracker tracker;
    const uint8_t dataSmall[] = {1, 2};
    const uint8_t dataLargeA[] = {1, 2, 3, 4};
    const uint8_t dataLargeB[] = {5, 6, 7, 8};

    tracker.registerThreadData(1u, {dataSmall, sizeof(dataSmall)}, {});
    tracker.registerThreadData(2u, {dataLargeA, sizeof(dataLargeA)}, {});
    tracker.registerThreadData(3u, {dataLargeB, sizeof(dataLargeB)}, {});

    auto [hash, threadData] = tracker.getCommonThreadData();

    EXPECT_EQ(2u, hash);
    EXPECT_EQ(sizeof(dataLargeA), threadData.size());
}

TEST(ThreadDataTrackerTest, givenSourceBuffersModifiedAfterRegisterWhenGetCommonThreadDataThenSnapshotIsReturned) {
    ThreadDataTracker tracker;
    uint8_t ctd[] = {1, 2, 3, 4};
    uint8_t ptd[] = {5, 6, 7, 8};
    const uint8_t expected[] = {1, 2, 3, 4, 5, 6, 7, 8};

    tracker.registerThreadData(42u, {ctd, sizeof(ctd)}, {ptd, sizeof(ptd)});
    std::fill(std::begin(ctd), std::end(ctd), uint8_t{0xAA});
    std::fill(std::begin(ptd), std::end(ptd), uint8_t{0xBB});

    auto [hash, threadData] = tracker.getCommonThreadData();
    EXPECT_EQ(42u, hash);
    ASSERT_EQ(sizeof(expected), threadData.size());
    EXPECT_TRUE(std::equal(std::begin(expected), std::end(expected), threadData.begin()));
}

TEST(ThreadDataTrackerTest, givenEntriesLargeEnoughWhenMapRehashedThenEntriesArePreserved) {
    ThreadDataTracker tracker;
    const uint8_t data[] = {1, 2, 3, 4};

    for (uint64_t h = 1; h <= 6; ++h) {
        tracker.registerThreadData(h, {data, sizeof(data)}, {});
    }
    tracker.registerThreadData(1u, {data, sizeof(data)}, {});

    auto [hash, threadData] = tracker.getCommonThreadData();

    EXPECT_EQ(1u, hash);
    EXPECT_EQ(sizeof(data), threadData.size());
}

TEST(ThreadDataTrackerTest, givenZeroHashWhenRegisteringThreadDataThenEntryStoredAndRetrievedCorrectly) {
    ThreadDataTracker tracker;
    const uint8_t data[] = {1, 2, 3, 4};

    tracker.registerThreadData(0u, {data, sizeof(data)}, {});
    tracker.registerThreadData(0u, {data, sizeof(data)}, {});

    auto [hash, threadData] = tracker.getCommonThreadData();

    EXPECT_EQ(0u, hash);
    EXPECT_EQ(sizeof(data), threadData.size());
}

TEST(ThreadDataTrackerTest, givenTrackerWhenGetCommonCalledThenContainerIsCleared) {
    ThreadDataTracker tracker;
    const uint8_t data[] = {1, 2, 3, 4};

    tracker.registerThreadData(42u, {data, sizeof(data)}, {});
    tracker.getCommonThreadData();

    auto [hash, threadData] = tracker.getCommonThreadData();
    EXPECT_EQ(0u, hash);
    EXPECT_TRUE(threadData.empty());
}

class ComputeThreadDataHashTest : public ::testing::TestWithParam<size_t> {};

TEST_P(ComputeThreadDataHashTest, givenDataWhenHashComputedThenHashIsCorrect) {
    ThreadDataTracker tracker;
    std::vector<uint8_t> crossThreadData(GetParam(), 0xAB);

    uint64_t hash = ThreadDataHash::computeThreadDataHash({crossThreadData.data(), crossThreadData.size()}, {});
    EXPECT_NE(0u, hash);
    EXPECT_EQ(hash, ThreadDataHash::computeThreadDataHash({crossThreadData.data(), crossThreadData.size()}, {}));

    tracker.registerThreadData(hash, {crossThreadData.data(), crossThreadData.size()}, {});
    auto [resultHash, resultData] = tracker.getCommonThreadData();
    EXPECT_EQ(hash, resultHash);
}

INSTANTIATE_TEST_SUITE_P(HashCalculationTest, ComputeThreadDataHashTest,
                         ::testing::Values(4u, 8u, 40u, 80u, 128u, 250u));

class ThreadDataHashSizeTest : public ::testing::TestWithParam<size_t> {
  public:
    std::vector<uint8_t> createData() const {
        std::vector<uint8_t> data(GetParam());
        for (size_t i = 0; i < data.size(); i++) {
            data[i] = static_cast<uint8_t>(i * 7 + 3);
        }
        return data;
    }
};

TEST_P(ThreadDataHashSizeTest, givenCrossThreadDataDifferingInOneByteWhenHashComputedThenHashesDiffer) {
    const auto data = createData();
    const uint64_t referenceHash = ThreadDataHash::computeThreadDataHash(data, {});
    EXPECT_EQ(referenceHash, ThreadDataHash::computeThreadDataHash(data, {}));

    for (const size_t position : {size_t{0}, data.size() / 2, data.size() - 1}) {
        auto modified = data;
        modified[position] ^= 0x1;
        EXPECT_NE(referenceHash, ThreadDataHash::computeThreadDataHash(modified, {}));
    }
}

TEST_P(ThreadDataHashSizeTest, givenPerThreadDataDifferingInOneByteWhenHashComputedThenHashesDiffer) {
    const std::vector<uint8_t> crossThreadData(40, 0xAB);
    const auto data = createData();
    const uint64_t referenceHash = ThreadDataHash::computeThreadDataHash(crossThreadData, data);
    EXPECT_EQ(referenceHash, ThreadDataHash::computeThreadDataHash(crossThreadData, data));
    EXPECT_NE(referenceHash, ThreadDataHash::computeThreadDataHash(crossThreadData, {}));

    for (const size_t position : {size_t{0}, data.size() / 2, data.size() - 1}) {
        auto modified = data;
        modified[position] ^= 0x80;
        EXPECT_NE(referenceHash, ThreadDataHash::computeThreadDataHash(crossThreadData, modified));
    }
}

TEST_P(ThreadDataHashSizeTest, givenDataExtendedWithZeroByteWhenHashComputedThenHashesDiffer) {
    const auto data = createData();
    auto extended = data;
    extended.push_back(0u);
    EXPECT_NE(ThreadDataHash::computeThreadDataHash(data, {}), ThreadDataHash::computeThreadDataHash(extended, {}));
}

INSTANTIATE_TEST_SUITE_P(ThreadDataHashSizes, ThreadDataHashSizeTest,
                         ::testing::Values(1u, 7u, 8u, 9u, 31u, 32u, 33u, 64u, 100u, 4608u));
