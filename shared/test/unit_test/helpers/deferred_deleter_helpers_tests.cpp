/*
 * Copyright (C) 2019-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/helpers/api_specific_config.h"
#include "shared/source/helpers/deferred_deleter_helper.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/mocks/mock_deferrable_deletion.h"
#include "shared/test/common/mocks/mock_deferred_deleter.h"

#include "gtest/gtest.h"

using namespace NEO;

namespace NEO {
extern ApiSpecificConfig::ApiType apiTypeForUlts;
}

TEST(deferredDeleterHelper, DeferredDeleterIsDisabledWhenCheckIFDeferrDeleterIsEnabledThenCorrectValueReturned) {
    DebugManagerStateRestore dbgRestore;
    debugManager.flags.EnableDeferredDeleter.set(0);
    EXPECT_FALSE(isDeferredDeleterEnabled());
}
TEST(deferredDeleterHelper, DeferredDeleterIsEnabledWhenCheckIFDeferrDeleterIsEnabledThenCorrectValueReturned) {
    DebugManagerStateRestore dbgRestore;
    debugManager.flags.EnableDeferredDeleter.set(1);
    EXPECT_TRUE(isDeferredDeleterEnabled());
}
TEST(deferredDeleterHelper, givenDefaultDebugFlagAndOpenClApiWhenCheckIfDeferredDeleterIsEnabledThenTrueIsReturned) {
    DebugManagerStateRestore dbgRestore;
    VariableBackup<ApiSpecificConfig::ApiType> apiTypeBackup(&apiTypeForUlts, ApiSpecificConfig::OCL);
    debugManager.flags.EnableDeferredDeleter.set(-1);
    EXPECT_TRUE(isDeferredDeleterEnabled());
}

TEST(deferredDeleterHelper, givenDefaultDebugFlagAndLevelZeroApiWhenCheckIfDeferredDeleterIsEnabledThenFalseIsReturned) {
    DebugManagerStateRestore dbgRestore;
    VariableBackup<ApiSpecificConfig::ApiType> apiTypeBackup(&apiTypeForUlts, ApiSpecificConfig::L0);
    debugManager.flags.EnableDeferredDeleter.set(-1);
    EXPECT_FALSE(isDeferredDeleterEnabled());
}

TEST(deferredDeleterHelper, givenDeferredDeleterEnabledByDebugFlagAndLevelZeroApiWhenCheckIfDeferredDeleterIsEnabledThenTrueIsReturned) {
    DebugManagerStateRestore dbgRestore;
    VariableBackup<ApiSpecificConfig::ApiType> apiTypeBackup(&apiTypeForUlts, ApiSpecificConfig::L0);
    debugManager.flags.EnableDeferredDeleter.set(1);
    EXPECT_TRUE(isDeferredDeleterEnabled());
}

TEST(DeferredDeleter, GivenNoShouldStopWhenRunIsExecutingThenQueueIsProcessedInTheLoop) {
    MockDeferredDeleter deleter;

    deleter.stopAfter3loopsInRun = true;
    auto deletion = new MockDeferrableDeletion();
    deleter.DeferredDeleter::deferDeletion(deletion);

    MockDeferredDeleter::run(&deleter);
    EXPECT_EQ(3, deleter.shouldStopCalled);
}
