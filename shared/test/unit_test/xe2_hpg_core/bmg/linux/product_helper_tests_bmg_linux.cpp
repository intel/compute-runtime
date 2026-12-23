/*
 * Copyright (C) 2024-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/os_interface/os_interface.h"
#include "shared/source/xe2_hpg_core/hw_cmds_bmg.h"
#include "shared/source/xe2_hpg_core/hw_info_xe2_hpg_core.h"
#include "shared/test/common/helpers/default_hw_info.h"
#include "shared/test/common/helpers/gtest_helpers.h"
#include "shared/test/common/os_interface/linux/drm_mock_extended.h"
#include "shared/test/unit_test/os_interface/linux/product_helper_linux_tests.h"

#include "per_product_test_definitions.h"

using namespace NEO;

struct BmgProductHelperLinux : ProductHelperTestLinux {
    void SetUp() override {
        ProductHelperTestLinux::SetUp();

        drm = new DrmMockExtended(*executionEnvironment->rootDeviceEnvironments[0]);
        osInterface->setDriverModel(std::unique_ptr<DriverModel>(drm));
    }
};

BMGTEST_F(BmgProductHelperLinux, givenProductHelperWhenOverrideDirectSubmissionTimeoutsThenTimeoutsAreNotChanged) {
    uint64_t timeoutUs{5000};
    productHelper->overrideDirectSubmissionTimeouts(timeoutUs);
    EXPECT_EQ(5000ull, timeoutUs);
}

BMGTEST_F(BmgProductHelperLinux, WhenConfiguringHwInfoThenZeroIsReturned) {

    int ret = productHelper->configureHwInfoDrm(&pInHwInfo, &outHwInfo, getRootDeviceEnvironment());
    EXPECT_EQ(0, ret);
}

BMGTEST_F(BmgProductHelperLinux, given57bAddressSpaceWhenConfiguringHwInfoThenSetFtrFlag) {

    outHwInfo.featureTable.flags.ftr57bGPUAddressing = false;
    outHwInfo.platform.eRenderCoreFamily = defaultHwInfo->platform.eRenderCoreFamily;

    outHwInfo.capabilityTable.gpuAddressSpace = maxNBitValue(48);

    int ret = productHelper->configureHardwareCustom(&outHwInfo, osInterface);
    EXPECT_EQ(0, ret);
    EXPECT_FALSE(outHwInfo.featureTable.flags.ftr57bGPUAddressing);

    outHwInfo.capabilityTable.gpuAddressSpace = maxNBitValue(57);
    ret = productHelper->configureHardwareCustom(&outHwInfo, osInterface);
    EXPECT_EQ(0, ret);
    EXPECT_TRUE(outHwInfo.featureTable.flags.ftr57bGPUAddressing);
}

BMGTEST_F(BmgProductHelperLinux, givenProductHelperWhenAskedIfPatIndexProgrammingSupportedThenReturnTrue) {
    EXPECT_TRUE(productHelper->isVmBindPatIndexProgrammingSupported());
}

BMGTEST_F(BmgProductHelperLinux, givenProductHelperWhenAskedIfIsTlbFlushRequiredThenFalseIsReturned) {
    EXPECT_FALSE(productHelper->isTlbFlushRequired());
}

BMGTEST_F(BmgProductHelperLinux, givenProductHelperWhenAskedIsPageFaultSupportedThenReturnFalse) {
    EXPECT_FALSE(productHelper->isPageFaultSupported());
}

BMGTEST_F(BmgProductHelperLinux, givenProductHelperWhenAskedUseSharedSystemUsmThenReturnCorrectValue) {
    EXPECT_TRUE(productHelper->useSharedSystemUsm());
}

BMGTEST_F(BmgProductHelperLinux, WhenGtIsSetupThenGtSystemInfoIsCorrect) {
    auto executionEnvironment = std::make_unique<ExecutionEnvironment>();
    executionEnvironment->prepareRootDeviceEnvironments(1);
    executionEnvironment->rootDeviceEnvironments[0]->setHwInfoAndInitHelpers(defaultHwInfo.get());
    executionEnvironment->rootDeviceEnvironments[0]->initGmm();

    DrmMock drm(*executionEnvironment->rootDeviceEnvironments[0]);
    DeviceDescriptor device = {0, IGFX_BMG};
    drm.overrideDeviceDescriptor = &device;

    int ret = drm.setupHardwareInfo(0, false);

    const auto &gtSystemInfo = executionEnvironment->rootDeviceEnvironments[0]->getHardwareInfo()->gtSystemInfo;

    EXPECT_EQ(ret, 0);
    EXPECT_GT(gtSystemInfo.EUCount, 0u);
    EXPECT_GT(gtSystemInfo.ThreadCount, 0u);
    EXPECT_GT(gtSystemInfo.SliceCount, 0u);
    EXPECT_GT(gtSystemInfo.SubSliceCount, 0u);
    EXPECT_GT(gtSystemInfo.DualSubSliceCount, 0u);
    EXPECT_GT_VAL(gtSystemInfo.L3CacheSizeInKb, 0u);
    EXPECT_EQ(gtSystemInfo.CsrSizeInMb, 0u);
    EXPECT_TRUE(gtSystemInfo.IsDynamicallyPopulated);
    EXPECT_GT(gtSystemInfo.DualSubSliceCount, 0u);
    EXPECT_GT(gtSystemInfo.MaxDualSubSlicesSupported, 0u);
}

BMGTEST_F(BmgProductHelperLinux, givenProductHelperWhenCallDeferMOCSToPatOnWSLThenTrueIsReturned) {
    const auto &productHelper = getHelper<ProductHelper>();
    EXPECT_TRUE(productHelper.deferMOCSToPatIndex(true));
}

BMGTEST_F(BmgProductHelperLinux, givenPublicSkuDeviceIdWhenGetDeviceMemoryMaxClkRateIsCalledThenReturnSpecValue) {
    pInHwInfo.platform.usDeviceID = 0xE209;
    EXPECT_EQ(19000u, productHelper->getDeviceMemoryMaxClkRate(pInHwInfo, nullptr, 0));

    pInHwInfo.platform.usDeviceID = 0xE20B;
    EXPECT_EQ(19000u, productHelper->getDeviceMemoryMaxClkRate(pInHwInfo, nullptr, 0));

    pInHwInfo.platform.usDeviceID = 0xE20C;
    EXPECT_EQ(19000u, productHelper->getDeviceMemoryMaxClkRate(pInHwInfo, nullptr, 0));

    pInHwInfo.platform.usDeviceID = 0xE211;
    EXPECT_EQ(19000u, productHelper->getDeviceMemoryMaxClkRate(pInHwInfo, nullptr, 0));

    pInHwInfo.platform.usDeviceID = 0xE212;
    EXPECT_EQ(14000u, productHelper->getDeviceMemoryMaxClkRate(pInHwInfo, nullptr, 0));

    pInHwInfo.platform.usDeviceID = 0xE223;
    EXPECT_EQ(19000u, productHelper->getDeviceMemoryMaxClkRate(pInHwInfo, nullptr, 0));
}

BMGTEST_F(BmgProductHelperLinux, givenPublicSkuDeviceIdWhenGetDeviceMemoryMaxBandWidthInBytesPerSecondIsCalledThenReturnPublicSpec) {
    pInHwInfo.platform.usDeviceID = 0xE209;
    EXPECT_EQ(456000000000u, productHelper->getDeviceMemoryMaxBandWidthInBytesPerSecond(pInHwInfo, nullptr, 0));

    pInHwInfo.platform.usDeviceID = 0xE20B;
    EXPECT_EQ(456000000000u, productHelper->getDeviceMemoryMaxBandWidthInBytesPerSecond(pInHwInfo, nullptr, 0));

    pInHwInfo.platform.usDeviceID = 0xE20C;
    EXPECT_EQ(380000000000u, productHelper->getDeviceMemoryMaxBandWidthInBytesPerSecond(pInHwInfo, nullptr, 0));

    pInHwInfo.platform.usDeviceID = 0xE211;
    EXPECT_EQ(456000000000u, productHelper->getDeviceMemoryMaxBandWidthInBytesPerSecond(pInHwInfo, nullptr, 0));

    pInHwInfo.platform.usDeviceID = 0xE212;
    EXPECT_EQ(224000000000u, productHelper->getDeviceMemoryMaxBandWidthInBytesPerSecond(pInHwInfo, nullptr, 0));

    pInHwInfo.platform.usDeviceID = 0xE223;
    EXPECT_EQ(608000000000u, productHelper->getDeviceMemoryMaxBandWidthInBytesPerSecond(pInHwInfo, nullptr, 0));
}
