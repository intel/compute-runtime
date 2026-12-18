/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/common/helpers/gtest_helpers.h"
#include "shared/test/common/helpers/stream_capture.h"
#include "shared/test/common/libult/signal_utils.h"

#include "gtest/gtest.h"
#include "segfault_helper.h"

#include <string>

StreamCapture capture;
extern int generateSegfaultWithSafetyGuard(SegfaultHelper *segfaultHelper);
extern bool isSegfaultSignalBlocked();

namespace {
#if !defined(SKIP_SEGFAULT_TEST)
constexpr bool skipSegfaultTest = false;
#else
constexpr bool skipSegfaultTest = true;
#endif

int recoveredCrashesCount = 0;
void countRecoveredCrash() {
    ++recoveredCrashesCount;
}
} // namespace

int main(int argc, char **argv) {
    int retVal = 0;
    bool enableAlarm = true;

    ::testing::InitGoogleTest(&argc, argv);
    for (int i = 1; i < argc; ++i) {
        if (!strcmp("--disable_alarm", argv[i])) {
            enableAlarm = false;
        }
    }

    int sigOut = setAlarm(enableAlarm);
    if (sigOut != 0) {
        return sigOut;
    }

    retVal = RUN_ALL_TESTS();
    cleanupSignals();

    return retVal;
}

void captureAndCheckStdOut() {
    std::string callstack = capture.getCapturedStdout();

    EXPECT_TRUE(hasSubstr(callstack, std::string("Callstack")));
    EXPECT_TRUE(hasSubstr(callstack, std::string("cloc_segfault_test")));
    EXPECT_TRUE(hasSubstr(callstack, std::string("generateSegfaultWithSafetyGuard"))) << callstack;
}

TEST(SegFault, givenCallWithSafetyGuardWhenSegfaultHappensThenCallstackIsPrintedToStdOut) {
    if (skipSegfaultTest) {
        GTEST_SKIP();
    }
    capture.captureStdout();
    SegfaultHelper segfault;
    segfault.segfaultHandlerCallback = captureAndCheckStdOut;

    auto retVal = generateSegfaultWithSafetyGuard(&segfault);
    EXPECT_EQ(-60, retVal);
}

TEST(SegFault, givenCallWithSafetyGuardWhenSegfaultHappensTwiceThenBothAreRecovered) {
    if (skipSegfaultTest) {
        GTEST_SKIP();
    }
    capture.captureStdout();
    recoveredCrashesCount = 0;
    SegfaultHelper segfault;
    segfault.segfaultHandlerCallback = countRecoveredCrash;

    auto retVal = generateSegfaultWithSafetyGuard(&segfault);
    EXPECT_EQ(-60, retVal);
    EXPECT_EQ(1, recoveredCrashesCount);

    if (isSegfaultSignalBlocked()) {
        capture.getCapturedStdout();
        FAIL() << "SIGSEGV is still blocked after recovery";
    }

    retVal = generateSegfaultWithSafetyGuard(&segfault);
    EXPECT_EQ(-60, retVal);
    EXPECT_EQ(2, recoveredCrashesCount);
    capture.getCapturedStdout();
}
