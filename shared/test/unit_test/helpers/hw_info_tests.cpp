/*
 * Copyright (C) 2024-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/helpers/compiler_product_helper.h"
#include "shared/source/helpers/constants.h"
#include "shared/source/helpers/hw_info.h"
#include "shared/source/release_helpers/caps/caps_setup.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/helpers/default_hw_info.h"
#include "shared/test/common/test_macros/test.h"

using namespace NEO;

TEST(HwInfoTest, whenSettingDefaultFeatureTableAndWorkaroundTableThenProperFieldsAreSet) {
    HardwareInfo hwInfo{};
    FeatureTable expectedFeatureTable{};
    WorkaroundTable expectedWorkaroundTable{};

    hwInfo.caps.availableSemaphore64 = true;

    expectedFeatureTable.flags.ftrAstcHdr2D = true;
    expectedFeatureTable.flags.ftrAstcLdr2D = true;
    expectedFeatureTable.flags.ftrCCSNode = true;
    expectedFeatureTable.flags.ftrCCSRing = true;
    expectedFeatureTable.flags.ftrFbc = true;
    expectedFeatureTable.flags.ftrBlitterRing = true;
    expectedFeatureTable.flags.ftrGpGpuMidBatchPreempt = true;
    expectedFeatureTable.flags.ftrGpGpuThreadGroupLevelPreempt = true;
    expectedFeatureTable.flags.ftrHwSemaphore64 = true;
    expectedFeatureTable.flags.ftrIA32eGfxPTEs = true;
    expectedFeatureTable.flags.ftrL3IACoherency = true;
    expectedFeatureTable.flags.ftrLinearCCS = true;
    expectedFeatureTable.flags.ftrPPGTT = true;
    expectedFeatureTable.flags.ftrStandardMipTailFormat = true;
    expectedFeatureTable.flags.ftrTileMappedResource = true;
    expectedFeatureTable.flags.ftrTranslationTable = true;
    expectedFeatureTable.flags.ftrUserModeTranslationTable = true;

    expectedWorkaroundTable.flags.wa4kAlignUVOffsetNV12LinearSurface = true;

    setupDefaultFeatureTableAndWorkaroundTable(&hwInfo);

    EXPECT_EQ(expectedFeatureTable.asHash(), hwInfo.featureTable.asHash());
    EXPECT_EQ(expectedWorkaroundTable.asHash(), hwInfo.workaroundTable.asHash());
}

TEST(HwInfoTest, givenHwInfoWhenQueryNumSubSlicesPerSliceThenCorrectNumberIsReturned) {
    HardwareInfo hwInfo{};
    hwInfo.gtSystemInfo.SliceCount = 2;
    hwInfo.gtSystemInfo.SubSliceCount = 7;
    uint32_t expectedNumSubSlicesPerSlice = 4;
    EXPECT_EQ(getNumSubSlicesPerSlice(hwInfo), expectedNumSubSlicesPerSlice);
}

TEST(HwInfoTest, givenUseMaxSimdSizeToDeduceMaxWorkgroupSizeDisabledWhenGettingSimdSizeForMaxWorkGroupSizeThenMinimalSimdSizeIsReturned) {
    DebugManagerStateRestore restorer;
    debugManager.flags.UseMaxSimdSizeToDeduceMaxWorkgroupSize.set(false);
    HardwareInfo hwInfo{};
    hwInfo.caps.minimalSimdSize = 16u;
    EXPECT_EQ(16u, getSimdSizeForMaxWorkGroupSize(hwInfo));
}

TEST(HwInfoTest, givenUseMaxSimdSizeToDeduceMaxWorkgroupSizeEnabledWhenGettingSimdSizeForMaxWorkGroupSizeThenMaximalSimdSizeIsReturned) {
    DebugManagerStateRestore restorer;
    debugManager.flags.UseMaxSimdSizeToDeduceMaxWorkgroupSize.set(true);
    HardwareInfo hwInfo{};
    hwInfo.caps.minimalSimdSize = 16u;
    EXPECT_EQ(CommonConstants::maximalSimdSize, getSimdSizeForMaxWorkGroupSize(hwInfo));
}

TEST(HwInfoTest, whenGettingHwInfoForUnspecifiedPlatformStringThenSuccessIsReturned) {
    HardwareInfo hwInfo{};
    const HardwareInfo *pHwInfo = &hwInfo;
    std::string unspecifiedPlatform = debugManager.flags.ProductFamilyOverride.get();
    EXPECT_TRUE(getHwInfoForPlatformString(unspecifiedPlatform, pHwInfo));
    EXPECT_EQ(pHwInfo, &hwInfo);
}

TEST(HwInfoTest, whenGettingHwInfoForUnknownPlatformStringThenFailureIsReturned) {
    HardwareInfo hwInfo{};
    const HardwareInfo *pHwInfo = &hwInfo;
    std::string invalidPlatformString = "invalid";
    EXPECT_FALSE(getHwInfoForPlatformString(invalidPlatformString, pHwInfo));
}

TEST(HwInfoTest, givenLegacyAbbreviationsWhenResolvingProductAbbreviationThenOnlyLegacyAbbreviationIsTranslated) {
    constexpr std::array<std::pair<std::string_view, std::string_view>, 1> legacyAbbreviations{{{"oldname", "newname"}}};
    EXPECT_EQ(std::string_view{"newname"}, resolveLegacyProductAbbreviation("oldname", legacyAbbreviations));
    EXPECT_EQ(std::string_view{"newname"}, resolveLegacyProductAbbreviation("newname", legacyAbbreviations));
    EXPECT_EQ(std::string_view{"other"}, resolveLegacyProductAbbreviation("other", legacyAbbreviations));
}

TEST(HwInfoTest, whenResolvingProductAbbreviationThenNoAbbreviationIsTranslated) {
    for (int productId = 0; productId < NEO::maxProductEnumValue; productId++) {
        if (hardwarePrefix[productId] != nullptr) {
            EXPECT_EQ(std::string_view{hardwarePrefix[productId]}, resolveLegacyProductAbbreviation(hardwarePrefix[productId]));
        }
    }
}

TEST(HwInfoTest, whenApplyDebugOverrideCalledThenDebugVariablesAreApplied) {
    DebugManagerStateRestore debugRestorer;
    debugManager.flags.OverrideNumThreadsPerEu.set(123);

    HardwareInfo hwInfo{};
    hwInfo.gtSystemInfo.EUCount = 2;

    applyDebugOverrides(hwInfo);
    EXPECT_EQ(hwInfo.gtSystemInfo.NumThreadsPerEu, 123u);
    EXPECT_EQ(hwInfo.gtSystemInfo.ThreadCount, hwInfo.gtSystemInfo.EUCount * 123u);
}

TEST(HwInfoTest, whenSetupHardwareInfoForDefaultProductThenCapsAreInitializedFromLookup) {
    HardwareInfo hwInfo = *defaultHwInfo;

    auto expectedCaps = resolveCaps(hwInfo.ipVersion);

    if (expectedCaps.has_value()) {
        hwInfo.caps = {};
        hwInfo.caps.dotProductAccumulateSystolicSupported = !expectedCaps->dotProductAccumulateSystolicSupported;
        hardwareInfoSetup[hwInfo.platform.eProductFamily](&hwInfo, false);

        EXPECT_EQ(expectedCaps->dotProductAccumulateSystolicSupported, hwInfo.caps.dotProductAccumulateSystolicSupported);
    }
}
