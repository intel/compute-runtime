/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/gmm_helper/cache_settings_helper.h"
#include "shared/source/gmm_helper/gmm_resource_usage_type.h"
#include "shared/source/helpers/constants.h"
#include "shared/source/helpers/hw_info.h"
#include "shared/source/release_helpers/release_helper/release_helper.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/helpers/default_hw_info.h"
#include "shared/test/common/mocks/mock_product_helper.h"
#include "shared/test/common/mocks/mock_release_helper.h"
#include "shared/test/common/test_macros/hw_test.h"

#include "gtest/gtest.h"

using namespace NEO;

using ReleaseHelperPatIndexXe3pTests = ::testing::Test;

HWTEST2_F(ReleaseHelperPatIndexXe3pTests, givenSystemMemoryPatOverrideWhenDebugFlagIsSetThenSelectDisabledOrForcedPat, IsAtLeastXe3pCore) {
    DebugManagerStateRestore restore;
    auto releaseHelper = ReleaseHelper::create(defaultHwInfo->ipVersion);
    ASSERT_NE(nullptr, releaseHelper);
    constexpr uint64_t patIndex = 5u;

    debugManager.flags.EnableOverrideToPat19ForSystemMemory.set(0);
    EXPECT_EQ(patIndex, releaseHelper->overrideSystemMemoryPatIndex(patIndex));

    debugManager.flags.EnableOverrideToPat19ForSystemMemory.set(1);
    EXPECT_EQ(19u, releaseHelper->overrideSystemMemoryPatIndex(patIndex));
}

TEST(ReleaseHelperPatIndexTests, givenCoherentSystemMemoryWhenSelectingGmmUsageThenPreserveSafeUsageAndUseAppTransientCoherentPatIfRequired) {
    DebugManagerStateRestore restore;
    MockProductHelper productHelper;
    MockReleaseHelper releaseHelper;
    productHelper.isL3FlushAfterPostSyncSupportedResult = true;

    releaseHelper.isAppTransientCoherentPatRequiredResult = false;
    EXPECT_EQ(GmmResourceUsageType::oclSystemMemoryBuffer,
              CacheSettingsHelper::getGmmUsageTypeForCoherentSystemMemory(GmmResourceUsageType::oclSystemMemoryBuffer, productHelper, releaseHelper));
    EXPECT_EQ(GmmResourceUsageType::hwContext,
              CacheSettingsHelper::getGmmUsageTypeForCoherentSystemMemory(GmmResourceUsageType::hwContext, productHelper, releaseHelper));
    EXPECT_EQ(GmmResourceUsageType::fineGrainedCoherent,
              CacheSettingsHelper::getGmmUsageTypeForCoherentSystemMemory(GmmResourceUsageType::fineGrainedCoherent, productHelper, releaseHelper));
    EXPECT_EQ(GmmResourceUsageType::fineGrainedCoherent,
              CacheSettingsHelper::getGmmUsageTypeForCoherentSystemMemory(GmmResourceUsageType::oclBuffer, productHelper, releaseHelper));

    releaseHelper.isAppTransientCoherentPatRequiredResult = true;
    EXPECT_EQ(GmmResourceUsageType::oclSystemMemoryBuffer,
              CacheSettingsHelper::getGmmUsageTypeForCoherentSystemMemory(GmmResourceUsageType::fineGrainedCoherent, productHelper, releaseHelper));
}

TEST(ReleaseHelperPatIndexTests, givenNoL3FlushAfterPostSyncSupportWhenSelectingGmmUsageForCoherentSystemMemoryThenPreservePreferredUsage) {
    MockProductHelper productHelper;
    MockReleaseHelper releaseHelper;
    productHelper.isL3FlushAfterPostSyncSupportedResult = false;

    EXPECT_EQ(GmmResourceUsageType::oclBuffer,
              CacheSettingsHelper::getGmmUsageTypeForCoherentSystemMemory(GmmResourceUsageType::oclBuffer, productHelper, releaseHelper));
}

TEST(ReleaseHelperPatIndexTests, givenMisalignedUserPtrDestinationWhenSelectingGmmUsageThenUse2WayCoherencyOrUncachedIfOnlyAppTransientPatIsAvailable) {
    DebugManagerStateRestore restore;
    HardwareInfo hwInfo{};
    hwInfo.caps.misalignedUserPtr2WayCoherent = true;
    MockReleaseHelper releaseHelper;

    const auto userPtr = reinterpret_cast<const void *>(0x1001);
    constexpr size_t size = 13u;

    releaseHelper.isAppTransientCoherentPatRequiredResult = false;
    EXPECT_EQ(GmmResourceUsageType::hwContext,
              CacheSettingsHelper::getGmmUsageTypeForUserPtr(true, userPtr, size, hwInfo, releaseHelper));

    releaseHelper.isAppTransientCoherentPatRequiredResult = true;
    EXPECT_EQ(GmmResourceUsageType::oclSystemMemoryBufferCachelineMisaligned,
              CacheSettingsHelper::getGmmUsageTypeForUserPtr(true, userPtr, size, hwInfo, releaseHelper));
}

