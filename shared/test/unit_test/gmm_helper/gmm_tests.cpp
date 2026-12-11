/*
 * Copyright (C) 2022-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/gmm_helper/cache_settings_helper.h"
#include "shared/source/gmm_helper/gmm.h"
#include "shared/source/gmm_helper/gmm_helper.h"
#include "shared/source/gmm_helper/gmm_lib.h"
#include "shared/source/release_helpers/release_helper/release_helper.h"
#include "shared/test/common/fixtures/mock_execution_environment_gmm_fixture.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/mocks/mock_cache_settings_helper.h"
#include "shared/test/common/mocks/mock_execution_environment.h"
#include "shared/test/common/mocks/mock_gmm.h"
#include "shared/test/common/test_macros/hw_test.h"

namespace NEO {
using GmmTests = Test<MockExecutionEnvironmentGmmFixture>;
TEST_F(GmmTests, givenResourceUsageTypesCacheableWhenCreateGmmAndFlagEnableCpuCacheForResourcesSetThenFlagCacheableIsTrue) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableCpuCacheForResources.set(1);
    StorageInfo storageInfo{};
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = false;
    gmmRequirements.preferCompressed = false;
    for (auto resourceUsageType : {GmmResourceUsageType::oclImage,
                                   GmmResourceUsageType::oclStateHeapBuffer,
                                   GmmResourceUsageType::oclBufferConst,
                                   GmmResourceUsageType::oclBuffer}) {
        auto gmm = std::make_unique<Gmm>(getGmmHelper(), nullptr, 0, 0, resourceUsageType, storageInfo, gmmRequirements);
        EXPECT_FALSE(CacheSettingsHelper::preferNoCpuAccess(resourceUsageType, getGmmHelper()->getRootDeviceEnvironment()));
        auto *gmmResourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(gmm->resourceParamsData.data());
        EXPECT_TRUE(gmmResourceParams->Flags.Info.Cacheable);
    }
}

TEST_F(GmmTests, givenResourceUsageTypesCacheableWhenCreateGmmAndFlagEnableCpuCacheForResourcesNotSetThenFlagCacheableIsRelatedToValueIsCpuCachingOfDeviceBuffersAllowed) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableCpuCacheForResources.set(0);
    StorageInfo storageInfo{};
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = false;
    gmmRequirements.preferCompressed = false;
    for (auto resourceUsageType : {GmmResourceUsageType::oclImage,
                                   GmmResourceUsageType::oclStateHeapBuffer,
                                   GmmResourceUsageType::oclBufferConst,
                                   GmmResourceUsageType::oclBuffer}) {
        auto gmm = std::make_unique<Gmm>(getGmmHelper(), nullptr, 0, 0, resourceUsageType, storageInfo, gmmRequirements);
        bool noCpuAccessPreference = !MockCacheSettingsHelper::isCpuCachingOfDeviceBuffersAllowed(*executionEnvironment->rootDeviceEnvironments[0]);
        EXPECT_EQ(noCpuAccessPreference, CacheSettingsHelper::preferNoCpuAccess(resourceUsageType, getGmmHelper()->getRootDeviceEnvironment()));
        EXPECT_EQ(noCpuAccessPreference, gmm->getPreferNoCpuAccess());
    }
}

TEST_F(GmmTests, givenResourceUsageTypesUnCachedWhenGreateGmmThenFlagCachcableIsFalse) {
    StorageInfo storageInfo{};
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = false;
    gmmRequirements.preferCompressed = false;
    for (auto resourceUsageType : {GmmResourceUsageType::oclBufferCsrUc,
                                   GmmResourceUsageType::oclSystemMemoryBufferCachelineMisaligned,
                                   GmmResourceUsageType::oclBufferCachelineMisaligned}) {
        auto gmm = std::make_unique<Gmm>(getGmmHelper(), nullptr, 0, 0, resourceUsageType, storageInfo, gmmRequirements);
        auto *gmmResourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(gmm->resourceParamsData.data());
        EXPECT_FALSE(gmmResourceParams->Flags.Info.Cacheable);
    }
}

HWTEST_F(GmmTests, givenPreferNoCpuAccessSettingWhenDebugKeyUsedThenProperOverrideWorksForWsl) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableCpuCacheForResources.set(false);
    debugManager.flags.WddmOnLinuxForceNoCpuAccessCachingFlagCleared.set(false);
    StorageInfo storageInfo{};
    auto rootDeviceEnvironment = static_cast<MockRootDeviceEnvironment *>(executionEnvironment->rootDeviceEnvironments[0].get());
    rootDeviceEnvironment->isWddmOnLinuxEnable = true;

    // force isCpuCachingOfDeviceBuffersAllowed() to always return false
    auto &hwInfo = *rootDeviceEnvironment->getMutableHardwareInfo();
    hwInfo.caps.newCoherencyModelSupported = true;
    hwInfo.capabilityTable.isIntegratedDevice = true;
    EXPECT_FALSE(MockCacheSettingsHelper::isCpuCachingOfDeviceBuffersAllowed(*rootDeviceEnvironment));

    // case of preferNoCpuAccess == true
    GmmResourceUsageType gmmResourceUsageType = GmmResourceUsageType::oclBuffer;
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = false;
    gmmRequirements.preferCompressed = false;
    EXPECT_TRUE(CacheSettingsHelper::preferNoCpuAccess(gmmResourceUsageType, *rootDeviceEnvironment));
    auto gmm = std::make_unique<Gmm>(getGmmHelper(), nullptr, 0, 0, gmmResourceUsageType, storageInfo, gmmRequirements);
    auto *gmmResourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(gmm->resourceParamsData.data());
    EXPECT_FALSE(gmmResourceParams->Flags.Info.Cacheable);

    // case of preferNoCpuAccess == false
    debugManager.flags.WddmOnLinuxForceNoCpuAccessCachingFlagCleared.set(true);
    EXPECT_FALSE(CacheSettingsHelper::preferNoCpuAccess(gmmResourceUsageType, *rootDeviceEnvironment));
    gmm = std::make_unique<Gmm>(getGmmHelper(), nullptr, 0, 0, gmmResourceUsageType, storageInfo, gmmRequirements);
    gmmResourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(gmm->resourceParamsData.data());
    EXPECT_EQ(gmmResourceParams->Flags.Info.Cacheable, (not CacheSettingsHelper::isUncachedType(gmmResourceUsageType)));
}

HWTEST_F(GmmTests, givenVariousResourceUsageTypeWhenCreateGmmThenFlagCacheableIsSetProperly) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableCpuCacheForResources.set(false);
    StorageInfo storageInfo{};
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = false;
    gmmRequirements.preferCompressed = false;

    for (auto regularResourceUsageType : {GmmResourceUsageType::oclImage,
                                          GmmResourceUsageType::oclStateHeapBuffer,
                                          GmmResourceUsageType::oclBufferConst,
                                          GmmResourceUsageType::oclBuffer}) {
        auto gmm = std::make_unique<Gmm>(getGmmHelper(), nullptr, 0, 0, regularResourceUsageType, storageInfo, gmmRequirements);

        auto *gmmResourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(gmm->resourceParamsData.data());
        EXPECT_EQ(MockCacheSettingsHelper::isCpuCachingOfDeviceBuffersAllowed(*executionEnvironment->rootDeviceEnvironments[0]), gmmResourceParams->Flags.Info.Cacheable);
    }

    for (auto cpuAccessibleResourceUsageType : {GmmResourceUsageType::oclSystemMemoryBuffer}) {
        auto gmm = std::make_unique<Gmm>(getGmmHelper(), nullptr, 0, 0, cpuAccessibleResourceUsageType, storageInfo, gmmRequirements);
        auto *gmmResourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(gmm->resourceParamsData.data());
        EXPECT_TRUE(gmmResourceParams->Flags.Info.Cacheable);
    }

    for (auto uncacheableResourceUsageType : {GmmResourceUsageType::oclBufferCsrUc,
                                              GmmResourceUsageType::oclSystemMemoryBufferCachelineMisaligned,
                                              GmmResourceUsageType::oclBufferCachelineMisaligned}) {
        auto gmm = std::make_unique<Gmm>(getGmmHelper(), nullptr, 0, 0, uncacheableResourceUsageType, storageInfo, gmmRequirements);
        auto *gmmResourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(gmm->resourceParamsData.data());
        EXPECT_FALSE(gmmResourceParams->Flags.Info.Cacheable);
    }
    {
        gmmRequirements.overriderCpuCacheable.enableOverride = true;
        gmmRequirements.overriderCpuCacheable.value = true;
        auto gmm = std::make_unique<Gmm>(getGmmHelper(), nullptr, 0, 0, GmmResourceUsageType::oclBuffer, storageInfo, gmmRequirements);
        auto *gmmResourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(gmm->resourceParamsData.data());
        EXPECT_TRUE(gmmResourceParams->Flags.Info.Cacheable);
    }
    {
        gmmRequirements.overriderPreferNoCpuAccess.enableOverride = true;
        gmmRequirements.overriderPreferNoCpuAccess.value = true;
        auto gmm = std::make_unique<Gmm>(getGmmHelper(), nullptr, 0, 0, GmmResourceUsageType::oclBuffer, storageInfo, gmmRequirements);
        EXPECT_TRUE(gmm->getPreferNoCpuAccess());
    }
    {
        gmmRequirements.overriderPreferNoCpuAccess.enableOverride = true;
        gmmRequirements.overriderPreferNoCpuAccess.value = false;
        auto gmm = std::make_unique<Gmm>(getGmmHelper(), nullptr, 0, 0, GmmResourceUsageType::oclBuffer, storageInfo, gmmRequirements);
        EXPECT_FALSE(gmm->getPreferNoCpuAccess());
    }
}

HWTEST_F(GmmTests, givenVariousCacheableDebugSettingsTheCacheableFieldIsProgrammedCorrectly) {
    DebugManagerStateRestore restore;
    debugManager.flags.OverrideGmmCacheableField.set(0);
    StorageInfo storageInfo{};
    GmmRequirements gmmRequirements{};

    auto gmm = std::make_unique<Gmm>(getGmmHelper(), nullptr, 0, 0, GmmResourceUsageType::oclSystemMemoryBuffer, storageInfo, gmmRequirements);
    auto *gmmResourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(gmm->resourceParamsData.data());
    EXPECT_FALSE(gmmResourceParams->Flags.Info.Cacheable);

    debugManager.flags.OverrideGmmCacheableField.set(1);

    auto gmm2 = std::make_unique<Gmm>(getGmmHelper(), nullptr, 0, 0, GmmResourceUsageType::oclSystemMemoryBuffer, storageInfo, gmmRequirements);
    auto *gmmResourceParams2 = reinterpret_cast<GMM_RESCREATE_PARAMS *>(gmm2->resourceParamsData.data());
    EXPECT_TRUE(gmmResourceParams2->Flags.Info.Cacheable);
}

TEST_F(GmmTests, givenOverrideGmmResourceUsageFieldWhenCreatingGmmThenResourceUsageIsOverridden) {
    DebugManagerStateRestore restore;
    debugManager.flags.OverrideGmmResourceUsageField.set(static_cast<int32_t>(GmmResourceUsageType::oclImage));
    StorageInfo storageInfo{};
    GmmRequirements gmmRequirements{};

    auto gmm = std::make_unique<Gmm>(getGmmHelper(), nullptr, 0, 0, GmmResourceUsageType::oclBuffer, storageInfo, gmmRequirements);
    auto *gmmResourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(gmm->resourceParamsData.data());
    EXPECT_EQ(GMM_RESOURCE_USAGE_OCL_IMAGE, gmmResourceParams->Usage);
    EXPECT_EQ(GmmResourceUsageType::oclImage, gmm->getResourceUsageType());
}

TEST_F(GmmTests, givenLocalMemoryPlacementWhenCreateGmmThenFlagCacheableIsFalse) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableCpuCacheForResources.set(1);
    debugManager.flags.EnableLocalMemory.set(1);
    getGmmHelper()->getRootDeviceEnvironment().getMutableHardwareInfo()->featureTable.flags.ftrLocalMemory = true;
    StorageInfo storageInfo{};
    storageInfo.systemMemoryPlacement = false;
    GmmRequirements gmmRequirements{};

    for (auto isLockable : {false, true}) {
        storageInfo.isLockable = isLockable;
        auto gmm = std::make_unique<Gmm>(getGmmHelper(), nullptr, 0, 0, GmmResourceUsageType::oclBuffer, storageInfo, gmmRequirements);
        auto *gmmResourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(gmm->resourceParamsData.data());
        EXPECT_FALSE(gmmResourceParams->Flags.Info.Cacheable);
        EXPECT_FALSE(gmm->getPreferNoCpuAccess());
    }
}

TEST_F(GmmTests, givenSystemMemoryPlacementOnDeviceWithLocalMemoryWhenCreateGmmThenFlagCacheableIsTrue) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableCpuCacheForResources.set(1);
    getGmmHelper()->getRootDeviceEnvironment().getMutableHardwareInfo()->featureTable.flags.ftrLocalMemory = true;
    StorageInfo storageInfo{};
    storageInfo.systemMemoryPlacement = true;
    GmmRequirements gmmRequirements{};

    for (auto resourceUsageType : {GmmResourceUsageType::oclBuffer,
                                   GmmResourceUsageType::oclSystemMemoryBuffer}) {
        auto gmm = std::make_unique<Gmm>(getGmmHelper(), nullptr, 0, 0, resourceUsageType, storageInfo, gmmRequirements);
        auto *gmmResourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(gmm->resourceParamsData.data());
        EXPECT_TRUE(gmmResourceParams->Flags.Info.Cacheable);
    }
}

TEST_F(GmmTests, givenLocalMemoryPlacementOnDeviceWithoutLocalMemoryWhenCreateGmmThenFlagCacheableIsTrue) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableCpuCacheForResources.set(1);
    getGmmHelper()->getRootDeviceEnvironment().getMutableHardwareInfo()->featureTable.flags.ftrLocalMemory = false;
    StorageInfo storageInfo{};
    storageInfo.systemMemoryPlacement = false;
    GmmRequirements gmmRequirements{};

    auto gmm = std::make_unique<Gmm>(getGmmHelper(), nullptr, 0, 0, GmmResourceUsageType::oclBuffer, storageInfo, gmmRequirements);
    auto *gmmResourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(gmm->resourceParamsData.data());
    EXPECT_TRUE(gmmResourceParams->Flags.Info.Cacheable);
}

TEST_F(GmmTests, givenLocalMemoryPlacementOnDeviceWithLocalMemoryDisabledWhenCreateGmmThenFlagCacheableIsTrue) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableCpuCacheForResources.set(1);
    debugManager.flags.EnableLocalMemory.set(0);
    getGmmHelper()->getRootDeviceEnvironment().getMutableHardwareInfo()->featureTable.flags.ftrLocalMemory = true;
    StorageInfo storageInfo{};
    storageInfo.systemMemoryPlacement = false;
    GmmRequirements gmmRequirements{};

    auto gmm = std::make_unique<Gmm>(getGmmHelper(), nullptr, 0, 0, GmmResourceUsageType::oclBuffer, storageInfo, gmmRequirements);
    auto *gmmResourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(gmm->resourceParamsData.data());
    EXPECT_TRUE(gmmResourceParams->Flags.Info.Cacheable);
}

TEST_F(GmmTests, givenLocalMemoryPlacementAndCacheableOverrideWhenCreateGmmThenOverrideIsApplied) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableLocalMemory.set(1);
    getGmmHelper()->getRootDeviceEnvironment().getMutableHardwareInfo()->featureTable.flags.ftrLocalMemory = true;
    StorageInfo storageInfo{};
    storageInfo.systemMemoryPlacement = false;
    GmmRequirements gmmRequirements{};
    gmmRequirements.overriderCpuCacheable.enableOverride = true;
    gmmRequirements.overriderCpuCacheable.value = true;

    auto gmm = std::make_unique<Gmm>(getGmmHelper(), nullptr, 0, 0, GmmResourceUsageType::oclBuffer, storageInfo, gmmRequirements);
    auto *gmmResourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(gmm->resourceParamsData.data());
    EXPECT_TRUE(gmmResourceParams->Flags.Info.Cacheable);

    gmmRequirements.overriderCpuCacheable.enableOverride = false;
    debugManager.flags.OverrideGmmCacheableField.set(1);
    auto gmm2 = std::make_unique<Gmm>(getGmmHelper(), nullptr, 0, 0, GmmResourceUsageType::oclBuffer, storageInfo, gmmRequirements);
    auto *gmmResourceParams2 = reinterpret_cast<GMM_RESCREATE_PARAMS *>(gmm2->resourceParamsData.data());
    EXPECT_TRUE(gmmResourceParams2->Flags.Info.Cacheable);
}

HWTEST_F(GmmTests, givenGmmHelperWhenLocalOnlyAllocationModeSetThenRespectiveFlagForGmmResourceIsSet) {
    auto *gmmHelper{getGmmHelper()};
    gmmHelper->getRootDeviceEnvironment().getMutableHardwareInfo()->featureTable.flags.ftrLocalMemory = true;
    gmmHelper->setLocalOnlyAllocationMode(true);

    StorageInfo storageInfo{};
    storageInfo.systemMemoryPlacement = false;
    storageInfo.isLockable = false;
    storageInfo.localOnlyRequired = true;

    auto gmm = std::make_unique<MockGmm>(gmmHelper);
    auto *gmmResourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(gmm->resourceParamsData.data());

    gmmResourceParams->Flags.Info.LocalOnly = false;
    gmm->extraMemoryFlagsRequiredResult = false;
    gmm->applyMemoryFlags(storageInfo);
    EXPECT_TRUE(gmmResourceParams->Flags.Info.LocalOnly);

    gmmResourceParams->Flags.Info.LocalOnly = false;
    gmm->extraMemoryFlagsRequiredResult = true;
    gmm->applyMemoryFlags(storageInfo);
    EXPECT_TRUE(gmmResourceParams->Flags.Info.LocalOnly);
}
} // namespace NEO
