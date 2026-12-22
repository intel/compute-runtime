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
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/mocks/mock_product_helper.h"

#include "gtest/gtest.h"

using namespace NEO;

TEST(CacheSettingsHelperCoherencyTests, givenCoherentSystemMemoryWhenSelectingGmmUsageThenPreserveSafeUsageAndUseAppTransientCoherentPatIfRequired) {
    DebugManagerStateRestore restore;
    MockProductHelper productHelper;
    HardwareInfo hwInfo{};
    productHelper.isL3FlushAfterPostSyncSupportedResult = true;

    EXPECT_EQ(GmmResourceUsageType::oclSystemMemoryBuffer,
              CacheSettingsHelper::getGmmUsageTypeForCoherentSystemMemory(GmmResourceUsageType::oclSystemMemoryBuffer, productHelper, hwInfo));
    EXPECT_EQ(GmmResourceUsageType::hwContext,
              CacheSettingsHelper::getGmmUsageTypeForCoherentSystemMemory(GmmResourceUsageType::hwContext, productHelper, hwInfo));
    EXPECT_EQ(GmmResourceUsageType::fineGrainedCoherent,
              CacheSettingsHelper::getGmmUsageTypeForCoherentSystemMemory(GmmResourceUsageType::fineGrainedCoherent, productHelper, hwInfo));
    EXPECT_EQ(GmmResourceUsageType::fineGrainedCoherent,
              CacheSettingsHelper::getGmmUsageTypeForCoherentSystemMemory(GmmResourceUsageType::oclBuffer, productHelper, hwInfo));

    hwInfo.caps.appTransientCoherentPatRequired = true;
    EXPECT_EQ(GmmResourceUsageType::oclSystemMemoryBuffer,
              CacheSettingsHelper::getGmmUsageTypeForCoherentSystemMemory(GmmResourceUsageType::fineGrainedCoherent, productHelper, hwInfo));
}

TEST(CacheSettingsHelperCoherencyTests, givenNoL3FlushAfterPostSyncSupportWhenSelectingGmmUsageForCoherentSystemMemoryThenPreservePreferredUsage) {
    MockProductHelper productHelper;
    HardwareInfo hwInfo{};
    productHelper.isL3FlushAfterPostSyncSupportedResult = false;

    EXPECT_EQ(GmmResourceUsageType::oclBuffer,
              CacheSettingsHelper::getGmmUsageTypeForCoherentSystemMemory(GmmResourceUsageType::oclBuffer, productHelper, hwInfo));
}

TEST(CacheSettingsHelperCoherencyTests, givenMisalignedUserPtrDestinationWhenSelectingGmmUsageThenUse2WayCoherencyOrUncachedIfOnlyAppTransientPatIsAvailable) {
    DebugManagerStateRestore restore;
    HardwareInfo hwInfo{};
    hwInfo.caps.misalignedUserPtr2WayCoherent = true;

    const auto userPtr = reinterpret_cast<const void *>(0x1001);
    constexpr size_t size = 13u;

    EXPECT_EQ(GmmResourceUsageType::hwContext,
              CacheSettingsHelper::getGmmUsageTypeForUserPtr(true, userPtr, size, hwInfo));

    hwInfo.caps.appTransientCoherentPatRequired = true;
    EXPECT_EQ(GmmResourceUsageType::oclSystemMemoryBufferCachelineMisaligned,
              CacheSettingsHelper::getGmmUsageTypeForUserPtr(true, userPtr, size, hwInfo));
}

TEST(CacheSettingsHelperCoherencyTests, givenCachelineMisalignedUserPtrWhenSelectingGmmUsageThenUse2WayCoherencyIfSupportedOrUncachedIfOnlyAppTransientPatIsAvailable) {
    DebugManagerStateRestore restore;
    HardwareInfo hwInfoWith2WayCoherency{};
    hwInfoWith2WayCoherency.caps.misalignedUserPtr2WayCoherent = true;
    HardwareInfo hwInfoWithout2WayCoherency{};

    EXPECT_EQ(GmmResourceUsageType::hwContext, CacheSettingsHelper::getGmmUsageTypeForCachelineMisalignedUserPtr(hwInfoWith2WayCoherency));
    EXPECT_EQ(GmmResourceUsageType::oclSystemMemoryBuffer, CacheSettingsHelper::getGmmUsageTypeForCachelineMisalignedUserPtr(hwInfoWithout2WayCoherency));

    hwInfoWith2WayCoherency.caps.appTransientCoherentPatRequired = true;
    hwInfoWithout2WayCoherency.caps.appTransientCoherentPatRequired = true;
    EXPECT_EQ(GmmResourceUsageType::oclSystemMemoryBufferCachelineMisaligned, CacheSettingsHelper::getGmmUsageTypeForCachelineMisalignedUserPtr(hwInfoWith2WayCoherency));
    EXPECT_EQ(GmmResourceUsageType::oclSystemMemoryBufferCachelineMisaligned, CacheSettingsHelper::getGmmUsageTypeForCachelineMisalignedUserPtr(hwInfoWithout2WayCoherency));

    debugManager.flags.Disable2WayCoherencyOverride.set(true);
    EXPECT_EQ(GmmResourceUsageType::oclSystemMemoryBuffer, CacheSettingsHelper::getGmmUsageTypeForCachelineMisalignedUserPtr(hwInfoWith2WayCoherency));
    hwInfoWith2WayCoherency.caps.appTransientCoherentPatRequired = false;
    EXPECT_EQ(GmmResourceUsageType::oclSystemMemoryBuffer, CacheSettingsHelper::getGmmUsageTypeForCachelineMisalignedUserPtr(hwInfoWith2WayCoherency));
}