TEST(ReleaseHelperPatIndexTests, givenCachelineMisalignedUserPtrWhenSelectingGmmUsageThenUse2WayCoherencyIfSupportedOrUncachedIfOnlyAppTransientPatIsAvailable) {
    DebugManagerStateRestore restore;
    HardwareInfo hwInfoWith2WayCoherency{};
    hwInfoWith2WayCoherency.caps.misalignedUserPtr2WayCoherent = true;
    HardwareInfo hwInfoWithout2WayCoherency{};
    MockReleaseHelper releaseHelper;

    releaseHelper.isAppTransientCoherentPatRequiredResult = false;
    EXPECT_EQ(GmmResourceUsageType::hwContext, CacheSettingsHelper::getGmmUsageTypeForCachelineMisalignedUserPtr(hwInfoWith2WayCoherency, releaseHelper));
    EXPECT_EQ(GmmResourceUsageType::oclSystemMemoryBuffer, CacheSettingsHelper::getGmmUsageTypeForCachelineMisalignedUserPtr(hwInfoWithout2WayCoherency, releaseHelper));

    releaseHelper.isAppTransientCoherentPatRequiredResult = true;
    EXPECT_EQ(GmmResourceUsageType::oclSystemMemoryBufferCachelineMisaligned, CacheSettingsHelper::getGmmUsageTypeForCachelineMisalignedUserPtr(hwInfoWith2WayCoherency, releaseHelper));
    EXPECT_EQ(GmmResourceUsageType::oclSystemMemoryBufferCachelineMisaligned, CacheSettingsHelper::getGmmUsageTypeForCachelineMisalignedUserPtr(hwInfoWithout2WayCoherency, releaseHelper));

    debugManager.flags.Disable2WayCoherencyOverride.set(true);
    EXPECT_EQ(GmmResourceUsageType::oclSystemMemoryBuffer, CacheSettingsHelper::getGmmUsageTypeForCachelineMisalignedUserPtr(hwInfoWith2WayCoherency, releaseHelper));
    releaseHelper.isAppTransientCoherentPatRequiredResult = false;
    EXPECT_EQ(GmmResourceUsageType::oclSystemMemoryBuffer, CacheSettingsHelper::getGmmUsageTypeForCachelineMisalignedUserPtr(hwInfoWith2WayCoherency, releaseHelper));
}

TEST(ReleaseHelperPatIndexTests, givenOnlyAppTransientPatAvailableWhenUserPtrIsNotMisalignedDestinationThenUseAppTransientUsage) {
    DebugManagerStateRestore restore;
    HardwareInfo hwInfo{};
    MockReleaseHelper releaseHelper;
    releaseHelper.isAppTransientCoherentPatRequiredResult = true;

    const auto misalignedPtr = reinterpret_cast<const void *>(0x1001);
    const auto alignedPtr = reinterpret_cast<const void *>(MemoryConstants::cacheLineSize);

    EXPECT_EQ(GmmResourceUsageType::oclSystemMemoryBuffer,
              CacheSettingsHelper::getGmmUsageTypeForUserPtr(false, misalignedPtr, 13u, hwInfo, releaseHelper));
    EXPECT_EQ(GmmResourceUsageType::oclSystemMemoryBuffer,
              CacheSettingsHelper::getGmmUsageTypeForUserPtr(true, alignedPtr, MemoryConstants::cacheLineSize, hwInfo, releaseHelper));

    debugManager.flags.Disable2WayCoherencyOverride.set(true);
    EXPECT_EQ(GmmResourceUsageType::oclSystemMemoryBuffer,
              CacheSettingsHelper::getGmmUsageTypeForUserPtr(true, misalignedPtr, 13u, hwInfo, releaseHelper));
}

TEST(ReleaseHelperPatIndexTests, givenCacheLineAlignedUserPtrWhenSelectingGmmUsageThenDoNotUse2WayCoherency) {
    DebugManagerStateRestore restore;
    HardwareInfo hwInfo{};
    hwInfo.caps.misalignedUserPtr2WayCoherent = true;
    MockReleaseHelper releaseHelper;
    releaseHelper.isAppTransientCoherentPatRequiredResult = false;

    const auto userPtr = reinterpret_cast<const void *>(MemoryConstants::cacheLineSize);
    constexpr size_t size = MemoryConstants::cacheLineSize;

    EXPECT_EQ(GmmResourceUsageType::oclSystemMemoryBuffer,
              CacheSettingsHelper::getGmmUsageTypeForUserPtr(true, userPtr, size, hwInfo, releaseHelper));
}
