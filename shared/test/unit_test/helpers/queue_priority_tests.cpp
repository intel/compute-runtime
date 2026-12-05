/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/helpers/gfx_core_helper.h"
#include "shared/source/helpers/queue_priority.h"
#include "shared/test/common/mocks/mock_gfx_core_helper.h"
#include "shared/test/common/test_macros/hw_test.h"

using namespace NEO;

using QueuePriorityTest = ::testing::Test;

HWTEST_F(QueuePriorityTest, givenNumberOfQueuePriorityLevelsWhenGettingHighestAndLowestLevelThenLevelsAroundDefaultAreReturned) {
    struct {
        uint32_t queuePriorityLevels;
        int32_t expectedHighestLevel;
        int32_t expectedLowestLevel;
    } testCases[] = {{1, 0, 0}, {2, -1, 0}, {3, -1, 1}, {4, -2, 1}, {7, -3, 3}, {8, -4, 3}};

    MockGfxCoreHelperHw<FamilyType> gfxCoreHelper;
    for (const auto &testCase : testCases) {
        gfxCoreHelper.queuePriorityLevels = testCase.queuePriorityLevels;
        EXPECT_EQ(QueuePriorityLevel{testCase.expectedHighestLevel}, getHighestQueuePriorityLevel(gfxCoreHelper)) << "levels: " << testCase.queuePriorityLevels;
        EXPECT_EQ(QueuePriorityLevel{testCase.expectedLowestLevel}, getLowestQueuePriorityLevel(gfxCoreHelper)) << "levels: " << testCase.queuePriorityLevels;
    }
}

TEST_F(QueuePriorityTest, givenQueuePriorityLevelWhenGettingQueuePriorityFromLevelThenOnlyLevelsAboveDefaultAreHigh) {
    EXPECT_EQ(QueuePriority::high, getQueuePriorityFromLevel(QueuePriorityLevel{-4}));
    EXPECT_EQ(QueuePriority::high, getQueuePriorityFromLevel(QueuePriorityLevel{-1}));
    EXPECT_EQ(QueuePriority::normal, getQueuePriorityFromLevel(QueuePriorityLevel{0}));
    EXPECT_EQ(QueuePriority::normal, getQueuePriorityFromLevel(QueuePriorityLevel{3}));
}
