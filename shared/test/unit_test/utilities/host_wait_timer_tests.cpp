/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/utilities/host_wait_timer.h"
#include "shared/test/common/test_macros/test.h"

using namespace NEO;

TEST(HostWaitTimerTests, givenInfiniteTimeoutWhenTimeElapsesThenTimerNeverExpires) {
    HostWaitTimer waitTimer(HostWaitTimer::infiniteTimeoutNs);
    waitTimer.update();

    EXPECT_TRUE(waitTimer.isInfinite());
    EXPECT_TRUE(waitTimer.blockOnMiss());
    EXPECT_FALSE(waitTimer.isExpired());
}

TEST(HostWaitTimerTests, givenZeroTimeoutWhenCreatedThenTimerIsExpiredAndDoesNotBlockOnMiss) {
    HostWaitTimer waitTimer(0u);

    EXPECT_FALSE(waitTimer.isInfinite());
    EXPECT_FALSE(waitTimer.blockOnMiss());
    EXPECT_TRUE(waitTimer.isExpired());
}

TEST(HostWaitTimerTests, givenFiniteTimeoutWhenUpdatedBeforeDeadlineThenTimerIsNotExpiredAndElapsedTimeIsMeasuredFromStart) {
    constexpr uint64_t oneHourInNs = 3'600'000'000'000u;
    HostWaitTimer waitTimer(oneHourInNs);
    EXPECT_EQ(oneHourInNs, waitTimer.getTimeoutNs());
    EXPECT_EQ(0u, waitTimer.getElapsedNs());

    const auto currentTime = waitTimer.update();

    EXPECT_GE(currentTime, waitTimer.getStartTime());
    EXPECT_FALSE(waitTimer.isExpired());
    EXPECT_EQ(static_cast<uint64_t>(currentTime - waitTimer.getStartTime()), waitTimer.getElapsedNs());
    EXPECT_EQ(static_cast<int64_t>(waitTimer.getElapsedNs() / 1000u), waitTimer.getElapsedUs());
}
