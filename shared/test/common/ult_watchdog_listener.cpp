/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/common/ult_watchdog_listener.h"

#include "shared/test/common/libult/signal_utils.h"

extern bool enableAlarm;

namespace NEO {

extern unsigned int testCaseMaxTimeInMs;

void UltWatchdogListener::OnTestIterationStart(const ::testing::UnitTest &, int) {
    lastTest.reserve(maxTestNameLength);
    markIterationStart();
    resetAlarm(enableAlarm);
}

void UltWatchdogListener::OnTestIterationEnd(const ::testing::UnitTest &, int) {
    pauseAlarm(enableAlarm);
}

void UltWatchdogListener::OnTestStart(const ::testing::TestInfo &testInfo) {
    lastTest.assign(testInfo.test_suite_name()).append(".").append(testInfo.name());
    testStartCpuTimeInMs = getProcessCpuTimeInMs();
}

void UltWatchdogListener::OnTestEnd(const ::testing::TestInfo &) {
    auto testCpuTimeInMs = getProcessCpuTimeInMs() - testStartCpuTimeInMs;

    if (enableAlarm) {
        EXPECT_LT(testCpuTimeInMs, testCaseMaxTimeInMs);
    }
}

} // namespace NEO
