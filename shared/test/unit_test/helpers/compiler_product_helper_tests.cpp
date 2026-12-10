/*
 * Copyright (C) 2021-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/compiler_interface/compiler_options.h"
#include "shared/source/helpers/bit_helpers.h"
#include "shared/source/helpers/compiler_product_helper.h"
#include "shared/source/kernel/kernel_properties.h"
#include "shared/source/os_interface/product_helper.h"
#include "shared/test/common/fixtures/device_fixture.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/helpers/gtest_helpers.h"
#include "shared/test/common/helpers/unit_test_helper.h"
#include "shared/test/common/mocks/mock_device.h"
#include "shared/test/common/test_macros/heapless_matchers.h"
#include "shared/test/common/test_macros/hw_test.h"

using namespace NEO;

using CompilerProductHelperFixture = Test<DeviceFixture>;

TEST_F(CompilerProductHelperFixture, givenIpVersionOverrideExposedToTheApplicationWhenGettingExposedHwIpVersionThenOverrideIsReturnedOtherwiseHwIpVersion) {
    auto &compilerProductHelper = pDevice->getCompilerProductHelper();
    HardwareInfo hwInfo = pDevice->getHardwareInfo();
    hwInfo.ipVersionOverrideExposedToTheApplication.value = 0;
    EXPECT_EQ(compilerProductHelper.getHwIpVersion(hwInfo), compilerProductHelper.getExposedHwIpVersion(hwInfo));

    hwInfo.ipVersionOverrideExposedToTheApplication.value = compilerProductHelper.getHwIpVersion(hwInfo) + 1;
    EXPECT_EQ(hwInfo.ipVersionOverrideExposedToTheApplication.value, compilerProductHelper.getExposedHwIpVersion(hwInfo));
}

TEST(CompilerProductHelperTest, givenFp64CapabilitiesWhenGettingFp64SupportThenNativeIsPreferredOverEmulation) {
    DebugManagerStateRestore restorer;
    HardwareInfo hwInfo = *defaultHwInfo;
    hwInfo.capabilityTable.ftrSupportsFP64 = true;
    hwInfo.capabilityTable.ftrSupportsFP64Emulation = true;
    debugManager.flags.NEO_FP64_EMULATION.set(true);
    EXPECT_EQ(Fp64Support::native, CompilerProductHelper::getFp64Support(hwInfo));

    hwInfo.capabilityTable.ftrSupportsFP64 = false;
    EXPECT_EQ(Fp64Support::emulated, CompilerProductHelper::getFp64Support(hwInfo));

    debugManager.flags.NEO_FP64_EMULATION.set(false);
    EXPECT_EQ(Fp64Support::none, CompilerProductHelper::getFp64Support(hwInfo));

    debugManager.flags.NEO_FP64_EMULATION.set(true);
    hwInfo.capabilityTable.ftrSupportsFP64Emulation = false;
    EXPECT_EQ(Fp64Support::none, CompilerProductHelper::getFp64Support(hwInfo));
}

TEST(CompilerProductHelperTest, givenOverrideDefaultFp64SettingsWhenGettingFp64SupportThenOverrideTakesPrecedenceOverHwCapabilities) {
    DebugManagerStateRestore restorer;
    HardwareInfo hwInfo = *defaultHwInfo;
    hwInfo.capabilityTable.ftrSupportsFP64 = false;
    hwInfo.capabilityTable.ftrSupportsFP64Emulation = false;
    debugManager.flags.OverrideDefaultFP64Settings.set(1);
    EXPECT_EQ(Fp64Support::native, CompilerProductHelper::getFp64Support(hwInfo));

    hwInfo.capabilityTable.ftrSupportsFP64 = true;
    debugManager.flags.OverrideDefaultFP64Settings.set(0);
    EXPECT_EQ(Fp64Support::none, CompilerProductHelper::getFp64Support(hwInfo));

    hwInfo.capabilityTable.ftrSupportsFP64 = false;
    hwInfo.capabilityTable.ftrSupportsFP64Emulation = true;
    debugManager.flags.NEO_FP64_EMULATION.set(true);
    EXPECT_EQ(Fp64Support::none, CompilerProductHelper::getFp64Support(hwInfo));
}

TEST(CompilerProductHelperTest, GivenIgcLibraryNameDebugKeyWhenQueryingForCustomIgcLibraryNameThenDebugKeyValueisReturned) {
    DebugManagerStateRestore restorer;

    debugManager.flags.IgcLibraryName.set("my_custom_igc.so");
    auto compilerProductHelper = CompilerProductHelper::create(defaultHwInfo->platform.eProductFamily);
    EXPECT_STREQ("my_custom_igc.so", compilerProductHelper->getCustomIgcLibraryName());
}

TEST(CompilerProductHelperTest, WhenCompilerProductHelperCreateIsCalledWithUnknownProductThenNullptrIsReturned) {
    EXPECT_EQ(nullptr, CompilerProductHelper::create(IGFX_UNKNOWN));
}

HWTEST2_F(CompilerProductHelperFixture, GivenProductBeforeXeHpcWhenIsForceToStatelessRequiredThenFalseIsReturned, IsAtMostXeHpgCore) {
    auto &compilerProductHelper = getHelper<CompilerProductHelper>();
    EXPECT_FALSE(compilerProductHelper.isForceToStatelessRequired());
}

HWTEST2_F(CompilerProductHelperFixture, GivenXeHpcAndLaterWhenIsForceToStatelessRequiredThenCorrectResultIsReturned, IsAtLeastXeHpcCore) {
    DebugManagerStateRestore restorer;
    auto &compilerProductHelper = pDevice->getCompilerProductHelper();
    EXPECT_TRUE(compilerProductHelper.isForceToStatelessRequired());

    debugManager.flags.DisableForceToStateless.set(false);
    EXPECT_TRUE(compilerProductHelper.isForceToStatelessRequired());

    debugManager.flags.DisableForceToStateless.set(true);
    EXPECT_FALSE(compilerProductHelper.isForceToStatelessRequired());
}

HWTEST2_F(CompilerProductHelperFixture, GivenXeHpAndLaterThenCreateBufferWithPropertiesIsSupported, IsAtLeastXeCore) {
    auto &compilerProductHelper = pDevice->getCompilerProductHelper();

    EXPECT_TRUE(compilerProductHelper.isCreateBufferWithPropertiesSupported());
}

HWTEST2_F(CompilerProductHelperFixture, GivenPreXeHpThenCreateBufferWithPropertiesIsNotSupported, IsGen12LP) {
    auto &compilerProductHelper = pDevice->getCompilerProductHelper();

    EXPECT_FALSE(compilerProductHelper.isCreateBufferWithPropertiesSupported());
}

HWTEST2_F(CompilerProductHelperFixture, GivenXeHpcAndLaterThenSubgroupNamedBarrierIsSupported, IsAtLeastXeHpcCore) {
    auto &compilerProductHelper = pDevice->getCompilerProductHelper();

    EXPECT_TRUE(compilerProductHelper.isSubgroupNamedBarrierSupported());
}

HWTEST2_F(CompilerProductHelperFixture, GivenPreXeHpcThenSubgroupNamedBarrierIsNotSupported, IsAtMostXeHpgCore) {
    auto &compilerProductHelper = pDevice->getCompilerProductHelper();

    EXPECT_FALSE(compilerProductHelper.isSubgroupNamedBarrierSupported());
}

HWTEST2_F(CompilerProductHelperFixture, GivenXeHpcAndLaterThenSubgroupExtendedBlockReadIsSupported, IsWithinXeHpcCoreAndXe3pCore) {
    auto &compilerProductHelper = pDevice->getCompilerProductHelper();

    EXPECT_TRUE(compilerProductHelper.isSubgroupExtendedBlockReadSupported());
}

HWTEST2_F(CompilerProductHelperFixture, GivenPreXeHpcThenSubgroupExtendedBlockReadIsNotSupported, IsAtMostXeHpgCore) {
    auto &compilerProductHelper = pDevice->getCompilerProductHelper();

    EXPECT_FALSE(compilerProductHelper.isSubgroupExtendedBlockReadSupported());
}

HWTEST2_F(CompilerProductHelperFixture, GivenXeHpcAndLaterThenSubgroup2DBlockIOIsSupported, IsAtLeastXeHpcCore) {
    auto &compilerProductHelper = pDevice->getCompilerProductHelper();

    EXPECT_TRUE(compilerProductHelper.isSubgroup2DBlockIOSupported());
}

HWTEST2_F(CompilerProductHelperFixture, GivenPreXeHpcThenSubgroup2DBlockIOIsNotSupported, IsAtMostXeHpgCore) {
    auto &compilerProductHelper = pDevice->getCompilerProductHelper();

    EXPECT_FALSE(compilerProductHelper.isSubgroup2DBlockIOSupported());
}

HWTEST2_F(CompilerProductHelperFixture, GivenXeHpcAndLaterThenSubgroupBufferPrefetchIsSupported, IsAtLeastXeHpcCore) {
    auto &compilerProductHelper = pDevice->getCompilerProductHelper();

    EXPECT_TRUE(compilerProductHelper.isSubgroupBufferPrefetchSupported());
}

HWTEST2_F(CompilerProductHelperFixture, GivenPreXeHpcThenSubgroupBufferPrefetchIsNotSupported, IsAtMostXeHpgCore) {
    auto &compilerProductHelper = pDevice->getCompilerProductHelper();

    EXPECT_FALSE(compilerProductHelper.isSubgroupBufferPrefetchSupported());
}

HWTEST2_F(CompilerProductHelperFixture, GivenXeHpcAndLaterThenMatrixMultiplyAccumulateTF32IsSupported, IsAtLeastXeHpcCore) {
    auto &compilerProductHelper = pDevice->getCompilerProductHelper();
    auto hwInfo = *defaultHwInfo;

    EXPECT_TRUE(compilerProductHelper.isMatrixMultiplyAccumulateTF32Supported(hwInfo));
}

HWTEST2_F(CompilerProductHelperFixture, GivenPreXeHpcThenMatrixMultiplyAccumulateTF32IsNotSupported, IsAtMostXeHpgCore) {
    auto &compilerProductHelper = pDevice->getCompilerProductHelper();
    auto hwInfo = *defaultHwInfo;

    EXPECT_FALSE(compilerProductHelper.isMatrixMultiplyAccumulateTF32Supported(hwInfo));
}

using IsDg2OrPvc = IsWithinProducts<IGFX_DG2, IGFX_PVC>;
using IsNotDg2OrPvc = IsNotWithinProducts<IGFX_DG2, IGFX_PVC>;

HWTEST2_F(CompilerProductHelperFixture, givenAotConfigWhenSetHwInfoRevisionIdThenCorrectValueIsSet, IsDg2OrPvc) {
    auto &compilerProductHelper = pDevice->getCompilerProductHelper();
    auto hwInfo = *defaultHwInfo;
    hwInfo.platform.usRevId = CommonConstants::invalidRevisionID;
    auto productConfig = compilerProductHelper.getHwIpVersion(*defaultHwInfo);
    HardwareIpVersion aotConfig = {0};
    aotConfig.value = productConfig;
    compilerProductHelper.setProductConfigForHwInfo(hwInfo, aotConfig);
    EXPECT_EQ(hwInfo.platform.usRevId, aotConfig.revision);
    EXPECT_EQ(hwInfo.ipVersion.value, aotConfig.value);
}

HWTEST2_F(CompilerProductHelperFixture, givenAotConfigWhenSetProductConfigForHwInfoThenRevisionIdIsNotChanged, IsNotDg2OrPvc) {
    auto &compilerProductHelper = pDevice->getCompilerProductHelper();
    auto hwInfo = *defaultHwInfo;
    hwInfo.platform.usRevId = CommonConstants::invalidRevisionID;
    auto productConfig = compilerProductHelper.getHwIpVersion(*defaultHwInfo);
    HardwareIpVersion aotConfig = {0};
    aotConfig.value = productConfig;
    compilerProductHelper.setProductConfigForHwInfo(hwInfo, aotConfig);
    EXPECT_EQ(CommonConstants::invalidRevisionID, hwInfo.platform.usRevId);
    EXPECT_EQ(hwInfo.ipVersion.value, aotConfig.value);
}

HWTEST2_F(CompilerProductHelperFixture, givenAtMostXeHPWhenGetCachingPolicyOptionsThenReturnNullptr, IsGen12LP) {
    auto &compilerProductHelper = pDevice->getCompilerProductHelper();
    EXPECT_EQ(compilerProductHelper.getCachingPolicyOptions(false), nullptr);
    EXPECT_EQ(compilerProductHelper.getCachingPolicyOptions(true), nullptr);
}

HWTEST2_F(CompilerProductHelperFixture, givenAtLeastXeHpgCoreWhenGetCachingPolicyOptionsThenReturnWriteByPassPolicyOption, IsWithinXeCoreAndXe3Core) {
    auto &compilerProductHelper = pDevice->getCompilerProductHelper();
    const char *expectedStr = "-cl-store-cache-default=2 -cl-load-cache-default=4";
    EXPECT_EQ(0, memcmp(compilerProductHelper.getCachingPolicyOptions(false), expectedStr, strlen(expectedStr)));
    EXPECT_EQ(0, memcmp(compilerProductHelper.getCachingPolicyOptions(true), expectedStr, strlen(expectedStr)));
}

HWTEST2_F(CompilerProductHelperFixture, givenAtLeastXeHpgCoreWhenGetCachingPolicyOptionsThenReturnWriteByPassPolicyOption, IsAtLeastXe3pCore) {
    auto &compilerProductHelper = pDevice->getCompilerProductHelper();
    const bool isWriteStreamingDefault = pDevice->getProductHelper().getL1CachePolicy(false) == FamilyType::RENDER_SURFACE_STATE::L1_CACHE_CONTROL_WS;
    const char *expectedStr = isWriteStreamingDefault ? "-cl-store-cache-default=28 -cl-load-cache-default=25" : "-cl-store-cache-default=30 -cl-load-cache-default=25";
    const char *dbgExpectedStr = "-cl-store-cache-default=18 -cl-load-cache-default=25";
    EXPECT_EQ(0, memcmp(compilerProductHelper.getCachingPolicyOptions(false), expectedStr, strlen(expectedStr)));
    EXPECT_EQ(0, memcmp(compilerProductHelper.getCachingPolicyOptions(true), dbgExpectedStr, strlen(dbgExpectedStr)));
}

HWTEST2_F(CompilerProductHelperFixture, givenAtLeastXeHpgCoreWhenGetCachingPolicyOptionsThenReturnWriteBackPolicyOption, IsWithinXeCoreAndXe3Core) {
    DebugManagerStateRestore restorer;
    debugManager.flags.OverrideL1CachePolicyInSurfaceStateAndStateless.set(2);

    auto &compilerProductHelper = pDevice->getCompilerProductHelper();
    const char *expectedStr = "-cl-store-cache-default=7 -cl-load-cache-default=4";
    EXPECT_EQ(0, memcmp(compilerProductHelper.getCachingPolicyOptions(false), expectedStr, strlen(expectedStr)));
    EXPECT_EQ(0, memcmp(compilerProductHelper.getCachingPolicyOptions(true), expectedStr, strlen(expectedStr)));
}

HWTEST2_F(CompilerProductHelperFixture, givenAtLeastXe3pcOREWhenGetCachingPolicyOptionsThenReturnWriteBackPolicyOption, IsAtLeastXe3pCore) {
    DebugManagerStateRestore restorer;
    debugManager.flags.OverrideL1CachePolicyInSurfaceStateAndStateless.set(2);

    auto &compilerProductHelper = pDevice->getCompilerProductHelper();
    const char *expectedStr = "-cl-store-cache-default=30 -cl-load-cache-default=25";
    EXPECT_EQ(0, memcmp(compilerProductHelper.getCachingPolicyOptions(false), expectedStr, strlen(expectedStr)));
    EXPECT_EQ(0, memcmp(compilerProductHelper.getCachingPolicyOptions(true), expectedStr, strlen(expectedStr)));
}

HWTEST2_F(CompilerProductHelperFixture, givenAtLeastXe3pCoreAndWriteStreamingPolicyWhenGetCachingPolicyOptionsThenReturnWriteStreamingPolicyOption, IsAtLeastXe3pCore) {
    DebugManagerStateRestore restorer;
    debugManager.flags.OverrideL1CachePolicyInSurfaceStateAndStateless.set(4);

    auto &compilerProductHelper = pDevice->getCompilerProductHelper();
    const char *expectedStr = "-cl-store-cache-default=28 -cl-load-cache-default=25";
    EXPECT_EQ(0, memcmp(compilerProductHelper.getCachingPolicyOptions(false), expectedStr, strlen(expectedStr)));
    EXPECT_EQ(0, memcmp(compilerProductHelper.getCachingPolicyOptions(true), expectedStr, strlen(expectedStr)));
}

HWTEST2_F(CompilerProductHelperFixture, givenAtLeastXeHpgCoreAndDebugFlagSetForceAllResourcesUncachedWhenGetCachingPolicyOptionsThenReturnUncachedPolicyOption, IsWithinXeCoreAndXe3Core) {
    DebugManagerStateRestore restorer;
    debugManager.flags.OverrideL1CachePolicyInSurfaceStateAndStateless.set(2);
    debugManager.flags.ForceAllResourcesUncached.set(true);

    auto &compilerProductHelper = pDevice->getCompilerProductHelper();
    const char *expectedStr = "-cl-store-cache-default=2 -cl-load-cache-default=2";
    EXPECT_EQ(0, memcmp(compilerProductHelper.getCachingPolicyOptions(false), expectedStr, strlen(expectedStr)));
    EXPECT_EQ(0, memcmp(compilerProductHelper.getCachingPolicyOptions(true), expectedStr, strlen(expectedStr)));
}

HWTEST2_F(CompilerProductHelperFixture, givenAtLeastXeHpgCoreAndDebugFlagSetForceAllResourcesUncachedWhenGetCachingPolicyOptionsThenReturnUncachedPolicyOption, IsAtLeastXe3pCore) {
    DebugManagerStateRestore restorer;
    debugManager.flags.OverrideL1CachePolicyInSurfaceStateAndStateless.set(2);
    debugManager.flags.ForceAllResourcesUncached.set(true);

    auto &compilerProductHelper = pDevice->getCompilerProductHelper();
    const char *expectedStr = "-cl-store-cache-default=18 -cl-load-cache-default=18";
    EXPECT_EQ(0, memcmp(compilerProductHelper.getCachingPolicyOptions(false), expectedStr, strlen(expectedStr)));
    EXPECT_EQ(0, memcmp(compilerProductHelper.getCachingPolicyOptions(true), expectedStr, strlen(expectedStr)));
}

HWTEST2_F(CompilerProductHelperFixture, givenCachePolicyWithoutCorrespondingBuildOptionWhenGetCachingPolicyOptionsThenReturnNullptr, IsAtLeastXeCore) {
    DebugManagerStateRestore restorer;
    debugManager.flags.OverrideL1CachePolicyInSurfaceStateAndStateless.set(5);
    auto &compilerProductHelper = pDevice->getCompilerProductHelper();

    EXPECT_EQ(nullptr, compilerProductHelper.getCachingPolicyOptions(false));
    EXPECT_EQ(nullptr, compilerProductHelper.getCachingPolicyOptions(true));
}

TEST_F(CompilerProductHelperFixture, givenHwInfoWithIndependentForwardProgressThenReportsClKhrSubgroupExtension) {

    auto &compilerProductHelper = pDevice->getCompilerProductHelper();
    auto hwInfo = *defaultHwInfo;
    hwInfo.capabilityTable.supportsIndependentForwardProgress = true;
    auto extensions = compilerProductHelper.getDeviceExtensions(hwInfo);
    EXPECT_TRUE(hasSubstr(extensions, std::string("cl_khr_subgroups")));

    hwInfo.capabilityTable.supportsIndependentForwardProgress = false;
    extensions = compilerProductHelper.getDeviceExtensions(hwInfo);
    EXPECT_FALSE(hasSubstr(extensions, std::string("cl_khr_subgroups")));
}

TEST_F(CompilerProductHelperFixture, givenHwInfoThenReportsClExtFloatAtomicsExtension) {

    auto &compilerProductHelper = pDevice->getCompilerProductHelper();
    auto hwInfo = *defaultHwInfo;
    auto extensions = compilerProductHelper.getDeviceExtensions(hwInfo);
    EXPECT_TRUE(hasSubstr(extensions, std::string("cl_ext_float_atomics")));
}

TEST_F(CompilerProductHelperFixture, givenHwInfoThenReportsClIntelConcurrentDispatchExtension) {
    auto &compilerProductHelper = pDevice->getCompilerProductHelper();
    auto hwInfo = *defaultHwInfo;
    auto extensions = compilerProductHelper.getDeviceExtensions(hwInfo);
    EXPECT_TRUE(hasSubstr(extensions, std::string("cl_intel_concurrent_dispatch")));
}

TEST_F(CompilerProductHelperFixture, givenHwInfoThenReportsClKhrExternalMemoryExtension) {
    auto &compilerProductHelper = pDevice->getCompilerProductHelper();
    auto hwInfo = *defaultHwInfo;

    auto extensions = compilerProductHelper.getDeviceExtensions(hwInfo);
    EXPECT_TRUE(hasSubstr(extensions, std::string("cl_khr_external_memory")));

    DebugManagerStateRestore dbgRestorer;
    debugManager.flags.ClKhrExternalMemoryExtension.set(0);

    extensions = compilerProductHelper.getDeviceExtensions(hwInfo);
    EXPECT_FALSE(hasSubstr(extensions, std::string("cl_khr_external_memory")));
}

HWTEST2_F(CompilerProductHelperFixture, givenConfigWhenMatchConfigWithRevIdThenProperConfigIsReturned, IsNotPvcOrDg2) {
    auto &compilerProductHelper = pDevice->getCompilerProductHelper();
    auto &hwInfo = *pDevice->getRootDeviceEnvironment().getMutableHardwareInfo();
    auto config = hwInfo.ipVersion.value;
    for (uint32_t rev : {0x0, 0x1, 0x4}) {
        NEO::HardwareIpVersion matchedIpVersion;
        matchedIpVersion.value = compilerProductHelper.matchRevisionIdWithProductConfig(config, rev);
        EXPECT_EQ(hwInfo.ipVersion.architecture, matchedIpVersion.architecture) << rev;
        EXPECT_EQ(hwInfo.ipVersion.release, matchedIpVersion.release) << rev;
        bool gotSameRevision = (matchedIpVersion.revision == hwInfo.ipVersion.revision);
        bool gotRequestedRevision = (matchedIpVersion.revision == rev);
        EXPECT_TRUE(gotSameRevision || gotRequestedRevision) << rev;
    }
}

HWTEST_F(CompilerProductHelperFixture, givenProductHelperWhenGetAndOverrideHwIpVersionThenCorrectMatchIsFound) {
    DebugManagerStateRestore stateRestore;
    auto &compilerProductHelper = pDevice->getCompilerProductHelper();
    auto &hwInfo = *pDevice->getRootDeviceEnvironment().getMutableHardwareInfo();
    uint32_t config = 0x1234;
    debugManager.flags.OverrideHwIpVersion.set(config);
    hwInfo.ipVersion.value = 0x5678;
    EXPECT_EQ(compilerProductHelper.getHwIpVersion(hwInfo), config);
}

TEST_F(CompilerProductHelperFixture, givenFtrHwSemaphore64SetWhenIsAvailableSemaphore64CalledThenValueFromCapsIsReturned) {
    auto &compilerProductHelper = pDevice->getCompilerProductHelper();
    HardwareInfo hwInfo = *defaultHwInfo;
    hwInfo.featureTable.flags.ftrHwSemaphore64 = true;

    hwInfo.caps.availableSemaphore64 = true;
    EXPECT_TRUE(compilerProductHelper.isAvailableSemaphore64(hwInfo));

    hwInfo.caps.availableSemaphore64 = false;
    EXPECT_FALSE(compilerProductHelper.isAvailableSemaphore64(hwInfo));
}

TEST_F(CompilerProductHelperFixture, givenNoFtrHwSemaphore64WhenIsAvailableSemaphore64CalledThenFalseReturned) {
    auto &compilerProductHelper = pDevice->getCompilerProductHelper();
    HardwareInfo hwInfo = *defaultHwInfo;
    hwInfo.featureTable.flags.ftrHwSemaphore64 = false;
    hwInfo.caps.availableSemaphore64 = true;

    EXPECT_FALSE(compilerProductHelper.isAvailableSemaphore64(hwInfo));
}

TEST_F(CompilerProductHelperFixture, givenEnable64BitSemaphoreFlagSetWhenIsAvailableSemaphore64CalledThenFlagValueOverridesEverythingElse) {
    DebugManagerStateRestore restore;
    auto &compilerProductHelper = pDevice->getCompilerProductHelper();
    HardwareInfo hwInfo = *defaultHwInfo;
    hwInfo.featureTable.flags.ftrHwSemaphore64 = true;
    hwInfo.caps.availableSemaphore64 = true;

    debugManager.flags.Enable64BitSemaphore.set(0);
    EXPECT_FALSE(compilerProductHelper.isAvailableSemaphore64(hwInfo));

    debugManager.flags.Enable64BitSemaphore.set(1);
    EXPECT_TRUE(compilerProductHelper.isAvailableSemaphore64(hwInfo));
}

TEST_F(CompilerProductHelperFixture, givenEnable64BitSemaphoreFlagSetWhenIsAvailableSemaphore64CalledThenFtrFlagAndCapsValueAreIgnored) {
    DebugManagerStateRestore restore;
    auto &compilerProductHelper = pDevice->getCompilerProductHelper();
    HardwareInfo hwInfo = *defaultHwInfo;
    hwInfo.featureTable.flags.ftrHwSemaphore64 = false;
    hwInfo.caps.availableSemaphore64 = false;

    debugManager.flags.Enable64BitSemaphore.set(1);
    EXPECT_TRUE(compilerProductHelper.isAvailableSemaphore64(hwInfo));
}

HWTEST2_F(CompilerProductHelperFixture, givenCompilerProductHelperWhenIsHeaplessModeEnabledThenFalseIsReturned, IsAtMostXe3Core) {
    auto &compilerProductHelper = pDevice->getCompilerProductHelper();
    EXPECT_FALSE(compilerProductHelper.isHeaplessModeEnabled(*defaultHwInfo));
}

HWTEST2_F(CompilerProductHelperFixture, givenHeaplessModeWhenApplyExtraInternalOptionsIsCalledThenInternalOptionsAreCorrect, IsHeaplessRequired) {
    std::string enable64bitAddressing = "-ze-intel-64bit-addressing";

    auto &compilerProductHelper = pDevice->getCompilerProductHelper();

    {
        std::string internalOptions;
        NEO::CompilerOptions::applyExtraInternalOptions(internalOptions, *defaultHwInfo, compilerProductHelper, NEO::CompilerOptions::HeaplessMode::defaultMode);
        EXPECT_TRUE(hasSubstr(internalOptions, enable64bitAddressing));
    }
    {
        std::string internalOptions;
        NEO::CompilerOptions::HeaplessMode heaplessMode = NEO::CompilerOptions::HeaplessMode::disabled;
        NEO::CompilerOptions::applyExtraInternalOptions(internalOptions, *defaultHwInfo, compilerProductHelper, heaplessMode);
        EXPECT_FALSE(hasSubstr(internalOptions, enable64bitAddressing));
    }
    {
        std::string internalOptions;
        NEO::CompilerOptions::HeaplessMode heaplessMode = NEO::CompilerOptions::HeaplessMode::enabled;
        NEO::CompilerOptions::applyExtraInternalOptions(internalOptions, *defaultHwInfo, compilerProductHelper, heaplessMode);
        EXPECT_TRUE(hasSubstr(internalOptions, enable64bitAddressing));
    }
}

HWTEST_F(CompilerProductHelperFixture, WhenFullListOfSupportedOpenCLCVersionsIsRequestedThenReturnsListOfAllSupportedVersionsByTheAssociatedDevice) {
    auto &compilerProductHelper = pDevice->getCompilerProductHelper();
    auto versions = compilerProductHelper.getDeviceOpenCLCVersions(NEO::OclCVersion{3, 1});
    ASSERT_EQ(5U, versions.size());

    EXPECT_EQ(1, versions[0].major);
    EXPECT_EQ(0, versions[0].minor);

    EXPECT_EQ(1, versions[1].major);
    EXPECT_EQ(1, versions[1].minor);

    EXPECT_EQ(1, versions[2].major);
    EXPECT_EQ(2, versions[2].minor);

    EXPECT_EQ(3, versions[3].major);
    EXPECT_EQ(0, versions[3].minor);

    EXPECT_EQ(3, versions[4].major);
    EXPECT_EQ(1, versions[4].minor);
}

HWTEST_F(CompilerProductHelperFixture, WhenOpenCLC30ListOfSupportedOpenCLCVersionsIsRequestedThenReturnsListTrimmedToOpenCLC30) {
    auto &compilerProductHelper = pDevice->getCompilerProductHelper();
    auto versions = compilerProductHelper.getDeviceOpenCLCVersions(NEO::OclCVersion{3, 0});

    ASSERT_EQ(4U, versions.size());
    EXPECT_EQ(3, versions[3].major);
    EXPECT_EQ(0, versions[3].minor);
}

HWTEST_F(CompilerProductHelperFixture, WhenLimitedListOfSupportedOpenCLCVersionsIsRequestedThenReturnsListOfAllSupportedVersionsByTheAssociatedDeviceTrimmedToProvidedMax) {
    auto &compilerProductHelper = pDevice->getCompilerProductHelper();
    auto versions = compilerProductHelper.getDeviceOpenCLCVersions(NEO::OclCVersion{1, 1});
    ASSERT_EQ(2U, versions.size());

    EXPECT_EQ(1, versions[0].major);
    EXPECT_EQ(0, versions[0].minor);

    EXPECT_EQ(1, versions[1].major);
    EXPECT_EQ(1, versions[1].minor);
}

HWTEST_F(CompilerProductHelperFixture, GivenRequestForLimitedListOfSupportedOpenCLCVersionsWhenMaxVersionIsEmptyThenReturnsListOfAllSupportedVersionsByTheAssociatedDevice) {
    auto &compilerProductHelper = pDevice->getCompilerProductHelper();
    auto versions = compilerProductHelper.getDeviceOpenCLCVersions(NEO::OclCVersion{0, 0});
    ASSERT_EQ(5U, versions.size());

    EXPECT_EQ(1, versions[0].major);
    EXPECT_EQ(0, versions[0].minor);

    EXPECT_EQ(1, versions[1].major);
    EXPECT_EQ(1, versions[1].minor);

    EXPECT_EQ(1, versions[2].major);
    EXPECT_EQ(2, versions[2].minor);

    EXPECT_EQ(3, versions[3].major);
    EXPECT_EQ(0, versions[3].minor);

    EXPECT_EQ(3, versions[4].major);
    EXPECT_EQ(1, versions[4].minor);
}

HWTEST_F(CompilerProductHelperFixture, GivenRequestForLimitedListOfSupportedOpenCLCVersionsWhenMaxVersionIsBelow10ThenReturnsListOfAllSupportedVersionsByTheAssociatedDeviceTrimmedToOclC12) {
    auto &compilerProductHelper = pDevice->getCompilerProductHelper();
    auto versions = compilerProductHelper.getDeviceOpenCLCVersions(NEO::OclCVersion{0, 1});
    ASSERT_EQ(3U, versions.size());

    EXPECT_EQ(1, versions[0].major);
    EXPECT_EQ(0, versions[0].minor);

    EXPECT_EQ(1, versions[1].major);
    EXPECT_EQ(1, versions[1].minor);

    EXPECT_EQ(1, versions[2].major);
    EXPECT_EQ(2, versions[2].minor);
}

HWTEST_F(CompilerProductHelperFixture, GivenRequestForKernelFp32CapabilitiesThenReturnAddMinMaxAndLoadStoreCapabilities) {
    auto &compilerProductHelper = pDevice->getCompilerProductHelper();

    uint32_t fp32Caps = 0u;
    compilerProductHelper.getKernelFp32AtomicCapabilities(fp32Caps);
    EXPECT_TRUE(isValueSet(fp32Caps, FpAtomicExtFlags::addAtomicCaps));
    EXPECT_TRUE(isValueSet(fp32Caps, FpAtomicExtFlags::minMaxAtomicCaps));
    EXPECT_TRUE(isValueSet(fp32Caps, FpAtomicExtFlags::loadStoreAtomicCaps));
}

HWTEST_F(CompilerProductHelperFixture, GivenRequestForKernelFp64CapabilitiesThenReturnAddMinMaxAndLoadStoreCapabilities) {
    auto &compilerProductHelper = pDevice->getCompilerProductHelper();

    uint32_t fp64Caps = 0u;
    compilerProductHelper.getKernelFp64AtomicCapabilities(fp64Caps);
    EXPECT_TRUE(isValueSet(fp64Caps, FpAtomicExtFlags::addAtomicCaps));
    EXPECT_TRUE(isValueSet(fp64Caps, FpAtomicExtFlags::minMaxAtomicCaps));
    EXPECT_TRUE(isValueSet(fp64Caps, FpAtomicExtFlags::loadStoreAtomicCaps));
}
