/*
 * Copyright (C) 2025-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/gmm_helper/gmm_format.h"
#include "shared/source/gmm_helper/gmm_resource_usage_type.h"
#include "shared/source/gmm_helper/resource_info.h"
#include "shared/source/helpers/gfx_core_helper.h"
#include "shared/source/helpers/hw_info.h"
#include "shared/source/helpers/image_plane.h"
#include "shared/test/common/fixtures/device_fixture.h"
#include "shared/test/common/fixtures/mock_execution_environment_gmm_fixture.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/helpers/default_hw_info.h"
#include "shared/test/common/helpers/gtest_helpers.h"
#include "shared/test/common/helpers/stream_capture.h"
#include "shared/test/common/mocks/mock_cache_settings_helper.h"
#include "shared/test/common/mocks/mock_execution_environment.h"
#include "shared/test/common/mocks/mock_gmm.h"
#include "shared/test/common/test_macros/hw_test.h"
#include "shared/test/common/test_macros/test.h"
#include "shared/test/unit_test/os_interface/product_helper_tests.h"

#include <memory>

using MockExecutionEnvironmentGmmTest = ::Test<NEO::MockExecutionEnvironmentGmmFixture>;
using ProductHelperXe2Tests = ProductHelperTest;

using namespace NEO;
using namespace ::testing;

struct GmmAdditionalCompressionSettingsTests : public MockExecutionEnvironmentGmmTest {

    void SetUp() override {
        MockExecutionEnvironmentGmmFixture::setUp();
        localPlatformDevice = *defaultHwInfo;
        localPlatformDevice.featureTable.flags.ftrLocalMemory = true;
        localPlatformDevice.featureTable.flags.ftrXe2Compression = true;
        localPlatformDevice.capabilityTable.ftrRenderCompressedImages = true;
        localPlatformDevice.capabilityTable.ftrRenderCompressedBuffers = true;
        executionEnvironment->rootDeviceEnvironments[0]->setHwInfoAndInitHelpers(&localPlatformDevice);
        executionEnvironment->rootDeviceEnvironments[0]->initGmm();
    }

    void setupImgInfo() {
        imgDesc.imageType = ImageType::image1D;
        imgDesc.imageWidth = 2;
        imgDesc.imageHeight = 2;
        imgInfo = MockGmm::initImgInfo(imgDesc, 0, nullptr);
        imgInfo.useLocalMemory = true;
        imgInfo.surfaceFormat = &MockGmmParams::mockSurfaceFormat;
        imgInfo.plane = ImagePlane::noPlane;
    }

    ImageDescriptor imgDesc = {};
    ImageInfo imgInfo = {};
    HardwareInfo localPlatformDevice{};
};

using ProductHelperAtLeastXe2Tests = ::Test<DeviceFixture>;

HWTEST2_F(GmmAdditionalCompressionSettingsTests, whenApplyAdditionalCompressionSettingsThenSetNotCompressed, IsAtLeastXe2HpgCore) {
    auto gmm = std::make_unique<MockGmm>(getGmmHelper());
    auto *resourceDesc = &gmm->resourceCreateDesc;
    resourceDesc->compression.notCompressed = false;

    auto &gfxCoreHelper = this->executionEnvironment->rootDeviceEnvironments[0]->getHelper<GfxCoreHelper>();
    gfxCoreHelper.applyAdditionalCompressionSettings(*gmm, true);
    EXPECT_TRUE(resourceDesc->compression.notCompressed);

    gfxCoreHelper.applyAdditionalCompressionSettings(*gmm, false);
    EXPECT_FALSE(resourceDesc->compression.notCompressed);
}

HWTEST2_F(GmmAdditionalCompressionSettingsTests, givenDebugFlagSetWhenCreatingGmmResourceThenPrintCompressionSettings, IsAtLeastXe2HpgCore) {
    DebugManagerStateRestore restore;
    debugManager.flags.PrintGmmCompressionParams.set(true);

    StreamCapture capture;
    capture.captureStdout();

    auto gmm = std::make_unique<MockGmm>(getGmmHelper());
    auto *resourceDesc = &gmm->resourceCreateDesc;
    auto &compression = resourceDesc->compression;

    std::string output = capture.getCapturedStdout();
    ASSERT_NE(0u, output.size());

    char expectedStr[512] = {};
    snprintf(expectedStr, 512, "\n\tFlags.Info.NotCompressed: %u", compression.notCompressed);

    EXPECT_TRUE(hasSubstr(output, std::string(expectedStr)));
}

HWTEST2_F(GmmAdditionalCompressionSettingsTests, givenCompressionIsFalseAndCacheableTypeThenSetNotCompressedAndCacheable, IsAtLeastXe2HpgCore) {
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    auto gmm = std::make_unique<Gmm>(getGmmHelper(), nullptr, 1, 0, GmmResourceUsageType::oclBuffer, StorageInfo{}, gmmRequirements);
    auto *resourceDesc = &gmm->resourceCreateDesc;
    EXPECT_TRUE(resourceDesc->compression.notCompressed);
    EXPECT_EQ(MockCacheSettingsHelper::isCpuCachingOfDeviceBuffersAllowed(*executionEnvironment->rootDeviceEnvironments[0]), resourceDesc->flags.cpuCacheable);
}

HWTEST2_F(GmmAdditionalCompressionSettingsTests, givenCompressionIsTrueAndCacheableTypeThenClearNotCompressedAndClearCacheable, IsAtLeastXe2HpgCore) {
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = true;
    auto gmm = std::make_unique<Gmm>(getGmmHelper(), nullptr, 1, 0, GmmResourceUsageType::oclBuffer, StorageInfo{}, gmmRequirements);
    auto *resourceDesc = &gmm->resourceCreateDesc;
    EXPECT_FALSE(resourceDesc->compression.notCompressed);
    EXPECT_FALSE(resourceDesc->flags.cpuCacheable);
}

HWTEST2_F(GmmAdditionalCompressionSettingsTests, givenCompressionIsFalseAndNotCacheableTypeThenSetNotCompressedAndClearCacheable, IsAtLeastXe2HpgCore) {
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    auto gmm = std::make_unique<Gmm>(getGmmHelper(), nullptr, 1, 0, GmmResourceUsageType::oclBufferCachelineMisaligned, StorageInfo{}, gmmRequirements);
    auto *resourceDesc = &gmm->resourceCreateDesc;
    EXPECT_TRUE(resourceDesc->compression.notCompressed);
    EXPECT_FALSE(resourceDesc->flags.cpuCacheable);
}

HWTEST2_F(GmmAdditionalCompressionSettingsTests, givenCompressionIsTrueAndNotCacheableTypeThenClearNotCompressedAndClearCacheable, IsAtLeastXe2HpgCore) {
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = true;
    auto gmm = std::make_unique<Gmm>(getGmmHelper(), nullptr, 1, 0, GmmResourceUsageType::oclBufferCachelineMisaligned, StorageInfo{}, gmmRequirements);
    auto *resourceDesc = &gmm->resourceCreateDesc;
    EXPECT_FALSE(resourceDesc->compression.notCompressed);
    EXPECT_FALSE(resourceDesc->flags.cpuCacheable);
}

HWTEST2_F(GmmAdditionalCompressionSettingsTests, givenCompressionIsTrueAndImageLocalMemoryIsTrueWhenUseApplyAuxFlagsForImageThenClearNotCompressed, IsAtLeastXe2HpgCore) {
    setupImgInfo();
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    auto gmm = std::make_unique<MockGmm>(getGmmHelper(), nullptr, 1, 0, GmmResourceUsageType::oclBuffer, StorageInfo{}, gmmRequirements);
    gmm->setupImageResourceParams(imgInfo, true);
    auto *resourceDesc = &gmm->resourceCreateDesc;
    EXPECT_FALSE(resourceDesc->compression.notCompressed);

    gmm->setCompressionEnabled(false);

    imgInfo.useLocalMemory = false;
    gmm->setupImageResourceParams(imgInfo, false);
    EXPECT_TRUE(resourceDesc->compression.notCompressed);

    imgInfo.useLocalMemory = true;
    gmm->setupImageResourceParams(imgInfo, false);
    EXPECT_TRUE(resourceDesc->compression.notCompressed);

    imgInfo.useLocalMemory = false;
    gmm->setupImageResourceParams(imgInfo, true);
    EXPECT_TRUE(resourceDesc->compression.notCompressed);

    imgInfo.useLocalMemory = true;
    gmm->setupImageResourceParams(imgInfo, true);
    EXPECT_FALSE(resourceDesc->compression.notCompressed);
}

HWTEST2_F(GmmAdditionalCompressionSettingsTests, givenEnabledAndPreferredE2ECWhenApplyingForBuffersThenSetValidFlags, IsAtLeastXe2HpgCore) {
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    std::unique_ptr<Gmm> gmm(new Gmm(getGmmHelper(), nullptr, 1, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements));

    localPlatformDevice.capabilityTable.ftrRenderCompressedBuffers = true;

    gmm->applyAuxFlagsForBuffer(true);
    auto *resourceDesc = &gmm->resourceCreateDesc;
    EXPECT_TRUE(resourceDesc->compression.ccs);
    EXPECT_TRUE(resourceDesc->compression.unifiedAuxSurface);
    EXPECT_TRUE(gmm->isCompressionEnabled());
}

HWTEST2_F(GmmAdditionalCompressionSettingsTests, givenDisabledE2ECAndEnabledDebugFlagWhenApplyingForBuffersThenSetValidFlags, IsAtLeastXe2HpgCore) {
    DebugManagerStateRestore restore;
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    Gmm gmm(getGmmHelper(), nullptr, 1, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements);

    debugManager.flags.RenderCompressedBuffersEnabled.set(1);
    localPlatformDevice.capabilityTable.ftrRenderCompressedBuffers = false;

    gmm.applyAuxFlagsForBuffer(true);
    auto *resourceDesc = &gmm.resourceCreateDesc;
    EXPECT_TRUE(resourceDesc->compression.ccs);
    EXPECT_TRUE(resourceDesc->compression.unifiedAuxSurface);
    EXPECT_TRUE(gmm.isCompressionEnabled());

    *resourceDesc = GmmResourceCreateDesc{};
    gmm.setCompressionEnabled(false);
    debugManager.flags.RenderCompressedBuffersEnabled.set(0);
    localPlatformDevice.capabilityTable.ftrRenderCompressedBuffers = true;

    gmm.applyAuxFlagsForBuffer(true);
    EXPECT_FALSE(resourceDesc->compression.ccs);
    EXPECT_FALSE(resourceDesc->compression.unifiedAuxSurface);
    EXPECT_FALSE(gmm.isCompressionEnabled());
}

HWTEST2_F(GmmAdditionalCompressionSettingsTests, givenAllValidInputsWhenQueryingThenSetAppropriateFlags, IsAtLeastXe2HpgCore) {
    setupImgInfo();
    EXPECT_TRUE(localPlatformDevice.capabilityTable.ftrRenderCompressedImages);
    EXPECT_TRUE(imgInfo.surfaceFormat->gmmSurfaceFormat != GmmFormat::nv12);
    EXPECT_TRUE(imgInfo.plane == ImagePlane::noPlane);

    auto queryGmm = MockGmm::queryImgParams(getGmmHelper(), imgInfo, true);
    auto compressionFormat = queryGmm->gmmResourceInfo->getSurfaceStateCompressionFormat();
    EXPECT_GT(compressionFormat, 0u);

    auto *queryResourceDesc = &queryGmm->resourceCreateDesc;
    EXPECT_NE(ImageTilingMode::tiledY, queryResourceDesc->tiling);
    EXPECT_FALSE(queryResourceDesc->flags.linear);
    EXPECT_TRUE(queryResourceDesc->compression.ccs);
    EXPECT_TRUE(queryResourceDesc->compression.unifiedAuxSurface);
    EXPECT_TRUE(queryResourceDesc->compression.indirectClearColor);
    EXPECT_TRUE(queryGmm->isCompressionEnabled());
}

HWTEST2_F(GmmAdditionalCompressionSettingsTests, givenNotAllowedCompressionAndEnabledDebugFlagWhenQueryingThenSetAppropriateFlags, IsAtLeastXe2HpgCore) {
    setupImgInfo();
    DebugManagerStateRestore restore;
    debugManager.flags.RenderCompressedImagesEnabled.set(1);
    localPlatformDevice.capabilityTable.ftrRenderCompressedImages = false;
    auto queryGmm = MockGmm::queryImgParams(getGmmHelper(), imgInfo, true);
    auto *queryResourceDesc = &queryGmm->resourceCreateDesc;

    EXPECT_FALSE(queryResourceDesc->flags.linear);
    EXPECT_TRUE(queryResourceDesc->compression.ccs);
    EXPECT_TRUE(queryResourceDesc->compression.unifiedAuxSurface);
    EXPECT_TRUE(queryResourceDesc->compression.indirectClearColor);
    EXPECT_TRUE(queryGmm->isCompressionEnabled());

    debugManager.flags.RenderCompressedImagesEnabled.set(0);
    queryGmm = MockGmm::queryImgParams(getGmmHelper(), imgInfo, true);
    queryResourceDesc = &queryGmm->resourceCreateDesc;

    EXPECT_FALSE(queryResourceDesc->compression.ccs);
    EXPECT_FALSE(queryResourceDesc->compression.unifiedAuxSurface);
    EXPECT_FALSE(queryResourceDesc->compression.indirectClearColor);
    EXPECT_FALSE(queryGmm->isCompressionEnabled());
}