TEST(CacheSettingsHelperCoherencyTests, givenOnlyAppTransientPatAvailableWhenUserPtrIsNotMisalignedDestinationThenUseAppTransientUsage) {
    DebugManagerStateRestore restore;
    HardwareInfo hwInfo{};
    hwInfo.caps.appTransientCoherentPatRequired = true;

    const auto misalignedPtr = reinterpret_cast<const void *>(0x1001);
    const auto alignedPtr = reinterpret_cast<const void *>(MemoryConstants::cacheLineSize);

    EXPECT_EQ(GmmResourceUsageType::oclSystemMemoryBuffer,
              CacheSettingsHelper::getGmmUsageTypeForUserPtr(false, misalignedPtr, 13u, hwInfo));
    EXPECT_EQ(GmmResourceUsageType::oclSystemMemoryBuffer,
              CacheSettingsHelper::getGmmUsageTypeForUserPtr(true, alignedPtr, MemoryConstants::cacheLineSize, hwInfo));

    debugManager.flags.Disable2WayCoherencyOverride.set(true);
    EXPECT_EQ(GmmResourceUsageType::oclSystemMemoryBuffer,
              CacheSettingsHelper::getGmmUsageTypeForUserPtr(true, misalignedPtr, 13u, hwInfo));
}

TEST(CacheSettingsHelperCoherencyTests, givenCacheLineAlignedUserPtrWhenSelectingGmmUsageThenDoNotUse2WayCoherency) {
    DebugManagerStateRestore restore;
    HardwareInfo hwInfo{};
    hwInfo.caps.misalignedUserPtr2WayCoherent = true;

    const auto userPtr = reinterpret_cast<const void *>(MemoryConstants::cacheLineSize);
    constexpr size_t size = MemoryConstants::cacheLineSize;

    EXPECT_EQ(GmmResourceUsageType::oclSystemMemoryBuffer,
              CacheSettingsHelper::getGmmUsageTypeForUserPtr(true, userPtr, size, hwInfo));
}

TEST(CacheSettingsHelperCoherencyTests, givenSharedSystemMemoryWhenSelectingGmmUsageThenUse2WayCoherencyUnlessDisabledOrAppTransientPatIsRequired) {
    DebugManagerStateRestore restore;
    HardwareInfo hwInfo{};

    EXPECT_EQ(GmmResourceUsageType::fineGrainedCoherent, CacheSettingsHelper::getGmmUsageTypeForSharedSystemMemory(hwInfo));

    hwInfo.caps.appTransientCoherentPatRequired = true;
    EXPECT_EQ(GmmResourceUsageType::oclSystemMemoryBuffer, CacheSettingsHelper::getGmmUsageTypeForSharedSystemMemory(hwInfo));

    hwInfo.caps.appTransientCoherentPatRequired = false;
    debugManager.flags.Disable2WayCoherencyOverride.set(true);
    EXPECT_EQ(GmmResourceUsageType::oclSystemMemoryBuffer, CacheSettingsHelper::getGmmUsageTypeForSharedSystemMemory(hwInfo));
}

TEST(CacheSettingsHelperCoherencyTests, givenAppTransientCoherentPatCapWhenCheckingRequirementThenCapIsReturnedUnlessDebugFlagOverridesIt) {
    DebugManagerStateRestore restore;
    HardwareInfo hwInfo{};

    EXPECT_FALSE(CacheSettingsHelper::isAppTransientCoherentPatRequired(hwInfo));
    hwInfo.caps.appTransientCoherentPatRequired = true;
    EXPECT_TRUE(CacheSettingsHelper::isAppTransientCoherentPatRequired(hwInfo));

    debugManager.flags.EnableOverrideToPat19ForSystemMemory.set(0);
    EXPECT_FALSE(CacheSettingsHelper::isAppTransientCoherentPatRequired(hwInfo));

    hwInfo.caps.appTransientCoherentPatRequired = false;
    debugManager.flags.EnableOverrideToPat19ForSystemMemory.set(1);
    EXPECT_TRUE(CacheSettingsHelper::isAppTransientCoherentPatRequired(hwInfo));
}
