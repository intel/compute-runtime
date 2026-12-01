/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/gmm_helper/cache_settings_helper.h"
#include "shared/source/gmm_helper/gmm.h"
#include "shared/source/gmm_helper/resource_info.h"
#include "shared/source/helpers/hw_info.h"
#include "shared/source/os_interface/product_helper.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/mocks/mock_gmm_resource_info.h"
#include "shared/test/common/os_interface/windows/wddm_fixture.h"
#include "shared/test/common/test_macros/test.h"

using namespace NEO;

namespace {
std::unique_ptr<Gmm> createGmmWithDriverProtectionBits(GmmHelper *gmmHelper, uint64_t driverProtectionBits) {
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    auto gmm = std::make_unique<Gmm>(gmmHelper, nullptr, 1, 0, GMM_RESOURCE_USAGE_OCL_BUFFER, StorageInfo{}, gmmRequirements);
    static_cast<MockGmmResourceInfo *>(gmm->gmmResourceInfo.get())->driverProtectionBits = driverProtectionBits;
    return gmm;
}
} // namespace

using WddmApplyAdditionalMapGpuVaFieldsTest = WddmTestWithMockGdiDll;

TEST_F(WddmApplyAdditionalMapGpuVaFieldsTest, givenDriverProtectionBitsFromResourceInfoWhenApplyAdditionalMapGPUVAFieldsThenCompressionRequestIsPassedThrough) {
    init();
    for (const uint32_t compressionEnReq : {0u, 1u}) {
        GMM_DRIVERPROTECTION resourceDriverProtection = {{0}};
        resourceDriverProtection.CompressionEnReq = compressionEnReq;
        auto gmm = createGmmWithDriverProtectionBits(getGmmHelper(), resourceDriverProtection.Value);

        D3DDDI_MAPGPUVIRTUALADDRESS mapGPUVA = {};
        wddm->applyAdditionalMapGPUVAFields(mapGPUVA, gmm.get(), AllocationType::buffer);

        GMM_DRIVERPROTECTION driverProtection = {};
        driverProtection.Value = mapGPUVA.DriverProtection;
        EXPECT_EQ(compressionEnReq, driverProtection.CompressionEnReq);
    }
}

TEST_F(WddmApplyAdditionalMapGpuVaFieldsTest, givenDriverProtectionBitsFromResourceInfoWhenApplyAdditionalMapGPUVAFieldsThenPatIndexIsAdjustedByProductHelper) {
    init();
    GMM_DRIVERPROTECTION resourceDriverProtection = {{0}};
    resourceDriverProtection.PATIndex = 3;
    auto gmm = createGmmWithDriverProtectionBits(getGmmHelper(), resourceDriverProtection.Value);

    D3DDDI_MAPGPUVIRTUALADDRESS mapGPUVA = {};
    wddm->applyAdditionalMapGPUVAFields(mapGPUVA, gmm.get(), AllocationType::buffer);

    GMM_DRIVERPROTECTION driverProtection = {};
    driverProtection.Value = mapGPUVA.DriverProtection;
    auto &productHelper = wddm->rootDeviceEnvironment.getHelper<ProductHelper>();
    auto expectedPATIndex = productHelper.overridePatIndex(CacheSettingsHelper::isUncachedType(gmm->gmmResourceInfo->getCachePolicyUsage()),
                                                           static_cast<uint64_t>(resourceDriverProtection.PATIndex), AllocationType::buffer);
    EXPECT_EQ(expectedPATIndex, driverProtection.PATIndex);
}

TEST_F(WddmApplyAdditionalMapGpuVaFieldsTest, givenDebugOverridePatIndexWhenApplyAdditionalMapGPUVAFieldsThenOverrideValueIsUsedAndCompressionRequestIsKept) {
    init();
    DebugManagerStateRestore restorer;
    const uint32_t overridePATIndex = 5;
    debugManager.flags.OverridePatIndex.set(overridePATIndex);

    for (const uint32_t compressionEnReq : {0u, 1u}) {
        GMM_DRIVERPROTECTION resourceDriverProtection = {{0}};
        resourceDriverProtection.CompressionEnReq = compressionEnReq;
        auto gmm = createGmmWithDriverProtectionBits(getGmmHelper(), resourceDriverProtection.Value);

        D3DDDI_MAPGPUVIRTUALADDRESS mapGPUVA = {};
        wddm->applyAdditionalMapGPUVAFields(mapGPUVA, gmm.get(), AllocationType::buffer);

        GMM_DRIVERPROTECTION driverProtection = {};
        driverProtection.Value = mapGPUVA.DriverProtection;
        EXPECT_EQ(overridePATIndex, driverProtection.PATIndex);
        EXPECT_EQ(compressionEnReq, driverProtection.CompressionEnReq);
    }
}

TEST_F(WddmApplyAdditionalMapGpuVaFieldsTest, givenWddmOnLinuxWhenApplyAdditionalMapGPUVAFieldsThenAdditionalDriverProtectionBitsForWslAreAdded) {
    init();
    static_cast<MockRootDeviceEnvironment *>(rootDeviceEnvironment)->isWddmOnLinuxEnable = true;
    constexpr uint64_t additionalBits = 1ull << 29;
    rootDeviceEnvironment->getMutableHardwareInfo()->caps.additionalDriverProtectionBitsForWSL = additionalBits;

    GMM_DRIVERPROTECTION resourceDriverProtection = {{0}};
    resourceDriverProtection.CompressionEnReq = 1;
    auto gmm = createGmmWithDriverProtectionBits(getGmmHelper(), resourceDriverProtection.Value);

    D3DDDI_MAPGPUVIRTUALADDRESS mapGPUVA = {};
    wddm->applyAdditionalMapGPUVAFields(mapGPUVA, gmm.get(), AllocationType::buffer);

    GMM_DRIVERPROTECTION driverProtection = {};
    driverProtection.Value = mapGPUVA.DriverProtection;
    EXPECT_EQ(additionalBits, mapGPUVA.DriverProtection & additionalBits);
    EXPECT_EQ(1u, driverProtection.CompressionEnReq);
}

TEST_F(WddmApplyAdditionalMapGpuVaFieldsTest, givenNativeWddmWhenApplyAdditionalMapGPUVAFieldsThenAdditionalDriverProtectionBitsForWslAreNotAdded) {
    init();
    static_cast<MockRootDeviceEnvironment *>(rootDeviceEnvironment)->isWddmOnLinuxEnable = false;
    constexpr uint64_t additionalBits = 1ull << 29;
    rootDeviceEnvironment->getMutableHardwareInfo()->caps.additionalDriverProtectionBitsForWSL = additionalBits;

    auto gmm = createGmmWithDriverProtectionBits(getGmmHelper(), 0u);

    D3DDDI_MAPGPUVIRTUALADDRESS mapGPUVA = {};
    wddm->applyAdditionalMapGPUVAFields(mapGPUVA, gmm.get(), AllocationType::buffer);

    EXPECT_EQ(0u, mapGPUVA.DriverProtection & additionalBits);
}
