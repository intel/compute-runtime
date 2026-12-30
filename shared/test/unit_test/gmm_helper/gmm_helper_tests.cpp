/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/gmm_helper/adapter_bdf.h"
#include "shared/source/gmm_helper/cache_settings_helper.h"
#include "shared/source/gmm_helper/gmm_format.h"
#include "shared/source/gmm_helper/gmm_format_helper.h"
#include "shared/source/gmm_helper/gmm_helper.h"
#include "shared/source/gmm_helper/gmm_resource_create_desc.h"
#include "shared/source/gmm_helper/gmm_resource_create_desc_helper.h"
#include "shared/source/gmm_helper/gmm_resource_usage_helper.h"
#include "shared/source/gmm_helper/gmm_resource_usage_type.h"
#include "shared/source/helpers/aligned_memory.h"
#include "shared/source/helpers/gfx_core_helper.h"
#include "shared/source/helpers/image_plane.h"
#include "shared/source/helpers/ptr_math.h"
#include "shared/test/common/fixtures/mock_execution_environment_gmm_fixture.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/helpers/gtest_helpers.h"
#include "shared/test/common/helpers/raii_product_helper.h"
#include "shared/test/common/helpers/stream_capture.h"
#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/mocks/mock_device.h"
#include "shared/test/common/mocks/mock_gmm.h"
#include "shared/test/common/mocks/mock_gmm_client_context.h"
#include "shared/test/common/mocks/mock_gmm_resource_info.h"
#include "shared/test/common/mocks/mock_memory_manager.h"
#include "shared/test/common/mocks/mock_product_helper.h"
#include "shared/test/common/test_macros/hw_test.h"

#include <array>

using MockExecutionEnvironmentGmmFixtureTest = Test<NEO::MockExecutionEnvironmentGmmFixture>;

using namespace ::testing;

using namespace NEO;

namespace NEO {
extern GMM_INIT_IN_ARGS passedInputArgs;
extern GT_SYSTEM_INFO passedGtSystemInfo;
extern SKU_FEATURE_TABLE passedFtrTable;
extern WA_TABLE passedWaTable;
extern bool copyInputArgs;

} // namespace NEO

TEST(GmmHelperTest, WhenInitializingGmmHelperThenCorrectAddressWidthIsSet) {
    auto hwInfo = *defaultHwInfo;
    {
        hwInfo.capabilityTable.gpuAddressSpace = maxNBitValue(48);
        MockExecutionEnvironment executionEnvironment{&hwInfo};
        auto gmmHelper = executionEnvironment.rootDeviceEnvironments[0]->getGmmHelper();

        auto addressWidth = gmmHelper->getAddressWidth();
        EXPECT_EQ(48u, addressWidth);
    }
    {
        hwInfo.capabilityTable.gpuAddressSpace = maxNBitValue(36);
        MockExecutionEnvironment executionEnvironment{&hwInfo};
        auto gmmHelper = executionEnvironment.rootDeviceEnvironments[0]->getGmmHelper();

        auto addressWidth = gmmHelper->getAddressWidth();
        EXPECT_EQ(48u, addressWidth);
    }
    {
        hwInfo.capabilityTable.gpuAddressSpace = maxNBitValue(57);
        MockExecutionEnvironment executionEnvironment{&hwInfo};
        auto gmmHelper = executionEnvironment.rootDeviceEnvironments[0]->getGmmHelper();
        auto addressWidth = gmmHelper->getAddressWidth();
        EXPECT_EQ(57u, addressWidth);
    }
}

struct GmmHelperTests : public MockExecutionEnvironmentGmmFixtureTest {
    void SetUp() override {
        MockExecutionEnvironmentGmmFixture::setUp();
        rootDeviceEnvironment = executionEnvironment->rootDeviceEnvironments[0].get();
        localPlatformDevice = rootDeviceEnvironment->getMutableHardwareInfo();
        gmmHelper = rootDeviceEnvironment->getGmmHelper();
    }
    RootDeviceEnvironment *rootDeviceEnvironment = nullptr;
    HardwareInfo *localPlatformDevice = nullptr;
    GmmHelper *gmmHelper = nullptr;
};

TEST_F(GmmHelperTests, WhenGmmIsCreatedThenAllResourceAreCreated) {
    void *pSysMem = reinterpret_cast<void *>(0x1000);
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    std::unique_ptr<Gmm> gmm(new Gmm(getGmmHelper(), pSysMem, 4096, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements));

    ASSERT_TRUE(gmm->gmmResourceInfo.get() != nullptr);

    void *pGmmSysMem = gmm->gmmResourceInfo->getSystemMemPointer();
    auto *gmmResourceDesc = &gmm->resourceCreateDesc;
    EXPECT_FALSE(gmmResourceDesc->flags.noRestriction);
    EXPECT_TRUE(pSysMem == pGmmSysMem);
}

TEST_F(GmmHelperTests, GivenUncacheableWhenGmmIsCreatedThenAllResourceAreCreated) {
    void *pSysMem = reinterpret_cast<void *>(0x1000);

    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    std::unique_ptr<Gmm> gmm(new Gmm(getGmmHelper(), pSysMem, 4096, 0, GmmResourceUsageType::oclBufferCsrUc, {}, gmmRequirements));

    ASSERT_TRUE(gmm->gmmResourceInfo.get() != nullptr);

    void *pGmmSysMem = gmm->gmmResourceInfo->getSystemMemPointer();
    auto *gmmResourceDesc = &gmm->resourceCreateDesc;
    EXPECT_FALSE(gmmResourceDesc->flags.noRestriction);
    EXPECT_TRUE(pSysMem == pGmmSysMem);
    EXPECT_EQ(GmmResourceUsageType::oclBufferCsrUc, gmmResourceDesc->usage);
}

TEST_F(GmmHelperTests, givenHostPointerWithHighestBitSetWhenGmmIsCreatedThenItHasTheSameAddress) {
    uintptr_t addressWithHighestBitSet = 0xffff0000;
    auto address = reinterpret_cast<void *>(addressWithHighestBitSet);

    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    std::unique_ptr<Gmm> gmm(new Gmm(getGmmHelper(), address, 4096, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements));
    auto *gmmResourceDesc = &gmm->resourceCreateDesc;
    EXPECT_EQ(address, gmmResourceDesc->existingSysMem);
}

TEST_F(GmmHelperTests, GivenBufferSizeLargerThenMaxPitchWhenAskedForGmmCreationThenGmmResourceIsCreatedWithNoRestrictionsFlag) {
    auto maxSize = static_cast<size_t>(GmmHelper::maxPossiblePitch);

    auto sysMem = reinterpret_cast<void *>(0x1000);

    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    Gmm gmmRes(getGmmHelper(), sysMem, maxSize, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements);

    ASSERT_NE(nullptr, gmmRes.gmmResourceInfo);

    auto *gmmResourceDesc = &gmmRes.resourceCreateDesc;
    EXPECT_TRUE(gmmResourceDesc->flags.noRestriction);
}

TEST_F(GmmHelperTests, givenGmmCreatedFromExistingGmmThenHelperDoesNotReleaseParentGmm) {
    auto size = 4096u;
    void *incomingPtr = (void *)0x1000;

    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    auto gmmRes = new Gmm(getGmmHelper(), incomingPtr, size, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements);
    auto gmmRes2 = new Gmm(getGmmHelper(), std::unique_ptr<GmmResourceInfo>(GmmResourceInfo::create(getGmmHelper()->getClientContext(), *gmmRes->gmmResourceInfo, false)));
    auto gmmRes3 = new Gmm(getGmmHelper(), std::unique_ptr<GmmResourceInfo>(GmmResourceInfo::create(getGmmHelper()->getClientContext(), *gmmRes2->gmmResourceInfo, false)));

    // copy is being made
    EXPECT_NE(gmmRes2->gmmResourceInfo->peekHandle(), gmmRes->gmmResourceInfo->peekGmmResourceInfo());
    EXPECT_NE(gmmRes3->gmmResourceInfo->peekHandle(), gmmRes2->gmmResourceInfo->peekGmmResourceInfo());

    auto allocationSize = gmmRes->gmmResourceInfo->getSizeAllocation();
    EXPECT_NE(0u, allocationSize);
    EXPECT_EQ(allocationSize, gmmRes2->gmmResourceInfo->getSizeAllocation());
    EXPECT_EQ(allocationSize, gmmRes3->gmmResourceInfo->getSizeAllocation());

    // now delete parent GMM and query child, this shouldn't fail
    delete gmmRes;
    EXPECT_EQ(allocationSize, gmmRes2->gmmResourceInfo->getSizeAllocation());

    delete gmmRes2;
    EXPECT_EQ(allocationSize, gmmRes3->gmmResourceInfo->getSizeAllocation());

    delete gmmRes3;
}

TEST_F(GmmHelperTests, givenResourceInfoWhenGmmIsCreatedWithItsOwnershipThenGmmUsesThisResourceInfo) {
    MockGmm sourceGmm(getGmmHelper());
    auto resourceInfo = std::unique_ptr<GmmResourceInfo>(GmmResourceInfo::create(getGmmHelper()->getClientContext(), *sourceGmm.gmmResourceInfo, false));
    auto expectedResourceInfo = resourceInfo.get();

    Gmm gmm(getGmmHelper(), std::move(resourceInfo));

    EXPECT_EQ(expectedResourceInfo, gmm.gmmResourceInfo.get());
}

TEST_F(GmmHelperTests, GivenInvalidImageSizeWhenQueryingImgParamsThenImageInfoReturnsSizeZero) {
    ImageDescriptor imgDesc = {};
    imgDesc.imageType = ImageType::image1D;

    auto imgInfo = MockGmm::initImgInfo(imgDesc, 0, nullptr);
    auto queryGmm = MockGmm::queryImgParams(getGmmHelper(), imgInfo, false);

    EXPECT_EQ(imgInfo.size, 0u);
}

TEST_F(GmmHelperTests, GivenInvalidImageTypeWhenQueryingImgParamsThenExceptionIsThrown) {
    ImageDescriptor imgDesc = {};
    imgDesc.imageWidth = 10;
    imgDesc.imageType = ImageType::invalid;
    auto imgInfo = MockGmm::initImgInfo(imgDesc, 0, nullptr);

    EXPECT_THROW(MockGmm::queryImgParams(getGmmHelper(), imgInfo, false), std::exception);
}

TEST_F(GmmHelperTests, givenZeroRenderPitchWhenQueryingImageParamsThenRowPitchIsComputedFromBaseWidth) {
    ImageDescriptor imgDesc = {};
    imgDesc.imageType = ImageType::image2D;
    imgDesc.imageWidth = 17;
    imgDesc.imageHeight = 17;
    auto imgInfo = MockGmm::initImgInfo(imgDesc, 0, nullptr);
    auto gmm = MockGmm::queryImgParams(getGmmHelper(), imgInfo, false);
    auto resourceInfo = static_cast<MockGmmResourceInfo *>(gmm->gmmResourceInfo.get());
    resourceInfo->overrideReturnedRenderPitch(0u);

    gmm->queryImageParams(imgInfo);

    EXPECT_EQ(alignUp(resourceInfo->getBaseWidth(), resourceInfo->getHAlign()) * (resourceInfo->getBitsPerPixel() >> 3), imgInfo.rowPitch);
}

TEST_F(GmmHelperTests, WhenQueryingImgParamsThenCorrectValuesAreReturned) {
    ImageDescriptor imgDesc = {};
    imgDesc.imageType = ImageType::image3D;
    imgDesc.imageWidth = 17;
    imgDesc.imageHeight = 17;
    imgDesc.imageDepth = 17;
    size_t pixelSize = 4;
    size_t minSize = imgDesc.imageWidth * imgDesc.imageHeight * imgDesc.imageDepth * pixelSize;

    auto imgInfo = MockGmm::initImgInfo(imgDesc, 0, nullptr);

    auto queryGmm = MockGmm::queryImgParams(getGmmHelper(), imgInfo, false);

    EXPECT_GT(imgInfo.size, minSize);
    EXPECT_GT(imgInfo.rowPitch, 0u);
    EXPECT_GT(imgInfo.slicePitch, 0u);
    EXPECT_GT(imgInfo.qPitch, 0u);

    const auto &hwInfo = *this->rootDeviceEnvironment->getHardwareInfo();

    auto *queryResourceDesc = &queryGmm->resourceCreateDesc;
    EXPECT_EQ(queryResourceDesc->type, GmmResourceType::image3D);
    EXPECT_TRUE(queryResourceDesc->flags.noGfxMemory);

    EXPECT_EQ(queryResourceDesc->usage, GmmResourceUsageType::oclImage);
    EXPECT_EQ(GmmFormat::r8g8b8a8Unorm, queryResourceDesc->format);
    EXPECT_TRUE(queryResourceDesc->flags.texture);
    EXPECT_EQ(queryResourceDesc->width, 17u);
    EXPECT_EQ(queryResourceDesc->height, 17u);
    EXPECT_EQ(queryResourceDesc->depth, 17u);
    EXPECT_EQ(queryResourceDesc->arraySize, 1u);
    EXPECT_EQ(!!queryResourceDesc->flags.hvAlign4Forced, hwInfo.caps.hvAlign4Required);
}

TEST_F(GmmHelperTests, givenWidthWhenCreatingResourceThenSetWidth64Field) {
    const void *dummyPtr = reinterpret_cast<void *>(0x123);
    size_t allocationSize = std::numeric_limits<size_t>::max();
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    Gmm gmm(getGmmHelper(), dummyPtr, allocationSize, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements);
    auto *gmmResourceDesc = &gmm.resourceCreateDesc;
    EXPECT_EQ(static_cast<uint64_t>(allocationSize), gmmResourceDesc->width);
}

TEST_F(GmmHelperTests, givenNullptrWhenGmmConstructorIsCalledThenNoGfxMemoryIsProperlySet) {
    void *pSysMem = nullptr;
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    std::unique_ptr<Gmm> gmm(new Gmm(getGmmHelper(), pSysMem, 4096, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements));

    auto *gmmResourceDesc = &gmm->resourceCreateDesc;
    EXPECT_TRUE(gmmResourceDesc->flags.noGfxMemory);
}

HWTEST_F(GmmHelperTests, givenGmmWithForceLocalMemThenNonLocalIsSetToFalse) {
    void *pSysMem = nullptr;
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    std::unique_ptr<Gmm> gmm(new Gmm(getGmmHelper(), pSysMem, 4096, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements));

    auto *gmmResourceDesc = &gmm->resourceCreateDesc;
    EXPECT_FALSE(gmmResourceDesc->flags.nonLocalOnly);
}

TEST_F(GmmHelperTests, givenPtrWhenGmmConstructorIsCalledThenNoGfxMemoryIsProperlySet) {
    void *pSysMem = reinterpret_cast<void *>(0x1111);
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    std::unique_ptr<Gmm> gmm(new Gmm(getGmmHelper(), pSysMem, 4096, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements));

    auto *gmmResourceDesc = &gmm->resourceCreateDesc;
    EXPECT_FALSE(gmmResourceDesc->flags.noGfxMemory);
}

TEST_F(GmmHelperTests, givenPlanarFormatsWhenQueryingImageParamsThenUvOffsetIsQueried) {
    ImageDescriptor imgDesc = {};
    imgDesc.imageType = ImageType::image2D;
    imgDesc.imageHeight = 4;
    imgDesc.imageWidth = 4;
    imgDesc.imageDepth = 1;

    SurfaceFormatInfo surfaceFormatNV12 = {GmmFormat::nv12, GFX3DSTATE_SURFACEFORMAT_PLANAR_420_8, 0, 1, 1, 1};
    SurfaceFormatInfo surfaceFormatP010 = {GmmFormat::p010, GFX3DSTATE_SURFACEFORMAT_PLANAR_420_8, 0, 1, 2, 2};

    auto imgInfo = MockGmm::initImgInfo(imgDesc, 0, &surfaceFormatNV12);
    imgInfo.yOffsetForUVPlane = 0;
    MockGmm::queryImgParams(getGmmHelper(), imgInfo, false);

    EXPECT_NE(0u, imgInfo.yOffsetForUVPlane);

    imgInfo = MockGmm::initImgInfo(imgDesc, 0, &surfaceFormatP010);
    imgInfo.yOffsetForUVPlane = 0;

    MockGmm::queryImgParams(getGmmHelper(), imgInfo, false);
    EXPECT_NE(0u, imgInfo.yOffsetForUVPlane);
}

TEST_F(GmmHelperTests, givenTilingModeSetToTileYWhenHwSupportsTilingThenTileYFlagIsSet) {
    ImageDescriptor imgDesc = {};
    imgDesc.imageType = ImageType::image2D;
    imgDesc.imageWidth = 4;
    imgDesc.imageHeight = 4;
    imgDesc.imageDepth = 1;

    auto imgInfo = MockGmm::initImgInfo(imgDesc, 0, nullptr);
    imgInfo.linearStorage = false;
    auto gmm = std::make_unique<Gmm>(getGmmHelper(), imgInfo, StorageInfo{}, false);

    auto *gmmResourceDesc = &gmm->resourceCreateDesc;
    EXPECT_FALSE(gmmResourceDesc->flags.linear);
    EXPECT_NE(ImageTilingMode::tiledY, gmmResourceDesc->tiling);
}

TEST_F(GmmHelperTests, givenTilingModeSetToNonTiledWhenCreatingGmmThenLinearFlagIsSet) {
    ImageDescriptor imgDesc = {};
    imgDesc.imageType = ImageType::image2D;
    imgDesc.imageWidth = 4;
    imgDesc.imageHeight = 4;
    imgDesc.imageDepth = 1;

    auto imgInfo = MockGmm::initImgInfo(imgDesc, 0, nullptr);
    imgInfo.linearStorage = true;
    auto gmm = std::make_unique<Gmm>(getGmmHelper(), imgInfo, StorageInfo{}, false);

    auto *gmmResourceDesc = &gmm->resourceCreateDesc;
    EXPECT_TRUE(gmmResourceDesc->flags.linear);
    EXPECT_NE(ImageTilingMode::tiledY, gmmResourceDesc->tiling);
}

using GmmCanonizeTests = GmmHelperTests;

TEST_F(GmmCanonizeTests, WhenCanonizingThenCorrectAddressIsReturned) {
    auto &hwInfo = *rootDeviceEnvironment->getMutableHardwareInfo();

    // 48 bit - canonize to 48 bit
    hwInfo.capabilityTable.gpuAddressSpace = maxNBitValue(48); // 0x0000FFFFFFFFFFFF;
    rootDeviceEnvironment->gmmHelper.reset();
    rootDeviceEnvironment->initGmm();
    gmmHelper = rootDeviceEnvironment->getGmmHelper();

    uint64_t testAddr1 = 0x7777777777777777;
    uint64_t goodAddr1 = 0x0000777777777777;
    EXPECT_EQ(gmmHelper->canonize(testAddr1), goodAddr1);

    uint64_t testAddr2 = 0x7FFFFFFFFFFFFFFF;
    uint64_t goodAddr2 = 0xFFFFFFFFFFFFFFFF;
    EXPECT_EQ(gmmHelper->canonize(testAddr2), goodAddr2);

    // 36 bit - also canonize to 48 bit
    hwInfo.capabilityTable.gpuAddressSpace = maxNBitValue(36); // 0x0000000FFFFFFFFF;
    rootDeviceEnvironment->gmmHelper.reset();
    rootDeviceEnvironment->initGmm();
    gmmHelper = rootDeviceEnvironment->getGmmHelper();

    EXPECT_EQ(gmmHelper->canonize(testAddr1), goodAddr1);
    EXPECT_EQ(gmmHelper->canonize(testAddr2), goodAddr2);
}

TEST_F(GmmCanonizeTests, WhenDecanonizingThenCorrectAddressIsReturned) {
    auto &hwInfo = *rootDeviceEnvironment->getMutableHardwareInfo();

    // 48 bit - decanonize to 48 bit
    hwInfo.capabilityTable.gpuAddressSpace = maxNBitValue(48); // 0x0000FFFFFFFFFFFF;
    rootDeviceEnvironment->gmmHelper.reset();
    rootDeviceEnvironment->initGmm();
    gmmHelper = rootDeviceEnvironment->getGmmHelper();

    uint64_t testAddr1 = 0x7777777777777777;
    uint64_t goodAddr1 = 0x0000777777777777;
    EXPECT_EQ(gmmHelper->decanonize(testAddr1), goodAddr1);

    uint64_t testAddr2 = 0x7FFFFFFFFFFFFFFF;
    uint64_t goodAddr2 = 0x0000FFFFFFFFFFFF;
    EXPECT_EQ(gmmHelper->decanonize(testAddr2), goodAddr2);

    // 36 bit - also decanonize to 48 bit
    hwInfo.capabilityTable.gpuAddressSpace = maxNBitValue(36); // 0x0000000FFFFFFFFF;
    rootDeviceEnvironment->gmmHelper.reset();
    rootDeviceEnvironment->initGmm();
    gmmHelper = rootDeviceEnvironment->getGmmHelper();

    EXPECT_EQ(gmmHelper->decanonize(testAddr1), goodAddr1);
    EXPECT_EQ(gmmHelper->decanonize(testAddr2), goodAddr2);
}

TEST_F(GmmCanonizeTests, WhenCheckingIsValidCanonicalGpuAddressThenOnlyValidAddressesReturnTrue) {
    auto &hwInfo = *rootDeviceEnvironment->getMutableHardwareInfo();

    // 48 bit
    hwInfo.capabilityTable.gpuAddressSpace = maxNBitValue(48); // 0x0000FFFFFFFFFFFF;
    rootDeviceEnvironment->gmmHelper.reset();
    rootDeviceEnvironment->initGmm();
    gmmHelper = rootDeviceEnvironment->getGmmHelper();

    uint64_t testAddr1 = 0x0000400000000000;
    EXPECT_TRUE(gmmHelper->isValidCanonicalGpuAddress(testAddr1));

    uint64_t testAddr2 = 0x00000f5670000000;
    EXPECT_TRUE(gmmHelper->isValidCanonicalGpuAddress(testAddr2));

    uint64_t testAddr3 = 0x0000800000000000;
    EXPECT_FALSE(gmmHelper->isValidCanonicalGpuAddress(testAddr3));

    uint64_t testAddr4 = 0xff00ffff00000000;
    EXPECT_FALSE(gmmHelper->isValidCanonicalGpuAddress(testAddr4));

    // 36 bit
    hwInfo.capabilityTable.gpuAddressSpace = maxNBitValue(36); // 0x0000000FFFFFFFFF;
    rootDeviceEnvironment->gmmHelper.reset();
    rootDeviceEnvironment->initGmm();
    gmmHelper = rootDeviceEnvironment->getGmmHelper();

    uint64_t testAddr5 = 0x0000000400000000;
    EXPECT_TRUE(gmmHelper->isValidCanonicalGpuAddress(testAddr5));

    uint64_t testAddr6 = 0x00000004ff000000;
    EXPECT_TRUE(gmmHelper->isValidCanonicalGpuAddress(testAddr6));

    uint64_t testAddr7 = 0x0000000800000000;
    EXPECT_TRUE(gmmHelper->isValidCanonicalGpuAddress(testAddr7));

    uint64_t testAddr8 = 0xff00000400000000;
    EXPECT_FALSE(gmmHelper->isValidCanonicalGpuAddress(testAddr8));

    // 57 bit
    hwInfo.capabilityTable.gpuAddressSpace = maxNBitValue(57); // 0x01FFFFFFFFFFFFFFF;
    rootDeviceEnvironment->gmmHelper.reset();
    rootDeviceEnvironment->initGmm();
    gmmHelper = rootDeviceEnvironment->getGmmHelper();

    uint64_t testAddr9 = 0x0080000000000000;
    EXPECT_TRUE(gmmHelper->isValidCanonicalGpuAddress(testAddr9));

    uint64_t testAddr10 = 0x00000004ff000000;
    EXPECT_TRUE(gmmHelper->isValidCanonicalGpuAddress(testAddr10));

    uint64_t testAddr11 = 0x0000000800000000;
    EXPECT_TRUE(gmmHelper->isValidCanonicalGpuAddress(testAddr11));

    uint64_t testAddr12 = 0xfe00fff400000000;
    EXPECT_FALSE(gmmHelper->isValidCanonicalGpuAddress(testAddr12));

    uint64_t testAddr13 = 0xfe008ff400000000;
    EXPECT_FALSE(gmmHelper->isValidCanonicalGpuAddress(testAddr13));
}

TEST_F(GmmHelperTests, givenMipmapedInputWhenAskedForHalingThenNonDefaultValueIsReturned) {
    ImageDescriptor imgDesc = {};
    imgDesc.imageType = ImageType::image2D;
    imgDesc.imageWidth = 60;
    imgDesc.imageHeight = 40;
    imgDesc.imageDepth = 1;
    int mipLevel = 5;

    auto imgInfo = MockGmm::initImgInfo(imgDesc, mipLevel, nullptr);

    auto queryGmm = MockGmm::queryImgParams(getGmmHelper(), imgInfo, false);

    auto *queryResourceDesc = &queryGmm->resourceCreateDesc;
    EXPECT_EQ(static_cast<int>(queryResourceDesc->maxLod), mipLevel);
}

struct GmmMediaCompressedTests : public GmmHelperTests {
    void SetUp() override {
        GmmHelperTests::SetUp();
        StorageInfo info;
        GmmRequirements gmmRequirements{};
        gmmRequirements.allowLargePages = true;
        gmmRequirements.preferCompressed = true;
        gmm = std::make_unique<Gmm>(getGmmHelper(), nullptr, 4, 0, GmmResourceUsageType::oclBuffer, info, gmmRequirements);
        flags = &static_cast<MockGmmResourceInfo *>(gmm->gmmResourceInfo.get())->mockResourceCreateParams.Flags;
        flags->Gpu.CCS = true;
        flags->Gpu.UnifiedAuxSurface = true;
        flags->Info.NotCompressed = 0;
    }
    std::unique_ptr<Gmm> gmm;
    GMM_RESOURCE_FLAG *flags;
};

TEST_F(GmmMediaCompressedTests, givenMediaCompressedThenUnifiedAuxTranslationCapableIsTrue) {
    flags->Info.MediaCompressed = true;
    flags->Info.RenderCompressed = false;

    EXPECT_TRUE(gmm->unifiedAuxTranslationCapable());
}

TEST_F(GmmMediaCompressedTests, givenRenderCompressedThenUnifiedAuxTranslationCapableIsTrue) {
    flags->Info.MediaCompressed = false;
    flags->Info.RenderCompressed = true;

    EXPECT_TRUE(gmm->unifiedAuxTranslationCapable());
}

TEST_F(GmmMediaCompressedTests, givenMediaAndRenderCompressedThenUnifiedAuxTranslationCapableThrowsException) {
    flags->Info.MediaCompressed = true;
    flags->Info.RenderCompressed = true;

    EXPECT_THROW(gmm->unifiedAuxTranslationCapable(), std::exception);
}

TEST_F(GmmMediaCompressedTests, givenNotMediaAndNotRenderCompressedThenUnifiedAuxTranslationCapableIsFalse) {
    flags->Info.MediaCompressed = false;
    flags->Info.RenderCompressed = false;

    EXPECT_FALSE(gmm->unifiedAuxTranslationCapable());
}

TEST_F(GmmHelperTests, GivenPlaneWhenCopyingResourceBltThenResourceIsCopiedCorrectly) {
    ImageDescriptor imgDesc = {};
    imgDesc.imageType = ImageType::image3D;
    imgDesc.imageWidth = 17;
    imgDesc.imageHeight = 17;
    imgDesc.imageDepth = 17;

    auto imgInfo = MockGmm::initImgInfo(imgDesc, 0, nullptr);

    auto gmm = MockGmm::queryImgParams(getGmmHelper(), imgInfo, false);
    auto mockResInfo = static_cast<MockGmmResourceInfo *>(gmm->gmmResourceInfo.get());

    GmmCpuBltParams &requestedCpuBlt = mockResInfo->requestedCpuBltParams;
    mockResInfo->cpuBltCalled = 0u;
    GmmCpuBltParams expectedCpuBlt = {};
    char sys(0), gpu(0);
    uint32_t pitch = 300;
    uint32_t height = 400;
    uint8_t upload = 1u;

    expectedCpuBlt.sysData = &sys;
    expectedCpuBlt.gpuData = &gpu;
    expectedCpuBlt.sysRowPitch = pitch;
    expectedCpuBlt.upload = true;
    expectedCpuBlt.sysBufferSize = pitch * height;

    // plane Y
    auto retVal = gmm->resourceCopyBlt(&sys, &gpu, pitch, height, upload, ImagePlane::planeY);
    EXPECT_EQ(1u, retVal);
    EXPECT_EQ(expectedCpuBlt, requestedCpuBlt);
    EXPECT_EQ(1u, mockResInfo->cpuBltCalled);

    // no-plane
    retVal = gmm->resourceCopyBlt(&sys, &gpu, pitch, height, upload, ImagePlane::noPlane);
    EXPECT_EQ(1u, retVal);
    EXPECT_EQ(expectedCpuBlt, requestedCpuBlt);
    EXPECT_EQ(2u, mockResInfo->cpuBltCalled);

    // plane UV
    expectedCpuBlt.sysData = ptrOffset(&sys, height * pitch * 2u);
    retVal = gmm->resourceCopyBlt(&sys, &gpu, pitch, height, upload, ImagePlane::planeUV);
    EXPECT_EQ(1u, retVal);
    EXPECT_EQ(expectedCpuBlt, requestedCpuBlt);
    EXPECT_EQ(3u, mockResInfo->cpuBltCalled);

    // plane V
    expectedCpuBlt.sysData = ptrOffset(&sys, height * pitch * 2u);
    expectedCpuBlt.sysRowPitch = pitch / 2;
    expectedCpuBlt.sysBufferSize = expectedCpuBlt.sysRowPitch * height;
    retVal = gmm->resourceCopyBlt(&sys, &gpu, pitch, height, upload, ImagePlane::planeV);
    EXPECT_EQ(1u, retVal);
    EXPECT_EQ(expectedCpuBlt, requestedCpuBlt);
    EXPECT_EQ(4u, mockResInfo->cpuBltCalled);

    // plane U
    expectedCpuBlt.sysData = ptrOffset(&sys, height * pitch * 2u + height * pitch / 2u);
    expectedCpuBlt.sysRowPitch = pitch / 2;
    expectedCpuBlt.sysBufferSize = expectedCpuBlt.sysRowPitch * height;
    retVal = gmm->resourceCopyBlt(&sys, &gpu, pitch, height, upload, ImagePlane::planeU);
    EXPECT_EQ(1u, retVal);
    EXPECT_EQ(expectedCpuBlt, requestedCpuBlt);
    EXPECT_EQ(5u, mockResInfo->cpuBltCalled);
}

TEST_F(GmmHelperTests, givenAllValidFlagsWhenAskedForUnifiedAuxTranslationCapabilityThenReturnTrue) {
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    auto gmm = std::unique_ptr<Gmm>(new Gmm(getGmmHelper(), nullptr, 1, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements));
    auto mockResource = reinterpret_cast<MockGmmResourceInfo *>(gmm->gmmResourceInfo.get());

    mockResource->setUnifiedAuxTranslationCapable();
    EXPECT_TRUE(mockResource->isCCS());
    EXPECT_EQ(1u, mockResource->mockResourceCreateParams.Flags.Gpu.UnifiedAuxSurface);
    EXPECT_EQ(GmmCompressionType::render, mockResource->getCompressionType());

    EXPECT_TRUE(gmm->unifiedAuxTranslationCapable());
}

TEST_F(GmmHelperTests, givenDebugFlagSetWhenCreatingResourceThenPrintCompressionParams) {
    DebugManagerStateRestore restore;
    debugManager.flags.PrintGmmCompressionParams.set(true);

    StreamCapture capture;
    capture.captureStdout();

    StorageInfo storageInfo;
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = true;
    auto gmm = std::make_unique<Gmm>(getGmmHelper(), nullptr, 1, 0, GmmResourceUsageType::oclBuffer, storageInfo, gmmRequirements);
    auto *gmmResourceDesc = &gmm->resourceCreateDesc;
    auto &compression = gmmResourceDesc->compression;

    std::string output = capture.getCapturedStdout();
    ASSERT_NE(0u, output.size());

    char expectedStr[512] = {};
    snprintf(expectedStr, 512, "\nGmm Resource compression params: \n\tFlags.Gpu.CCS: %u\n\tFlags.Gpu.UnifiedAuxSurface: %u\n\tFlags.Info.RenderCompressed: %u",
             compression.ccs, compression.unifiedAuxSurface, compression.renderCompressed);

    EXPECT_TRUE(hasSubstr(output, std::string(expectedStr)));
}

TEST_F(GmmHelperTests, givenDebugFlagSetWhenCreatingImageResourceThenPrintCompressionParams) {
    DebugManagerStateRestore restore;
    debugManager.flags.PrintGmmCompressionParams.set(true);

    ImageDescriptor imgDesc = {};
    imgDesc.imageType = ImageType::image3D;
    imgDesc.imageWidth = 17;
    imgDesc.imageHeight = 17;
    imgDesc.imageDepth = 17;

    StreamCapture capture;
    capture.captureStdout();

    auto imgInfo = MockGmm::initImgInfo(imgDesc, 0, nullptr);

    auto gmm = MockGmm::queryImgParams(getGmmHelper(), imgInfo, true);
    auto *gmmResourceDesc = &gmm->resourceCreateDesc;
    auto &compression = gmmResourceDesc->compression;

    std::string output = capture.getCapturedStdout();
    ASSERT_NE(0u, output.size());

    char expectedStr[512] = {};
    snprintf(expectedStr, 512, "\nGmm Resource compression params: \n\tFlags.Gpu.CCS: %u\n\tFlags.Gpu.UnifiedAuxSurface: %u\n\tFlags.Info.RenderCompressed: %u",
             compression.ccs, compression.unifiedAuxSurface, compression.renderCompressed);

    EXPECT_TRUE(hasSubstr(output, std::string(expectedStr)));
}

TEST_F(GmmHelperTests, givenAlignmentValueWhenConstructingGmmThenSetAlignmentInResourceCreateObject) {
    const uint32_t alignment = 8096;
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    Gmm gmm{getGmmHelper(), nullptr, 1, alignment, GmmResourceUsageType::oclBuffer, {}, gmmRequirements};
    auto *gmmResourceDesc = &gmm.resourceCreateDesc;
    EXPECT_EQ(alignment, gmmResourceDesc->alignment);
}

TEST_F(GmmHelperTests, givenInvalidFlagsSetWhenAskedForUnifiedAuxTranslationCapabilityThenReturnFalse) {
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    auto gmm = std::unique_ptr<Gmm>(new Gmm(getGmmHelper(), nullptr, 1, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements));
    auto mockResource = reinterpret_cast<MockGmmResourceInfo *>(gmm->gmmResourceInfo.get());

    mockResource->mockResourceCreateParams.Flags.Gpu.CCS = 0;
    mockResource->mockResourceCreateParams.Flags.Info.RenderCompressed = 1;
    EXPECT_FALSE(gmm->unifiedAuxTranslationCapable()); // CCS == 0

    mockResource->mockResourceCreateParams.Flags.Gpu.CCS = 1;
    mockResource->mockResourceCreateParams.Flags.Info.RenderCompressed = 0;
    EXPECT_FALSE(gmm->unifiedAuxTranslationCapable()); // RenderCompressed == 0
}

TEST_F(GmmHelperTests, whenLargePagesAreExplicitlyAllowedAndUserPtrIsNullThenAllowOptimizationPadding) {
    size_t allocationSize = 128;
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    Gmm gmm(getGmmHelper(), nullptr, allocationSize, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements);
    auto *gmmResourceDesc = &gmm.resourceCreateDesc;
    EXPECT_FALSE(gmmResourceDesc->flags.noOptimizationPadding);
}

TEST_F(GmmHelperTests, whenLargePagesAreExplicitlyDisallowedButUserPtrIsNotNullThenAllowOptimizationPadding) {
    const void *dummyPtr = reinterpret_cast<void *>(0x123);
    size_t allocationSize = 128;
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = false;
    gmmRequirements.preferCompressed = false;
    Gmm gmm(getGmmHelper(), dummyPtr, allocationSize, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements);
    auto *gmmResourceDesc = &gmm.resourceCreateDesc;
    EXPECT_FALSE(gmmResourceDesc->flags.noOptimizationPadding);
}

TEST_F(GmmHelperTests, whenLargePagesAreExplicitlyDisallowedAndUserPtrIsNullThenDisableOptimizationPadding) {
    size_t allocationSize = 128;
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = false;
    gmmRequirements.preferCompressed = false;
    Gmm gmm(getGmmHelper(), nullptr, allocationSize, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements);
    auto *gmmResourceDesc = &gmm.resourceCreateDesc;
    EXPECT_TRUE(gmmResourceDesc->flags.noOptimizationPadding);
}

TEST_F(GmmHelperTests, givenSizeIsMisallignedTo64kbWhenForceDisablingLargePagesThenSizeIsPreserved) {
    const void *dummyPtr = reinterpret_cast<void *>(0x123);
    size_t allocationSize = 256U;
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = false;
    gmmRequirements.preferCompressed = false;
    Gmm gmm(getGmmHelper(), dummyPtr, allocationSize, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements);
    auto *gmmResourceDesc = &gmm.resourceCreateDesc;
    EXPECT_EQ(allocationSize, gmmResourceDesc->width);
}

TEST_F(GmmHelperTests, givenSizeIsAllignedTo64kbWhenForceDisablingLargePagesThenSizeIsAlteredToBreak64kbAlignment) {
    size_t allocationSize = MemoryConstants::pageSize64k;
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = false;
    gmmRequirements.preferCompressed = false;
    Gmm gmm(getGmmHelper(), nullptr, allocationSize, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements);
    auto *gmmResourceDesc = &gmm.resourceCreateDesc;
    EXPECT_EQ(allocationSize + MemoryConstants::pageSize, gmmResourceDesc->width);
}

TEST_F(GmmHelperTests, givenAdapterBdfWhenComparingMemoryLayoutThenDataMatchesOriginalStruct) {
    AdapterBdf local{};
    ADAPTER_BDF original{};

    local.bus = 0xAA;
    original.Bus = 0xAA;
    local.device = 0xBB;
    original.Device = 0xBB;
    local.function = 0xCC;
    original.Function = 0xCC;
    local.reserved = 0xDD;
    original.Reserved = 0xDD;

    EXPECT_EQ(local.data, original.Data);
}

TEST(GmmTest, givenHwInfoWhenDeviceIsCreatedThenSetThisHwInfoToGmmHelper) {
    std::unique_ptr<MockDevice> device(MockDevice::createWithNewExecutionEnvironment<MockDevice>(nullptr));
    EXPECT_EQ(&device->getHardwareInfo(), device->getGmmHelper()->getHardwareInfo());
}

TEST(GmmTest, givenAllocationTypeWhenGettingUsageTypeThenReturnCorrectValue) {
    MockExecutionEnvironment mockExecutionEnvironment{};
    const auto &productHelper = mockExecutionEnvironment.rootDeviceEnvironments[0]->getHelper<ProductHelper>();

    HardwareInfo hwInfo;
    hwInfo.capabilityTable.isIntegratedDevice = false;

    for (uint32_t i = 0; i < static_cast<uint32_t>(AllocationType::count); i++) {
        auto allocationType = static_cast<AllocationType>(i);
        auto uncachedGmmUsageType = hwInfo.caps.newCoherencyModelSupported ? GmmResourceUsageType::oclBufferCsrUc : GmmResourceUsageType::oclBufferCachelineMisaligned;
        for (auto forceUncached : {true, false}) {
            auto usage = CacheSettingsHelper::getGmmUsageType(allocationType, forceUncached, productHelper, hwInfo);
            auto expectedUsage = GmmResourceUsageType::unknown;

            switch (allocationType) {
            case AllocationType::constantSurface:
                expectedUsage = forceUncached ? uncachedGmmUsageType : GmmResourceUsageType::oclBufferConst;
                break;
            case AllocationType::image:
                expectedUsage = forceUncached ? uncachedGmmUsageType : GmmResourceUsageType::oclImage;
                break;
            case AllocationType::preemption:
                expectedUsage = forceUncached ? GmmResourceUsageType::oclBufferCsrUc : GmmResourceUsageType::oclBuffer;
                break;
            case AllocationType::internalHeap:
            case AllocationType::linearStream:
                expectedUsage = forceUncached ? GmmResourceUsageType::oclSystemMemoryBufferCachelineMisaligned : GmmResourceUsageType::oclStateHeapBuffer;
                break;
            case AllocationType::gpuTimestampDeviceBuffer:
            case AllocationType::timestampPacketTagBuffer:
                expectedUsage = (forceUncached || !productHelper.isNonCoherentTimestampsModeEnabled()) ? uncachedGmmUsageType
                                                                                                       : GmmResourceUsageType::oclBuffer;
                break;
            case AllocationType::bufferHostMemory:
            case AllocationType::externalHostPtr:
            case AllocationType::fillPattern:
            case AllocationType::internalHostMemory:
            case AllocationType::mapAllocation:
            case AllocationType::svmCpu:
            case AllocationType::svmZeroCopy:
            case AllocationType::tagBuffer:
            case AllocationType::printfSurface:
            case AllocationType::hostFunction:
                expectedUsage = forceUncached ? uncachedGmmUsageType : GmmResourceUsageType::oclSystemMemoryBuffer;
                break;
            default:
                expectedUsage = forceUncached ? uncachedGmmUsageType : GmmResourceUsageType::oclBuffer;
                break;
            }

            EXPECT_EQ(expectedUsage, usage);
        }
    }

    hwInfo.capabilityTable.isIntegratedDevice = true;

    for (uint32_t i = 0; i < static_cast<uint32_t>(AllocationType::count); i++) {
        auto allocationType = static_cast<AllocationType>(i);
        auto uncachedGmmUsageType = hwInfo.caps.newCoherencyModelSupported ? GmmResourceUsageType::oclBufferCsrUc : GmmResourceUsageType::oclBufferCachelineMisaligned;
        for (auto forceUncached : {true, false}) {
            auto usage = CacheSettingsHelper::getGmmUsageType(allocationType, forceUncached, productHelper, hwInfo);
            auto expectedUsage = GmmResourceUsageType::unknown;

            switch (allocationType) {
            case AllocationType::constantSurface:
                expectedUsage = forceUncached ? uncachedGmmUsageType : GmmResourceUsageType::oclBufferConst;
                break;
            case AllocationType::image:
                expectedUsage = forceUncached ? uncachedGmmUsageType : GmmResourceUsageType::oclImage;
                break;
            case AllocationType::preemption:
                expectedUsage = forceUncached ? GmmResourceUsageType::oclBufferCsrUc : GmmResourceUsageType::oclBuffer;
                break;
            case AllocationType::internalHeap:
            case AllocationType::linearStream:
                expectedUsage = forceUncached ? GmmResourceUsageType::oclSystemMemoryBufferCachelineMisaligned : GmmResourceUsageType::oclStateHeapBuffer;
                break;
            case AllocationType::gpuTimestampDeviceBuffer:
            case AllocationType::timestampPacketTagBuffer:
                expectedUsage = (forceUncached || !productHelper.isNonCoherentTimestampsModeEnabled()) ? uncachedGmmUsageType
                                                                                                       : GmmResourceUsageType::oclBuffer;
                break;
            case AllocationType::bufferHostMemory:
            case AllocationType::externalHostPtr:
            case AllocationType::fillPattern:
            case AllocationType::internalHostMemory:
            case AllocationType::mapAllocation:
            case AllocationType::svmCpu:
            case AllocationType::svmZeroCopy:
            case AllocationType::printfSurface:
                expectedUsage = forceUncached ? uncachedGmmUsageType : GmmResourceUsageType::oclSystemMemoryBuffer;
                break;
            case AllocationType::tagBuffer:
            case AllocationType::hostFunction:
                expectedUsage = forceUncached ? uncachedGmmUsageType : GmmResourceUsageType::oclBufferCsrUc;
                break;
            case AllocationType::semaphoreBuffer:
            case AllocationType::ringBuffer:
            case AllocationType::commandBuffer:
                if (forceUncached) {
                    expectedUsage = uncachedGmmUsageType;
                    break;
                }

                if (productHelper.isResourceUncachedForCS(allocationType)) {
                    expectedUsage = GmmResourceUsageType::oclBufferCsrUc;
                    break;
                } else if (allocationType == AllocationType::semaphoreBuffer) {
                    expectedUsage = GmmResourceUsageType::oclSystemMemoryBuffer;
                    break;
                }
                [[fallthrough]];
            default:
                expectedUsage = forceUncached ? uncachedGmmUsageType : GmmResourceUsageType::oclBuffer;
                break;
            }

            EXPECT_EQ(expectedUsage, usage);
        }
    }
}

TEST(GmmTest, givenAllocationTypeAndMitigatedDcFlushWhenGettingUsageTypeThenReturnCorrectValue) {
    DebugManagerStateRestore restorer;
    debugManager.flags.AllowDcFlush.set(0);
    MockExecutionEnvironment mockExecutionEnvironment{};
    const auto &productHelper = mockExecutionEnvironment.rootDeviceEnvironments[0]->getHelper<ProductHelper>();

    HardwareInfo hwInfo;
    hwInfo.capabilityTable.isIntegratedDevice = false;

    for (uint32_t i = 0; i < static_cast<uint32_t>(AllocationType::count); i++) {
        auto allocationType = static_cast<AllocationType>(i);
        auto usage = CacheSettingsHelper::getGmmUsageType(allocationType, false, productHelper, hwInfo);
        auto expectedUsage = GmmResourceUsageType::unknown;

        switch (allocationType) {
        case AllocationType::constantSurface:
            expectedUsage = GmmResourceUsageType::oclBufferConst;
            break;
        case AllocationType::image:
            expectedUsage = GmmResourceUsageType::oclImage;
            break;
        case AllocationType::internalHeap:
        case AllocationType::linearStream:
            expectedUsage = GmmResourceUsageType::oclStateHeapBuffer;
            break;
        case AllocationType::bufferHostMemory:
        case AllocationType::externalHostPtr:
        case AllocationType::fillPattern:
        case AllocationType::internalHostMemory:
        case AllocationType::mapAllocation:
        case AllocationType::svmCpu:
        case AllocationType::svmZeroCopy:
        case AllocationType::tagBuffer:
        case AllocationType::printfSurface:
        case AllocationType::hostFunction:
            expectedUsage = GmmResourceUsageType::oclSystemMemoryBuffer;
            break;
        default:
            expectedUsage = GmmResourceUsageType::oclBuffer;
            break;
        }

        EXPECT_EQ(expectedUsage, usage);
    }

    hwInfo.capabilityTable.isIntegratedDevice = true;

    for (uint32_t i = 0; i < static_cast<uint32_t>(AllocationType::count); i++) {
        auto allocationType = static_cast<AllocationType>(i);
        auto usage = CacheSettingsHelper::getGmmUsageType(allocationType, false, productHelper, hwInfo);
        auto expectedUsage = GmmResourceUsageType::unknown;

        switch (allocationType) {
        case AllocationType::constantSurface:
            expectedUsage = GmmResourceUsageType::oclBufferConst;
            break;
        case AllocationType::image:
            expectedUsage = GmmResourceUsageType::oclImage;
            break;
        case AllocationType::internalHeap:
        case AllocationType::linearStream:
            expectedUsage = GmmResourceUsageType::oclStateHeapBuffer;
            break;
        case AllocationType::bufferHostMemory:
        case AllocationType::externalHostPtr:
        case AllocationType::fillPattern:
        case AllocationType::internalHostMemory:
        case AllocationType::mapAllocation:
        case AllocationType::svmCpu:
        case AllocationType::svmZeroCopy:
        case AllocationType::printfSurface:
            expectedUsage = GmmResourceUsageType::oclSystemMemoryBuffer;
            break;
        case AllocationType::tagBuffer:
        case AllocationType::hostFunction:
            expectedUsage = GmmResourceUsageType::oclBufferCsrUc;
            break;
        case AllocationType::semaphoreBuffer:
        case AllocationType::ringBuffer:
        case AllocationType::commandBuffer:
            if (productHelper.isResourceUncachedForCS(allocationType)) {
                expectedUsage = GmmResourceUsageType::oclBufferCsrUc;
                break;
            } else if (allocationType == AllocationType::semaphoreBuffer) {
                expectedUsage = GmmResourceUsageType::oclSystemMemoryBuffer;
                break;
            }
            [[fallthrough]];
        default:
            expectedUsage = GmmResourceUsageType::oclBuffer;
            break;
        }

        EXPECT_EQ(expectedUsage, usage);
    }
}

TEST(GmmTest, whenTimestampAllocationsAreQueriedThenCorrectBufferPolicyIsReturned) {
    const auto &hwInfo = *defaultHwInfo;
    DebugManagerStateRestore restorer;
    MockExecutionEnvironment mockExecutionEnvironment{};
    const auto &productHelper = mockExecutionEnvironment.rootDeviceEnvironments[0]->getHelper<ProductHelper>();
    auto uncachedType = hwInfo.caps.newCoherencyModelSupported ? GmmResourceUsageType::oclBufferCsrUc : GmmResourceUsageType::oclBufferCachelineMisaligned;
    auto expectedUsage = uncachedType;
    if (productHelper.isNonCoherentTimestampsModeEnabled()) {
        expectedUsage = GmmResourceUsageType::oclBuffer;
    }
    EXPECT_EQ(expectedUsage, CacheSettingsHelper::getGmmUsageType(AllocationType::gpuTimestampDeviceBuffer, false, productHelper, hwInfo));
    EXPECT_EQ(expectedUsage, CacheSettingsHelper::getGmmUsageType(AllocationType::timestampPacketTagBuffer, false, productHelper, hwInfo));

    debugManager.flags.ForceNonCoherentModeForTimestamps.set(0);
    EXPECT_EQ(uncachedType, CacheSettingsHelper::getGmmUsageType(AllocationType::gpuTimestampDeviceBuffer, false, productHelper, hwInfo));
    EXPECT_EQ(uncachedType, CacheSettingsHelper::getGmmUsageType(AllocationType::timestampPacketTagBuffer, false, productHelper, hwInfo));

    debugManager.flags.ForceNonCoherentModeForTimestamps.set(1);
    EXPECT_EQ(GmmResourceUsageType::oclBuffer, CacheSettingsHelper::getGmmUsageType(AllocationType::gpuTimestampDeviceBuffer, false, productHelper, hwInfo));
    EXPECT_EQ(GmmResourceUsageType::oclBuffer, CacheSettingsHelper::getGmmUsageType(AllocationType::timestampPacketTagBuffer, false, productHelper, hwInfo));
}

TEST(GmmTest, givenForceAllResourcesUncachedFlagSetWhenGettingUsageTypeThenReturnUncached) {
    const auto &hwInfo = *defaultHwInfo;
    DebugManagerStateRestore restore;
    debugManager.flags.ForceAllResourcesUncached.set(true);
    MockExecutionEnvironment mockExecutionEnvironment{};
    const auto &productHelper = mockExecutionEnvironment.rootDeviceEnvironments[0]->getHelper<ProductHelper>();

    for (uint32_t i = 0; i < static_cast<uint32_t>(AllocationType::count); i++) {
        auto allocationType = static_cast<AllocationType>(i);

        auto usage = CacheSettingsHelper::getGmmUsageType(allocationType, false, productHelper, hwInfo);

        auto expectedUsage = GmmResourceUsageType::oclBufferCachelineMisaligned;
        if (hwInfo.caps.newCoherencyModelSupported) {
            expectedUsage = GmmResourceUsageType::oclBufferCsrUc;
        }
        if (allocationType == AllocationType::preemption) {
            expectedUsage = GmmResourceUsageType::oclBufferCsrUc;

        } else if ((allocationType == AllocationType::internalHeap) || (allocationType == AllocationType::linearStream)) {
            expectedUsage = GmmResourceUsageType::oclSystemMemoryBufferCachelineMisaligned;
        }

        EXPECT_EQ(expectedUsage, usage);
    }
}

TEST(GmmTest, givenCpuMappedKmdAllocationWhenGettingUsageTypeThenSystemMemoryBufferAndUncachedOverridesAreHonored) {
    const auto &hwInfo = *defaultHwInfo;
    DebugManagerStateRestore restore;
    MockExecutionEnvironment mockExecutionEnvironment{};
    const auto &productHelper = mockExecutionEnvironment.rootDeviceEnvironments[0]->getHelper<ProductHelper>();
    const auto expectedUncachedUsage = hwInfo.caps.newCoherencyModelSupported ? GmmResourceUsageType::oclBufferCsrUc : GmmResourceUsageType::oclBufferCachelineMisaligned;

    for (const auto allocationType : {AllocationType::kernelIsa, AllocationType::kernelIsaInternal, AllocationType::buffer}) {
        EXPECT_EQ(GmmResourceUsageType::oclSystemMemoryBuffer,
                  CacheSettingsHelper::getGmmUsageTypeForCpuMappedKmdAllocation(allocationType, false, productHelper, hwInfo));
        EXPECT_EQ(expectedUncachedUsage,
                  CacheSettingsHelper::getGmmUsageTypeForCpuMappedKmdAllocation(allocationType, true, productHelper, hwInfo));
    }

    debugManager.flags.ForceAllResourcesUncached.set(true);
    EXPECT_EQ(expectedUncachedUsage,
              CacheSettingsHelper::getGmmUsageTypeForCpuMappedKmdAllocation(AllocationType::kernelIsa, false, productHelper, hwInfo));
    debugManager.flags.ForceAllResourcesUncached.set(false);

    debugManager.flags.ForceUncachedGmmUsageType.set(1llu << (static_cast<int64_t>(AllocationType::buffer) - 1));
    EXPECT_EQ(expectedUncachedUsage,
              CacheSettingsHelper::getGmmUsageTypeForCpuMappedKmdAllocation(AllocationType::buffer, false, productHelper, hwInfo));
}

TEST(GmmTest, givenUsageTypeWhenAskingIfUncacheableThenReturnCorrectValue) {
    for (GmmResourceUsageType usage : {GmmResourceUsageType::oclImage,
                                       GmmResourceUsageType::oclStateHeapBuffer,
                                       GmmResourceUsageType::oclBufferConst,
                                       GmmResourceUsageType::oclBuffer,
                                       GmmResourceUsageType::oclBufferCsrUc,
                                       GmmResourceUsageType::oclSystemMemoryBufferCachelineMisaligned,
                                       GmmResourceUsageType::oclBufferCachelineMisaligned}) {

        if (usage == GmmResourceUsageType::oclBufferCsrUc ||
            usage == GmmResourceUsageType::oclSystemMemoryBufferCachelineMisaligned ||
            usage == GmmResourceUsageType::oclBufferCachelineMisaligned) {
            EXPECT_TRUE(CacheSettingsHelper::isUncachedType(usage));
        } else {
            EXPECT_FALSE(CacheSettingsHelper::isUncachedType(usage));
        }
    }
}

TEST(GmmTest, givenInternalHeapOrLinearStreamWhenDebugFlagIsSetThenReturnUncachedType) {
    DebugManagerStateRestore restore;
    debugManager.flags.DisableCachingForHeaps.set(true);
    MockExecutionEnvironment mockExecutionEnvironment{};
    const auto &productHelper = mockExecutionEnvironment.rootDeviceEnvironments[0]->getHelper<ProductHelper>();

    auto usage = CacheSettingsHelper::getGmmUsageType(AllocationType::internalHeap, false, productHelper, *defaultHwInfo);
    EXPECT_EQ(GmmResourceUsageType::oclSystemMemoryBufferCachelineMisaligned, usage);

    usage = CacheSettingsHelper::getGmmUsageType(AllocationType::linearStream, false, productHelper, *defaultHwInfo);
    EXPECT_EQ(GmmResourceUsageType::oclSystemMemoryBufferCachelineMisaligned, usage);
}

TEST(GmmTest, givenConstSurfaceWhenDebugFlagIsSetThenReturnUncachedType) {
    const auto &hwInfo = *defaultHwInfo;
    DebugManagerStateRestore restore;
    debugManager.flags.ForceL1Caching.set(false);
    MockExecutionEnvironment mockExecutionEnvironment{};
    const auto &productHelper = mockExecutionEnvironment.rootDeviceEnvironments[0]->getHelper<ProductHelper>();
    auto expectedUncachedGmmUsageType = GmmResourceUsageType::oclBufferCachelineMisaligned;
    if (hwInfo.caps.newCoherencyModelSupported) {
        expectedUncachedGmmUsageType = GmmResourceUsageType::oclBufferCsrUc;
    }
    EXPECT_EQ(expectedUncachedGmmUsageType,
              CacheSettingsHelper::getGmmUsageType(AllocationType::constantSurface, false, productHelper, hwInfo));
}

TEST(GmmTest, givenUncachedDebugFlagMaskSetWhenAskingForUsageTypeThenReturnUncached) {
    const auto &hwInfo = *defaultHwInfo;
    DebugManagerStateRestore restore;

    MockExecutionEnvironment mockExecutionEnvironment{};
    const auto &productHelper = mockExecutionEnvironment.rootDeviceEnvironments[0]->getHelper<ProductHelper>();

    constexpr int64_t bufferMask = 1 << (static_cast<int64_t>(AllocationType::buffer) - 1);
    constexpr int64_t imageMask = 1 << (static_cast<int64_t>(AllocationType::image) - 1);

    debugManager.flags.ForceUncachedGmmUsageType.set(bufferMask | imageMask);
    auto expectedUncachedGmmUsageType = GmmResourceUsageType::oclBufferCachelineMisaligned;
    if (hwInfo.caps.newCoherencyModelSupported) {
        expectedUncachedGmmUsageType = GmmResourceUsageType::oclBufferCsrUc;
    }
    EXPECT_EQ(expectedUncachedGmmUsageType,
              CacheSettingsHelper::getGmmUsageType(AllocationType::buffer, false, productHelper, hwInfo));

    EXPECT_EQ(expectedUncachedGmmUsageType,
              CacheSettingsHelper::getGmmUsageType(AllocationType::image, false, productHelper, hwInfo));

    EXPECT_NE(expectedUncachedGmmUsageType,
              CacheSettingsHelper::getGmmUsageType(AllocationType::bufferHostMemory, false, productHelper, hwInfo));
}

TEST(GmmTest, givenFlagForceGmmSystemMemoryBufferForAllocationsWhenCallGetGmmUsageTypeThenReturnSystemMemoryBuffer) {
    DebugManagerStateRestore restore;

    MockExecutionEnvironment mockExecutionEnvironment{};
    const auto &productHelper = mockExecutionEnvironment.rootDeviceEnvironments[0]->getHelper<ProductHelper>();

    constexpr int64_t bufferMask = 1ll << static_cast<int64_t>(AllocationType::buffer);
    constexpr int64_t globalFence = 1ll << static_cast<int64_t>(AllocationType::globalFence);

    auto defaultGmmUsageType = GmmResourceUsageType::oclBuffer;

    EXPECT_EQ(defaultGmmUsageType,
              CacheSettingsHelper::getGmmUsageType(AllocationType::buffer, false, productHelper, *defaultHwInfo));
    EXPECT_EQ(defaultGmmUsageType,
              CacheSettingsHelper::getGmmUsageType(AllocationType::globalFence, false, productHelper, *defaultHwInfo));

    debugManager.flags.ForceGmmSystemMemoryBufferForAllocations.set(bufferMask | globalFence);
    auto expectedGmmUsageTypeAfterForcingFlag = GmmResourceUsageType::oclSystemMemoryBuffer;

    EXPECT_EQ(expectedGmmUsageTypeAfterForcingFlag,
              CacheSettingsHelper::getGmmUsageType(AllocationType::buffer, false, productHelper, *defaultHwInfo));
    EXPECT_EQ(expectedGmmUsageTypeAfterForcingFlag,
              CacheSettingsHelper::getGmmUsageType(AllocationType::globalFence, false, productHelper, *defaultHwInfo));
}

TEST(GmmTest, givenAllocationForStatefulAccessWhenDebugFlagIsSetThenReturnUncachedType) {
    const auto &hwInfo = *defaultHwInfo;
    DebugManagerStateRestore restore;
    debugManager.flags.DisableCachingForStatefulBufferAccess.set(true);
    MockExecutionEnvironment mockExecutionEnvironment{};
    const auto &productHelper = mockExecutionEnvironment.rootDeviceEnvironments[0]->getHelper<ProductHelper>();
    auto expectedUncachedGmmUsageType = GmmResourceUsageType::oclBufferCachelineMisaligned;
    if (hwInfo.caps.newCoherencyModelSupported) {
        expectedUncachedGmmUsageType = GmmResourceUsageType::oclBufferCsrUc;
    }
    for (auto allocType : {AllocationType::buffer,
                           AllocationType::bufferHostMemory,
                           AllocationType::externalHostPtr,
                           AllocationType::fillPattern,
                           AllocationType::internalHostMemory,
                           AllocationType::mapAllocation,
                           AllocationType::sharedBuffer,
                           AllocationType::svmCpu,
                           AllocationType::svmGpu,
                           AllocationType::svmZeroCopy,
                           AllocationType::unifiedSharedMemory}) {

        EXPECT_EQ(expectedUncachedGmmUsageType, CacheSettingsHelper::getGmmUsageType(allocType, false, productHelper, hwInfo));
    }
}

TEST_F(GmmHelperTests, whenGmmIsCreatedAndForceAllResourcesUncachedIsSetThenResourceUsageIsSetToUncachedSurface) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ForceAllResourcesUncached.set(true);

    auto size = 4096u;
    void *incomingPtr = (void *)0x1000;
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    auto gmm1 = std::make_unique<Gmm>(getGmmHelper(), incomingPtr, size, 0, GmmResourceUsageType::oclBuffer, StorageInfo{}, gmmRequirements);
    EXPECT_EQ(GmmResourceUsageType::surfaceUncached, gmm1->getResourceUsageType());

    ImageDescriptor imgDesc = {};
    imgDesc.imageType = ImageType::image1D;
    auto imgInfo = MockGmm::initImgInfo(imgDesc, 0, nullptr);
    auto gmm2 = MockGmm::queryImgParams(getGmmHelper(), imgInfo, false);
    EXPECT_EQ(GmmResourceUsageType::surfaceUncached, gmm2->getResourceUsageType());

    auto gmm3 = std::make_unique<Gmm>(getGmmHelper(), std::unique_ptr<GmmResourceInfo>(GmmResourceInfo::create(getGmmHelper()->getClientContext(), *gmm1->gmmResourceInfo, false)));
    EXPECT_EQ(GmmResourceUsageType::surfaceUncached, gmm3->getResourceUsageType());
}

TEST_F(GmmHelperTests, whenResourceIsCreatedThenHandleItsOwnership) {
    struct MyMockResourecInfo : public GmmResourceInfo {
        using GmmResourceInfo::resourceInfo;

        MyMockResourecInfo(GmmClientContext *clientContext, const GmmResourceCreateDesc &resourceDesc) : GmmResourceInfo(clientContext, resourceDesc) {};
        MyMockResourecInfo(GmmClientContext *clientContext, GMM_RESOURCE_INFO *inputGmmResourceInfo) : GmmResourceInfo(clientContext, inputGmmResourceInfo) {};
        MyMockResourecInfo(GmmClientContext *clientContext, const GmmResourceInfo &sourceResourceInfo) : GmmResourceInfo(clientContext, sourceResourceInfo, false) {};
    };

    GmmResourceCreateDesc resourceDesc{};
    resourceDesc.type = GmmResourceType::buffer;
    resourceDesc.format = GmmFormat::generic8bit;
    resourceDesc.width = 1;
    resourceDesc.height = 1;
    resourceDesc.depth = 1;
    resourceDesc.flags.linear = true;
    resourceDesc.flags.cpuCacheable = true;
    resourceDesc.flags.texture = true;
    resourceDesc.usage = GmmResourceUsageType::oclBuffer;

    MyMockResourecInfo myMockResourceInfo1(getGmmClientContext(), resourceDesc);
    EXPECT_NE(nullptr, myMockResourceInfo1.resourceInfo.get());

    MyMockResourecInfo myMockResourceInfo2(getGmmClientContext(), myMockResourceInfo1.resourceInfo.get());
    EXPECT_NE(nullptr, myMockResourceInfo2.resourceInfo.get());

    EXPECT_NE(myMockResourceInfo1.resourceInfo.get(), myMockResourceInfo2.resourceInfo.get());

    MyMockResourecInfo myMockResourceInfo3(getGmmClientContext(), myMockResourceInfo1);
    EXPECT_NE(nullptr, myMockResourceInfo3.resourceInfo.get());

    EXPECT_NE(myMockResourceInfo1.resourceInfo.get(), myMockResourceInfo3.resourceInfo.get());
}

using GmmEnvironmentTest = MockExecutionEnvironmentGmmFixtureTest;

TEST_F(GmmEnvironmentTest, givenGmmWithNotSetMCSInResourceInfoGpuFlagsWhenCallHasMultisampleControlSurfaceThenReturnFalse) {
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    auto gmm = std::unique_ptr<Gmm>(new Gmm(getGmmHelper(), nullptr, 1, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements));
    EXPECT_FALSE(gmm->hasMultisampleControlSurface());
}

TEST_F(GmmEnvironmentTest, givenGmmWithSetMCSInResourceInfoGpuFlagsWhenCallhasMultisampleControlSurfaceThenReturnTrue) {
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    auto gmm = std::unique_ptr<Gmm>(new Gmm(getGmmHelper(), nullptr, 1, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements));
    auto mockResource = reinterpret_cast<MockGmmResourceInfo *>(gmm->gmmResourceInfo.get());
    mockResource->setMultisampleControlSurface();
    EXPECT_TRUE(gmm->hasMultisampleControlSurface());
}

TEST(GmmHelperTest, whenGmmHelperIsInitializedThenClientContextIsSet) {
    auto hwInfo = defaultHwInfo.get();
    MockExecutionEnvironment executionEnvironment{hwInfo};
    auto &rootDeviceEnvironment = *executionEnvironment.rootDeviceEnvironments[0];
    ASSERT_NE(nullptr, rootDeviceEnvironment.getGmmHelper());
    ASSERT_NE(nullptr, rootDeviceEnvironment.getGmmClientContext());
    EXPECT_EQ(1u, static_cast<MockGmmClientContextBase *>(rootDeviceEnvironment.getGmmClientContext())->initializeCalled);
}

TEST(GmmHelperTest, givenNewCoherencyModelWhenGetMocsThenDeferToPat) {
    decltype(GmmHelper::createGmmContextWrapperFunc) createGmmContextSave = GmmHelper::createGmmContextWrapperFunc;
    GmmHelper::createGmmContextWrapperFunc = GmmClientContext::create<MockGmmClientContext>;

    MockExecutionEnvironment executionEnvironment{};
    auto &rootDeviceEnvironment = executionEnvironment.rootDeviceEnvironments[0];
    auto gmmHelper = rootDeviceEnvironment->getGmmHelper();
    if (!rootDeviceEnvironment->getProductHelper().deferMOCSToPatIndex(rootDeviceEnvironment->isWddmOnLinux())) {
        GTEST_SKIP();
    }
    const MockGmm gmm(gmmHelper);

    EXPECT_EQ(0u, gmmHelper->getUncachedMOCS());
    EXPECT_EQ(0u, gmmHelper->getMOCS(gmm, GmmResourceUsageType::oclStateHeapBuffer));
    EXPECT_EQ(0u, gmmHelper->getMOCS(gmm, GmmResourceUsageType::oclImage));
    EXPECT_EQ(0u, gmmHelper->getL1EnabledMOCS());
    EXPECT_EQ(0u, gmmHelper->getL3EnabledMOCS());

    GmmHelper::createGmmContextWrapperFunc = createGmmContextSave;
}

TEST(GmmHelperTest, givenGmmHelperAndL3CacheDisabledForDebugThenCorrectMOCSIsReturned) {
    decltype(GmmHelper::createGmmContextWrapperFunc) createGmmContextSave = GmmHelper::createGmmContextWrapperFunc;
    GmmHelper::createGmmContextWrapperFunc = GmmClientContext::create<MockGmmClientContext>;

    MockExecutionEnvironment executionEnvironment{};
    const auto &hwInfo = *executionEnvironment.rootDeviceEnvironments[0]->getHardwareInfo();
    if (hwInfo.caps.newCoherencyModelSupported) {
        GTEST_SKIP();
    }
    auto gmmHelper = executionEnvironment.rootDeviceEnvironments[0]->getGmmHelper();
    const MockGmm gmm(gmmHelper);

    auto uncachedMocs = gmmHelper->getUncachedMOCS();

    EXPECT_EQ(uncachedMocs, gmmHelper->getUncachedMOCS());
    EXPECT_EQ(2u, gmmHelper->getMOCS(gmm, GmmResourceUsageType::oclStateHeapBuffer));
    EXPECT_EQ(4u, gmmHelper->getMOCS(gmm, GmmResourceUsageType::oclImage));
    EXPECT_EQ(8u, gmmHelper->getL1EnabledMOCS());
    EXPECT_EQ(16u, gmmHelper->getL3EnabledMOCS());

    gmmHelper->forceAllResourcesUncached();

    EXPECT_EQ(uncachedMocs, gmmHelper->getUncachedMOCS());
    EXPECT_EQ(uncachedMocs, gmmHelper->getMOCS(gmm, GmmResourceUsageType::oclStateHeapBuffer));
    EXPECT_EQ(uncachedMocs, gmmHelper->getMOCS(gmm, GmmResourceUsageType::oclImage));
    EXPECT_EQ(uncachedMocs, gmmHelper->getL1EnabledMOCS());
    EXPECT_EQ(uncachedMocs, gmmHelper->getL3EnabledMOCS());
    GmmHelper::createGmmContextWrapperFunc = createGmmContextSave;
}

TEST(GmmHelperTest, givenGmmHelperAndForceAllResourcesUncachedDebugVariableSetThenCorrectMOCSIsReturned) {
    decltype(GmmHelper::createGmmContextWrapperFunc) createGmmContextSave = GmmHelper::createGmmContextWrapperFunc;
    GmmHelper::createGmmContextWrapperFunc = GmmClientContext::create<MockGmmClientContext>;

    MockExecutionEnvironment executionEnvironment{};
    const auto &hwInfo = *executionEnvironment.rootDeviceEnvironments[0]->getHardwareInfo();
    if (hwInfo.caps.newCoherencyModelSupported) {
        GTEST_SKIP();
    }
    auto gmmHelper = executionEnvironment.rootDeviceEnvironments[0]->getGmmHelper();
    const MockGmm gmm(gmmHelper);

    auto uncachedMocs = gmmHelper->getUncachedMOCS();

    EXPECT_EQ(uncachedMocs, gmmHelper->getUncachedMOCS());
    EXPECT_EQ(2u, gmmHelper->getMOCS(gmm, GmmResourceUsageType::oclStateHeapBuffer));
    EXPECT_EQ(4u, gmmHelper->getMOCS(gmm, GmmResourceUsageType::oclImage));
    EXPECT_EQ(8u, gmmHelper->getL1EnabledMOCS());
    EXPECT_EQ(16u, gmmHelper->getL3EnabledMOCS());

    DebugManagerStateRestore restore;
    debugManager.flags.ForceAllResourcesUncached.set(true);
    gmmHelper->initMocsDefaults();

    EXPECT_EQ(uncachedMocs, gmmHelper->getUncachedMOCS());
    EXPECT_EQ(uncachedMocs, gmmHelper->getMOCS(gmm, GmmResourceUsageType::oclStateHeapBuffer));
    EXPECT_EQ(uncachedMocs, gmmHelper->getMOCS(gmm, GmmResourceUsageType::oclImage));
    EXPECT_EQ(uncachedMocs, gmmHelper->getL1EnabledMOCS());
    EXPECT_EQ(uncachedMocs, gmmHelper->getL3EnabledMOCS());
    GmmHelper::createGmmContextWrapperFunc = createGmmContextSave;
}

TEST_F(MockExecutionEnvironmentGmmFixtureTest, givenGmmWhenGettingMocsThenResourceInfoOfGmmIsPassedToMocsQuery) {
    RAIIProductHelperFactory<MockProductHelper> productHelper(*executionEnvironment->rootDeviceEnvironments[0]);
    auto gmmClientContext = static_cast<MockGmmClientContextBase *>(getGmmClientContext());
    const MockGmm gmm(getGmmHelper());

    getGmmHelper()->getMOCS(gmm, GmmResourceUsageType::oclImage);
    EXPECT_EQ(gmm.gmmResourceInfo.get(), gmmClientContext->passedResourceInfoForGetMemoryObjectQuery.load());
    EXPECT_EQ(GmmResourceUsageType::oclImage, gmmClientContext->passedUsageTypeForGetMemoryObjectQuery.load());
}

struct MocsQueryCapturingGmmClientContext : MockGmmClientContext {
    MEMORY_OBJECT_CONTROL_STATE cachePolicyGetMemoryObject(GmmResourceInfo &resourceInfo, GmmResourceUsageType usage) override {
        auto &mockResourceInfo = static_cast<MockGmmResourceInfo &>(resourceInfo);
        mocsQueries.push_back({usage, mockResourceInfo.getResourceUsage(), mockResourceInfo.isCacheable()});
        return MockGmmClientContext::cachePolicyGetMemoryObject(resourceInfo, usage);
    }

    struct MocsQuery {
        GmmResourceUsageType usageType;
        GMM_RESOURCE_USAGE_TYPE_ENUM resourceUsageType;
        bool resourceCacheable;
    };
    std::vector<MocsQuery> mocsQueries;
};

TEST_F(MockExecutionEnvironmentGmmFixtureTest, givenGmmHelperWhenCreatedThenDefaultMocsAreQueriedWithBufferGmmOfTheirUsage) {
    RAIIProductHelperFactory<MockProductHelper> productHelper(*executionEnvironment->rootDeviceEnvironments[0]);
    VariableBackup<decltype(GmmHelper::createGmmContextWrapperFunc)> createGmmContextBackup(&GmmHelper::createGmmContextWrapperFunc, GmmClientContext::create<MocsQueryCapturingGmmClientContext>);

    GmmHelper gmmHelper(*executionEnvironment->rootDeviceEnvironments[0], GmmHelper::createGmmContextWrapperFunc(*executionEnvironment->rootDeviceEnvironments[0]));

    const auto &mocsQueries = static_cast<MocsQueryCapturingGmmClientContext *>(gmmHelper.getClientContext())->mocsQueries;
    const GmmResourceUsageType expectedUsageTypes[] = {GmmResourceUsageType::oclBufferConst, GmmResourceUsageType::oclBuffer, GmmResourceUsageType::oclBufferCachelineMisaligned};
    const bool expectedCacheable[] = {true, true, false};
    ASSERT_EQ(3u, mocsQueries.size());
    for (auto i = 0u; i < mocsQueries.size(); i++) {
        EXPECT_EQ(expectedUsageTypes[i], mocsQueries[i].usageType);
        EXPECT_EQ(toGmmResourceUsage(expectedUsageTypes[i]), mocsQueries[i].resourceUsageType);
        EXPECT_EQ(expectedCacheable[i], mocsQueries[i].resourceCacheable);
    }
}

TEST_F(MockExecutionEnvironmentGmmFixtureTest, givenAllResourcesUncachedWhenInitializingMocsDefaultsThenUncachedUsageIsQueried) {
    RAIIProductHelperFactory<MockProductHelper> productHelper(*executionEnvironment->rootDeviceEnvironments[0]);
    VariableBackup<decltype(GmmHelper::createGmmContextWrapperFunc)> createGmmContextBackup(&GmmHelper::createGmmContextWrapperFunc, GmmClientContext::create<MocsQueryCapturingGmmClientContext>);
    GmmHelper gmmHelper(*executionEnvironment->rootDeviceEnvironments[0], GmmHelper::createGmmContextWrapperFunc(*executionEnvironment->rootDeviceEnvironments[0]));
    auto &mocsQueries = static_cast<MocsQueryCapturingGmmClientContext *>(gmmHelper.getClientContext())->mocsQueries;
    mocsQueries.clear();

    gmmHelper.forceAllResourcesUncached();

    const GmmResourceUsageType expectedResourceUsageTypes[] = {GmmResourceUsageType::oclBufferConst, GmmResourceUsageType::oclBuffer, GmmResourceUsageType::oclBufferCachelineMisaligned};
    ASSERT_EQ(3u, mocsQueries.size());
    for (auto i = 0u; i < mocsQueries.size(); i++) {
        EXPECT_EQ(GmmResourceUsageType::oclBufferCachelineMisaligned, mocsQueries[i].usageType);
        EXPECT_EQ(toGmmResourceUsage(expectedResourceUsageTypes[i]), mocsQueries[i].resourceUsageType);
    }
}

TEST_F(MockExecutionEnvironmentGmmFixtureTest, givenGmmHelperWhenQueryingSharedSystemPatIndexThenPatIndexOfCacheableFineGrainedCoherentUsageIsReturned) {
    auto mockClientContext = static_cast<MockGmmClientContextBase *>(getGmmClientContext());

    EXPECT_EQ(MockGmmClientContextBase::MockPatIndex::twoWayCoherent, getGmmHelper()->querySharedSystemPatIndex());
    EXPECT_EQ(1u, mockClientContext->getPatIndexQueryCalled);
    EXPECT_EQ(GmmResourceUsageType::fineGrainedCoherent, mockClientContext->passedUsageTypeForGetPatIndexQuery);
    EXPECT_TRUE(mockClientContext->passedCpuCacheableSettingForGetPatIndexQuery);
    EXPECT_FALSE(mockClientContext->passedCompressedSettingForGetPatIndexQuery);
}

TEST_F(MockExecutionEnvironmentGmmFixtureTest, givenDisable2WayCoherencyOverrideWhenQueryingSharedSystemPatIndexThenPatIndexOfCacheableSystemMemoryBufferUsageIsReturned) {
    DebugManagerStateRestore restorer;
    debugManager.flags.Disable2WayCoherencyOverride.set(true);
    auto mockClientContext = static_cast<MockGmmClientContextBase *>(getGmmClientContext());

    EXPECT_EQ(MockGmmClientContextBase::MockPatIndex::cached, getGmmHelper()->querySharedSystemPatIndex());
    EXPECT_EQ(GmmResourceUsageType::oclSystemMemoryBuffer, mockClientContext->passedUsageTypeForGetPatIndexQuery);
    EXPECT_TRUE(mockClientContext->passedCpuCacheableSettingForGetPatIndexQuery);
}

TEST_F(MockExecutionEnvironmentGmmFixtureTest, givenPatIndexQueryErrorWhenQueryingSharedSystemPatIndexThenAbortIsCalled) {
    static_cast<MockGmmClientContextBase *>(getGmmClientContext())->returnErrorOnPatIndexQuery = true;

    EXPECT_THROW(getGmmHelper()->querySharedSystemPatIndex(), std::exception);
}

TEST_F(MockExecutionEnvironmentGmmFixtureTest, givenMocsDeferredToPatIndexWhenCreatingGmmHelperThenDefaultMocsAreNotQueried) {
    RAIIProductHelperFactory<MockProductHelper> productHelper(*executionEnvironment->rootDeviceEnvironments[0]);
    productHelper.mockProductHelper->deferMOCSToPatIndexResult = true;
    VariableBackup<decltype(GmmHelper::createGmmContextWrapperFunc)> createGmmContextBackup(&GmmHelper::createGmmContextWrapperFunc, GmmClientContext::create<MocsQueryCapturingGmmClientContext>);

    GmmHelper gmmHelper(*executionEnvironment->rootDeviceEnvironments[0], GmmHelper::createGmmContextWrapperFunc(*executionEnvironment->rootDeviceEnvironments[0]));

    EXPECT_TRUE(static_cast<MocsQueryCapturingGmmClientContext *>(gmmHelper.getClientContext())->mocsQueries.empty());
    EXPECT_EQ(0u, gmmHelper.getL1EnabledMOCS());
    EXPECT_EQ(0u, gmmHelper.getL3EnabledMOCS());
    EXPECT_EQ(0u, gmmHelper.getUncachedMOCS());
}

TEST_F(MockExecutionEnvironmentGmmFixtureTest, givenCachingForHeapsDisabledOrEnabledWhenGettingHeapMocsThenMatchingCachedDefaultIsReturned) {
    DebugManagerStateRestore restore;
    RAIIProductHelperFactory<MockProductHelper> productHelper(*executionEnvironment->rootDeviceEnvironments[0]);
    GmmHelper gmmHelper(*executionEnvironment->rootDeviceEnvironments[0], GmmHelper::createGmmContextWrapperFunc(*executionEnvironment->rootDeviceEnvironments[0]));
    ASSERT_NE(gmmHelper.getL3EnabledMOCS(), gmmHelper.getUncachedMOCS());

    EXPECT_EQ(gmmHelper.getL3EnabledMOCS(), gmmHelper.getHeapMOCS());

    debugManager.flags.DisableCachingForHeaps.set(1);
    EXPECT_EQ(gmmHelper.getUncachedMOCS(), gmmHelper.getHeapMOCS());
}

struct GmmCompressionTests : public MockExecutionEnvironmentGmmFixtureTest {
    void SetUp() override {
        MockExecutionEnvironmentGmmFixtureTest::SetUp();
        executionEnvironment->rootDeviceEnvironments[0]->setHwInfoAndInitHelpers(defaultHwInfo.get());
        executionEnvironment->rootDeviceEnvironments[0]->initGmm();
        localPlatformDevice = executionEnvironment->rootDeviceEnvironments[0]->getMutableHardwareInfo();

        localPlatformDevice->capabilityTable.ftrRenderCompressedImages = true;
        localPlatformDevice->capabilityTable.ftrRenderCompressedBuffers = true;
        localPlatformDevice->featureTable.flags.ftrLocalMemory = true;

        setupImgInfo();
    }

    void setupImgInfo() {
        imgDesc.imageType = ImageType::image2D;
        imgDesc.imageWidth = 2;
        imgDesc.imageHeight = 2;
        imgInfo = MockGmm::initImgInfo(imgDesc, 0, nullptr);
        imgInfo.useLocalMemory = true;

        // allowed for render compression:
        imgInfo.plane = ImagePlane::noPlane;
    }

    HardwareInfo *localPlatformDevice = nullptr;
    ImageDescriptor imgDesc = {};
    ImageInfo imgInfo = {};
};

TEST_F(GmmCompressionTests, givenEnabledAndNotPreferredE2ECWhenApplyingForBuffersThenDontSetValidFlags) {
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    std::unique_ptr<Gmm> gmm(new Gmm(getGmmHelper(), nullptr, 1, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements));

    localPlatformDevice->capabilityTable.ftrRenderCompressedBuffers = true;

    gmm->applyAuxFlagsForBuffer(false);
    auto *gmmResourceDesc = &gmm->resourceCreateDesc;
    EXPECT_FALSE(gmmResourceDesc->compression.renderCompressed);
    EXPECT_FALSE(gmmResourceDesc->compression.ccs);
    EXPECT_FALSE(gmmResourceDesc->compression.unifiedAuxSurface);
    EXPECT_FALSE(gmm->isCompressionEnabled());
}

TEST_F(GmmCompressionTests, givenDisabledAndPreferredE2ECWhenApplyingForBuffersThenDontSetValidFlags) {
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    std::unique_ptr<Gmm> gmm(new Gmm(getGmmHelper(), nullptr, 1, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements));

    localPlatformDevice->capabilityTable.ftrRenderCompressedBuffers = false;

    gmm->applyAuxFlagsForBuffer(true);
    auto *gmmResourceDesc = &gmm->resourceCreateDesc;
    EXPECT_FALSE(gmmResourceDesc->compression.renderCompressed);
    EXPECT_FALSE(gmmResourceDesc->compression.ccs);
    EXPECT_FALSE(gmmResourceDesc->compression.unifiedAuxSurface);
    EXPECT_FALSE(gmm->isCompressionEnabled());
}

HWTEST_F(GmmCompressionTests, givenAllValidInputsWhenQueryingThenSetAppropriateFlags) {
    EXPECT_TRUE(localPlatformDevice->capabilityTable.ftrRenderCompressedImages);
    EXPECT_TRUE(imgInfo.surfaceFormat->gmmSurfaceFormat != GmmFormat::nv12);
    EXPECT_TRUE(imgInfo.plane == ImagePlane::noPlane);

    auto queryGmm = MockGmm::queryImgParams(getGmmHelper(), imgInfo, true);
    auto compressionFormat = queryGmm->gmmResourceInfo->getSurfaceStateCompressionFormat();
    EXPECT_GT(compressionFormat, 0u);

    auto *queryResourceDesc = &queryGmm->resourceCreateDesc;
    EXPECT_NE(ImageTilingMode::tiledY, queryResourceDesc->tiling);
    EXPECT_FALSE(queryResourceDesc->flags.linear);
    EXPECT_TRUE(queryResourceDesc->compression.renderCompressed);
    EXPECT_TRUE(queryResourceDesc->compression.ccs);
    EXPECT_TRUE(queryResourceDesc->compression.unifiedAuxSurface);
    EXPECT_TRUE(queryResourceDesc->compression.indirectClearColor);
    EXPECT_TRUE(queryGmm->isCompressionEnabled());
}

TEST_F(GmmCompressionTests, givenAllValidInputsAndNoLocalMemoryRequestWhenQueryingThenRenderCompressionFlagsAreNotSet) {
    EXPECT_TRUE(localPlatformDevice->capabilityTable.ftrRenderCompressedImages);
    EXPECT_TRUE(imgInfo.surfaceFormat->gmmSurfaceFormat != GmmFormat::nv12);
    EXPECT_TRUE(imgInfo.plane == ImagePlane::noPlane);

    imgInfo.useLocalMemory = false;

    auto queryGmm = MockGmm::queryImgParams(getGmmHelper(), imgInfo, true);
    auto compressionFormat = queryGmm->gmmResourceInfo->getSurfaceStateCompressionFormat();
    EXPECT_GT(compressionFormat, 0u);

    auto *queryResourceDesc = &queryGmm->resourceCreateDesc;
    EXPECT_FALSE(queryResourceDesc->compression.renderCompressed);
    EXPECT_FALSE(queryResourceDesc->compression.ccs);
    EXPECT_FALSE(queryResourceDesc->compression.unifiedAuxSurface);
    EXPECT_FALSE(queryResourceDesc->compression.indirectClearColor);
    EXPECT_FALSE(queryGmm->isCompressionEnabled());
}

TEST_F(GmmCompressionTests, givenNotAllowedRenderCompressionWhenQueryingThenSetAppropriateFlags) {
    localPlatformDevice->capabilityTable.ftrRenderCompressedImages = false;
    auto queryGmm = MockGmm::queryImgParams(getGmmHelper(), imgInfo, true);

    auto *queryResourceDesc = &queryGmm->resourceCreateDesc;
    EXPECT_FALSE(queryResourceDesc->flags.linear);
    EXPECT_FALSE(queryResourceDesc->compression.renderCompressed);
    EXPECT_FALSE(queryResourceDesc->compression.ccs);
    EXPECT_FALSE(queryResourceDesc->compression.unifiedAuxSurface);
    EXPECT_FALSE(queryResourceDesc->compression.indirectClearColor);
    EXPECT_FALSE(queryGmm->isCompressionEnabled());
}

HWTEST_F(GmmCompressionTests, givenNotAllowedCompressionAndEnabledDebugFlagWhenQueryingThenSetAppropriateFlags) {
    DebugManagerStateRestore restore;
    debugManager.flags.RenderCompressedImagesEnabled.set(1);
    localPlatformDevice->capabilityTable.ftrRenderCompressedImages = false;
    auto queryGmm = MockGmm::queryImgParams(getGmmHelper(), imgInfo, true);

    auto *queryResourceDesc = &queryGmm->resourceCreateDesc;
    EXPECT_FALSE(queryResourceDesc->flags.linear);
    EXPECT_TRUE(queryResourceDesc->compression.renderCompressed);
    EXPECT_TRUE(queryResourceDesc->compression.ccs);
    EXPECT_TRUE(queryResourceDesc->compression.unifiedAuxSurface);
    EXPECT_TRUE(queryResourceDesc->compression.indirectClearColor);
    EXPECT_TRUE(queryGmm->isCompressionEnabled());

    debugManager.flags.RenderCompressedImagesEnabled.set(0);
    localPlatformDevice->capabilityTable.ftrRenderCompressedImages = true;
    queryGmm = MockGmm::queryImgParams(getGmmHelper(), imgInfo, true);

    queryResourceDesc = &queryGmm->resourceCreateDesc;
    EXPECT_FALSE(queryResourceDesc->compression.renderCompressed);
    EXPECT_FALSE(queryResourceDesc->compression.ccs);
    EXPECT_FALSE(queryResourceDesc->compression.unifiedAuxSurface);
    EXPECT_FALSE(queryResourceDesc->compression.indirectClearColor);
    EXPECT_FALSE(queryGmm->isCompressionEnabled());
}

TEST_F(GmmCompressionTests, givenNotPreferredCompressionFlagWhenQueryingThenDisallow) {
    auto queryGmm = MockGmm::queryImgParams(getGmmHelper(), imgInfo, false);

    EXPECT_FALSE(queryGmm->isCompressionEnabled());
}

TEST_F(GmmCompressionTests, givenPlaneFormatWhenQueryingThenDisallow) {
    ImagePlane gmmPlane[4] = {ImagePlane::noPlane, ImagePlane::planeU,
                              ImagePlane::planeV, ImagePlane::planeY};

    for (auto &plane : gmmPlane) {
        imgInfo.plane = plane;
        auto queryGmm = MockGmm::queryImgParams(getGmmHelper(), imgInfo, true);

        EXPECT_EQ(queryGmm->isCompressionEnabled(),
                  plane == ImagePlane::noPlane);
    }
}

HWTEST_F(GmmCompressionTests, whenConstructedWithPreferCompressionFlagThenApplyAuxFlags) {
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    Gmm gmm1(getGmmHelper(), nullptr, 1, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements);
    auto *resourceDesc1 = &gmm1.resourceCreateDesc;
    EXPECT_FALSE(resourceDesc1->compression.renderCompressed);

    Gmm gmm2(getGmmHelper(), nullptr, 1, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements);
    auto *resourceDesc2 = &gmm2.resourceCreateDesc;
    EXPECT_FALSE(resourceDesc2->compression.renderCompressed);

    gmmRequirements.preferCompressed = true;
    Gmm gmm3(getGmmHelper(), nullptr, 1, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements);
    auto *resourceDesc3 = &gmm3.resourceCreateDesc;
    EXPECT_TRUE(resourceDesc3->compression.renderCompressed);
}

TEST_F(GmmCompressionTests, givenMediaCompressedImageApplyAuxFlagsForImageThenSetFlagsToCompressed) {
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    MockGmm gmm(getGmmHelper(), nullptr, 1, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements);
    auto *gmmResourceDesc = &gmm.resourceCreateDesc;
    gmmResourceDesc->compression.mediaCompressed = true;
    gmmResourceDesc->compression.renderCompressed = false;
    gmm.setupImageResourceParams(imgInfo, true);

    EXPECT_TRUE(gmm.isCompressionEnabled());
}

HWTEST2_F(GmmCompressionTests, givenGmmCreatedFromExistingGmmWithRenderCompressionThenCompressionFalseForSecondResource, IsAtMostXeCore) {
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    MockGmm gmm(getGmmHelper(), nullptr, 1, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements);
    auto flags = &static_cast<MockGmmResourceInfo *>(gmm.gmmResourceInfo.get())->mockResourceCreateParams.Flags;
    flags->Gpu.CCS = true;
    flags->Gpu.UnifiedAuxSurface = true;
    flags->Info.MediaCompressed = true;
    flags->Info.RenderCompressed = false;
    auto *gmmResourceDesc = &gmm.resourceCreateDesc;
    gmmResourceDesc->compression.mediaCompressed = false;
    gmmResourceDesc->compression.renderCompressed = true;
    gmm.setupImageResourceParams(imgInfo, true);

    EXPECT_TRUE(gmm.isCompressionEnabled());

    auto gmmRes2 = std::make_unique<Gmm>(getGmmHelper(), std::unique_ptr<GmmResourceInfo>(GmmResourceInfo::create(getGmmHelper()->getClientContext(), *gmm.gmmResourceInfo, false)));
    EXPECT_FALSE(gmmRes2->isCompressionEnabled());
}

HWTEST2_F(GmmCompressionTests, givenGmmCreatedFromExistingGmmWithCompressionDisabledThenCompressionFalseForSecondResource, IsAtMostXeCore) {
    localPlatformDevice->capabilityTable.ftrRenderCompressedImages = false;
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    MockGmm gmm(getGmmHelper(), nullptr, 1, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements);
    auto *gmmResourceDesc = &gmm.resourceCreateDesc;
    gmmResourceDesc->compression.mediaCompressed = false;
    gmmResourceDesc->compression.renderCompressed = false;
    gmm.setupImageResourceParams(imgInfo, false);

    EXPECT_FALSE(gmm.isCompressionEnabled());

    auto gmmRes2 = std::make_unique<Gmm>(getGmmHelper(), std::unique_ptr<GmmResourceInfo>(GmmResourceInfo::create(getGmmHelper()->getClientContext(), *gmm.gmmResourceInfo, false)));
    EXPECT_FALSE(gmmRes2->isCompressionEnabled());
}

TEST_F(GmmCompressionTests, givenRenderCompressedImageApplyAuxFlagsForImageThenSetFlagsToCompressed) {
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    MockGmm gmm(getGmmHelper(), nullptr, 1, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements);
    auto *gmmResourceDesc = &gmm.resourceCreateDesc;
    gmmResourceDesc->compression.mediaCompressed = false;
    gmmResourceDesc->compression.renderCompressed = true;
    gmm.setupImageResourceParams(imgInfo, true);

    EXPECT_TRUE(gmm.isCompressionEnabled());
}

HWTEST_F(GmmCompressionTests, givenEnabledAndPreferredE2ECWhenApplyingForBuffersThenSetValidFlags) {
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    std::unique_ptr<Gmm> gmm(new Gmm(getGmmHelper(), nullptr, 1, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements));

    localPlatformDevice->capabilityTable.ftrRenderCompressedBuffers = true;

    gmm->applyAuxFlagsForBuffer(true);
    auto *gmmResourceDesc = &gmm->resourceCreateDesc;
    EXPECT_TRUE(gmmResourceDesc->compression.renderCompressed);
    EXPECT_TRUE(gmmResourceDesc->compression.ccs);
    EXPECT_TRUE(gmmResourceDesc->compression.unifiedAuxSurface);
    EXPECT_TRUE(gmm->isCompressionEnabled());
}

HWTEST_F(GmmCompressionTests, givenDisabledE2ECAndEnabledDebugFlagWhenApplyingForBuffersThenSetValidFlags) {
    DebugManagerStateRestore restore;
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    Gmm gmm(getGmmHelper(), nullptr, 1, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements);

    debugManager.flags.RenderCompressedBuffersEnabled.set(1);
    localPlatformDevice->capabilityTable.ftrRenderCompressedBuffers = false;

    gmm.applyAuxFlagsForBuffer(true);
    auto *gmmResourceDesc = &gmm.resourceCreateDesc;
    EXPECT_TRUE(gmmResourceDesc->compression.renderCompressed);
    EXPECT_TRUE(gmmResourceDesc->compression.ccs);
    EXPECT_TRUE(gmmResourceDesc->compression.unifiedAuxSurface);
    EXPECT_TRUE(gmm.isCompressionEnabled());

    *gmmResourceDesc = GmmResourceCreateDesc{};
    gmm.setCompressionEnabled(false);
    debugManager.flags.RenderCompressedBuffersEnabled.set(0);
    localPlatformDevice->capabilityTable.ftrRenderCompressedBuffers = true;

    gmm.applyAuxFlagsForBuffer(true);
    EXPECT_FALSE(gmmResourceDesc->compression.renderCompressed);
    EXPECT_FALSE(gmmResourceDesc->compression.ccs);
    EXPECT_FALSE(gmmResourceDesc->compression.unifiedAuxSurface);
    EXPECT_FALSE(gmm.isCompressionEnabled());
}

struct GmmLocalMemoryTests : public ::testing::Test, MockExecutionEnvironmentGmmFixture {
    GmmLocalMemoryTests() {
        localPlatformDevice = *defaultHwInfo;
        localPlatformDevice.featureTable.flags.ftrLocalMemory = true;
    }
    void SetUp() override {
        MockExecutionEnvironmentGmmFixture::setUp();
        executionEnvironment->rootDeviceEnvironments[0]->setHwInfoAndInitHelpers(&localPlatformDevice);
        executionEnvironment->rootDeviceEnvironments[0]->initGmm();
    }

    HardwareInfo localPlatformDevice{};
};

struct MultiTileGmmTests : GmmLocalMemoryTests {
    MultiTileGmmTests() {
        localPlatformDevice.featureTable.flags.ftrMultiTileArch = true;
        localPlatformDevice.gtSystemInfo.MultiTileArchInfo.TileMask = customTileMask;
    }
    uint8_t customTileMask = 0xD;
};

TEST_F(GmmLocalMemoryTests, givenFtrLocalMemoryWhenUseSystemMemoryIsTrueThenNonLocalOnlyFlagIsSetAndLocalOnlyCleared) {
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    auto gmm = std::make_unique<Gmm>(getGmmHelper(), nullptr, 1, 0, GmmResourceUsageType::oclBuffer, StorageInfo{}, gmmRequirements);
    auto *gmmResourceDesc = &gmm->resourceCreateDesc;
    EXPECT_TRUE(gmmResourceDesc->flags.nonLocalOnly);
    EXPECT_FALSE(gmmResourceDesc->flags.localOnly);
}

TEST_F(GmmLocalMemoryTests, givenFtrLocalMemoryWhenUsingLocalMemoryAndAllocationIsLockableThenAllFlagsAreCleared) {
    StorageInfo storageInfo{};
    storageInfo.isLockable = true;
    storageInfo.memoryBanks.set(1);
    storageInfo.systemMemoryPlacement = false;
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    auto gmm = std::make_unique<Gmm>(getGmmHelper(), nullptr, 1, 0, GmmResourceUsageType::oclBuffer, storageInfo, gmmRequirements);
    auto *gmmResourceDesc = &gmm->resourceCreateDesc;
    EXPECT_FALSE(gmmResourceDesc->flags.nonLocalOnly);
    EXPECT_FALSE(gmmResourceDesc->flags.localOnly);
    EXPECT_FALSE(gmmResourceDesc->flags.notLockable);
}

TEST_F(GmmHelperTests, givenNotLockableAllocationWhenCreatingGmmThenNotLockableFlagsIsSetAndLocalAndNonLocalOnlyAreNotSet) {
    StorageInfo storageInfo{};
    storageInfo.isLockable = false;
    storageInfo.memoryBanks.set(1);
    storageInfo.systemMemoryPlacement = false;
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    auto gmm = std::make_unique<Gmm>(getGmmHelper(), nullptr, 1, 0, GmmResourceUsageType::oclBuffer, storageInfo, gmmRequirements);
    auto *gmmResourceDesc = &gmm->resourceCreateDesc;
    EXPECT_FALSE(gmmResourceDesc->flags.nonLocalOnly);
    EXPECT_FALSE(gmmResourceDesc->flags.localOnly);
    EXPECT_TRUE(gmmResourceDesc->flags.notLockable);
}

TEST_F(GmmLocalMemoryTests, givenLocalMemoryAndNotLockableAllocationAndStorageInfoWithLocalOnlyRequiredWhenPreparingFlagsForGmmThenNotLockableAndLocalOnlyIsSet) {
    StorageInfo storageInfo{};
    storageInfo.localOnlyRequired = true;
    storageInfo.isLockable = false;
    storageInfo.memoryBanks.set(1);
    storageInfo.systemMemoryPlacement = false;
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    auto gmm = std::make_unique<Gmm>(getGmmHelper(), nullptr, 1, 0, GmmResourceUsageType::oclBuffer, storageInfo, gmmRequirements);

    auto *gmmResourceDesc = &gmm->resourceCreateDesc;
    EXPECT_TRUE(gmmResourceDesc->flags.localOnly);
    EXPECT_TRUE(gmmResourceDesc->flags.notLockable);
}

TEST_F(GmmLocalMemoryTests, givenLocalMemoryAndStorageInfoWithLocalOnlyRequiredWhenPreparingFlagsForGmmThenNotLockableAndLocalOnlyAreSet) {
    StorageInfo storageInfo{};
    storageInfo.localOnlyRequired = true;
    storageInfo.isLockable = false;
    storageInfo.memoryBanks.set(1);
    storageInfo.systemMemoryPlacement = false;
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    DebugManagerStateRestore restorer;

    for (auto csrMode = static_cast<int32_t>(CommandStreamReceiverType::hardware); csrMode < static_cast<int32_t>(CommandStreamReceiverType::typesNum); csrMode++) {
        debugManager.flags.SetCommandStreamReceiver.set(csrMode);
        auto gmm = std::make_unique<Gmm>(getGmmHelper(), nullptr, 1, 0, GmmResourceUsageType::oclBuffer, storageInfo, gmmRequirements);
        auto *gmmResourceDesc = &gmm->resourceCreateDesc;
        EXPECT_TRUE(gmmResourceDesc->flags.localOnly);
        EXPECT_TRUE(gmmResourceDesc->flags.notLockable);
    }
}

TEST_F(GmmLocalMemoryTests, givenSystemMemoryAndStorageInfoWithLocalOnlyRequiredWhenPreparingFlagsForGmmThenLocalOnlyIsNotSet) {
    StorageInfo storageInfo{};
    storageInfo.localOnlyRequired = true;
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    auto gmm = std::make_unique<Gmm>(getGmmHelper(), nullptr, 1, 0, GmmResourceUsageType::oclBuffer, storageInfo, gmmRequirements);
    auto *gmmResourceDesc = &gmm->resourceCreateDesc;
    EXPECT_TRUE(gmmResourceDesc->flags.nonLocalOnly);
    EXPECT_FALSE(gmmResourceDesc->flags.localOnly);
}

TEST_F(GmmLocalMemoryTests, givenLocalMemoryAndStorageInfoWithoutLocalOnlyRequiredWhenPreparingFlagsForGmmThenLocalOnlyIsNotSet) {
    StorageInfo storageInfo{};
    storageInfo.localOnlyRequired = false;
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    auto gmm = std::make_unique<Gmm>(getGmmHelper(), nullptr, 1, 0, GmmResourceUsageType::oclBuffer, storageInfo, gmmRequirements);
    auto *gmmResourceDesc = &gmm->resourceCreateDesc;
    EXPECT_TRUE(gmmResourceDesc->flags.nonLocalOnly);
    EXPECT_FALSE(gmmResourceDesc->flags.localOnly);
}

TEST_F(GmmHelperTests, givenCompressionEnabledWhenUsingLocalMemoryAndAllocationIsNotLockableThenNotLockableAndLocalOnlyFlagsAreSetAndNonLocalOnlyIsNotSet) {
    DebugManagerStateRestore restorer;
    debugManager.flags.RenderCompressedBuffersEnabled.set(1);
    StorageInfo storageInfo{};
    storageInfo.isLockable = false;
    storageInfo.systemMemoryPlacement = false;
    storageInfo.memoryBanks.set(1);
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = true;
    auto gmm = std::make_unique<Gmm>(getGmmHelper(), nullptr, 1, 0, GmmResourceUsageType::oclBuffer, storageInfo, gmmRequirements);
    EXPECT_TRUE(gmm->isCompressionEnabled());
    auto *gmmResourceDesc = &gmm->resourceCreateDesc;
    EXPECT_FALSE(gmmResourceDesc->flags.nonLocalOnly);
    EXPECT_EQ(static_cast<bool>(defaultHwInfo->featureTable.flags.ftrLocalMemory), gmmResourceDesc->flags.localOnly);
    EXPECT_TRUE(gmmResourceDesc->flags.notLockable);
}

TEST_F(GmmHelperTests, givenCompressionSupportedWhenAllocationIsLockableThenGmmHasNoCompression) {
    DebugManagerStateRestore restorer;
    debugManager.flags.RenderCompressedBuffersEnabled.set(1);
    StorageInfo storageInfo{};
    storageInfo.isLockable = true;
    storageInfo.systemMemoryPlacement = false;
    storageInfo.memoryBanks.set(1);
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = true;
    auto gmm = std::make_unique<Gmm>(getGmmHelper(), nullptr, 1, 0, GmmResourceUsageType::oclBuffer, storageInfo, gmmRequirements);
    EXPECT_FALSE(gmm->isCompressionEnabled());
    auto *gmmResourceDesc = &gmm->resourceCreateDesc;
    EXPECT_FALSE(gmmResourceDesc->flags.notLockable);
}

TEST_F(GmmLocalMemoryTests, givenFtrLocalMemoryWhenUseSystemMemoryIsFalseAndAllocationIsNotLockableThenLocalAndNonLocalOnlyAndNotLockableFlagsAreNotSet) {
    DebugManagerStateRestore restorer;
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    for (auto csrMode = static_cast<int32_t>(CommandStreamReceiverType::hardware); csrMode < static_cast<int32_t>(CommandStreamReceiverType::typesNum); csrMode++) {
        debugManager.flags.SetCommandStreamReceiver.set(csrMode);
        StorageInfo storageInfo{};
        storageInfo.memoryBanks.set(1);
        storageInfo.systemMemoryPlacement = false;
        storageInfo.isLockable = false;
        auto gmm = std::make_unique<Gmm>(getGmmHelper(), nullptr, 1, 0, GmmResourceUsageType::oclBuffer, storageInfo, gmmRequirements);
        auto *gmmResourceDesc = &gmm->resourceCreateDesc;
        EXPECT_FALSE(gmmResourceDesc->flags.nonLocalOnly);
        EXPECT_FALSE(gmmResourceDesc->flags.localOnly);
        EXPECT_TRUE(gmmResourceDesc->flags.notLockable);
    }
}

TEST_F(MultiTileGmmTests, givenMultiTileAllocationWhenGmmIsCreatedWithEmptyMemporyBanksThenMultitileArchIsEnabled) {
    StorageInfo storageInfo;
    storageInfo.memoryBanks = 0;
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    Gmm gmm(getGmmHelper(), nullptr, 1, 0, GmmResourceUsageType::oclBuffer, storageInfo, gmmRequirements);

    auto *gmmResourceDesc = &gmm.resourceCreateDesc;
    EXPECT_TRUE(gmmResourceDesc->multiTileArch.enable);
    EXPECT_FALSE(gmmResourceDesc->multiTileArch.tileInstanced);
}

TEST_F(MultiTileGmmTests, givenMultiTileAllocationWithoutCloningWhenGmmIsCreatedThenSetMinimumOneTile) {
    StorageInfo storageInfo;
    storageInfo.memoryBanks = 1;
    storageInfo.cloningOfPageTables = false;
    storageInfo.systemMemoryPlacement = false;
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    Gmm gmm(getGmmHelper(), nullptr, 1, 0, GmmResourceUsageType::oclBuffer, storageInfo, gmmRequirements);

    auto *gmmResourceDesc = &gmm.resourceCreateDesc;
    EXPECT_TRUE(gmmResourceDesc->multiTileArch.enable);
    EXPECT_EQ(1u, gmmResourceDesc->multiTileArch.gpuVaMappingSet);
    EXPECT_EQ(1u, gmmResourceDesc->multiTileArch.localMemPreferredSet);
    EXPECT_EQ(1u, gmmResourceDesc->multiTileArch.localMemEligibilitySet);
    EXPECT_FALSE(gmmResourceDesc->multiTileArch.tileInstanced);
}

TEST_F(MultiTileGmmTests, givenMultiTileWhenGmmIsCreatedWithNonLocalMemoryThenMultitileArchIsPropertlyFilled) {
    StorageInfo storageInfo;
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    Gmm gmm(getGmmHelper(), nullptr, 1, 0, GmmResourceUsageType::oclBuffer, storageInfo, gmmRequirements);

    auto *gmmResourceDesc = &gmm.resourceCreateDesc;
    EXPECT_TRUE(gmmResourceDesc->multiTileArch.enable);
    EXPECT_EQ(customTileMask, gmmResourceDesc->multiTileArch.gpuVaMappingSet);
    EXPECT_EQ(0u, gmmResourceDesc->multiTileArch.localMemPreferredSet);
    EXPECT_EQ(0u, gmmResourceDesc->multiTileArch.localMemEligibilitySet);
    EXPECT_FALSE(gmmResourceDesc->multiTileArch.tileInstanced);
}

TEST_F(MultiTileGmmTests, givenMultiTileWhenGmmIsCreatedWithSpecificMemoryBanksThenMultitileArchIsEnabled) {
    StorageInfo storageInfo;
    storageInfo.systemMemoryPlacement = false;
    storageInfo.memoryBanks = 1u;
    storageInfo.cloningOfPageTables = false;
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    Gmm gmm(getGmmHelper(), nullptr, 1, 0, GmmResourceUsageType::oclBuffer, storageInfo, gmmRequirements);

    auto *gmmResourceDesc = &gmm.resourceCreateDesc;
    EXPECT_TRUE(gmmResourceDesc->multiTileArch.enable);
    EXPECT_EQ(storageInfo.memoryBanks, gmmResourceDesc->multiTileArch.localMemPreferredSet);
    EXPECT_EQ(storageInfo.memoryBanks, gmmResourceDesc->multiTileArch.gpuVaMappingSet);
    EXPECT_EQ(storageInfo.memoryBanks, gmmResourceDesc->multiTileArch.localMemEligibilitySet);
    EXPECT_FALSE(gmmResourceDesc->multiTileArch.tileInstanced);
}

TEST_F(MultiTileGmmTests, givenMultiTileWhenGmmIsCreatedWithCloningEnabledThenGpuVaMappingDependsOnPageTablesVisibityBitfield) {
    StorageInfo storageInfo;
    storageInfo.memoryBanks = 2u;
    storageInfo.cloningOfPageTables = true;
    storageInfo.systemMemoryPlacement = false;
    storageInfo.pageTablesVisibility = 3u;
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    Gmm gmm(getGmmHelper(), nullptr, 1, 0, GmmResourceUsageType::oclBuffer, storageInfo, gmmRequirements);

    auto *gmmResourceDesc = &gmm.resourceCreateDesc;
    EXPECT_TRUE(gmmResourceDesc->multiTileArch.enable);
    EXPECT_EQ(storageInfo.memoryBanks, gmmResourceDesc->multiTileArch.localMemPreferredSet);
    EXPECT_EQ(storageInfo.pageTablesVisibility, gmmResourceDesc->multiTileArch.gpuVaMappingSet);
    EXPECT_EQ(storageInfo.memoryBanks, gmmResourceDesc->multiTileArch.localMemEligibilitySet);
    EXPECT_FALSE(gmmResourceDesc->multiTileArch.tileInstanced);
}

TEST_F(MultiTileGmmTests, whenAllocationIsTileInstancedWithoutClonningPageTablesThenResourceParamsHaveTileInstancedEnabled) {
    StorageInfo storageInfo;
    storageInfo.cloningOfPageTables = false;
    storageInfo.tileInstanced = true;
    storageInfo.memoryBanks = 2u;
    storageInfo.systemMemoryPlacement = false;
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    Gmm gmm(getGmmHelper(), nullptr, 1, 0, GmmResourceUsageType::oclBuffer, storageInfo, gmmRequirements);

    auto *gmmResourceDesc = &gmm.resourceCreateDesc;
    EXPECT_TRUE(gmmResourceDesc->multiTileArch.enable);
    EXPECT_TRUE(gmmResourceDesc->multiTileArch.tileInstanced);
}

TEST_F(MultiTileGmmTests, whenAllocationIsTileInstancedWithClonningPageTablesThenResourceParamsHaveTileInstancedDisabled) {
    StorageInfo storageInfo;
    storageInfo.cloningOfPageTables = true;
    storageInfo.tileInstanced = true;
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    Gmm gmm(getGmmHelper(), nullptr, 1, 0, GmmResourceUsageType::oclBuffer, storageInfo, gmmRequirements);

    auto *gmmResourceDesc = &gmm.resourceCreateDesc;
    EXPECT_TRUE(gmmResourceDesc->multiTileArch.enable);
    EXPECT_FALSE(gmmResourceDesc->multiTileArch.tileInstanced);
}

struct PhysicalAdaptersGmmTests : GmmLocalMemoryTests {
    PhysicalAdaptersGmmTests() {
        localPlatformDevice.capabilityTable.numPhysicalAdapters = 2u;
    }

    StorageInfo createLocalStorageInfo(uint32_t subDeviceBitfield) {
        StorageInfo storageInfo;
        storageInfo.subDeviceBitfield = subDeviceBitfield;
        storageInfo.memoryBanks = subDeviceBitfield;
        storageInfo.systemMemoryPlacement = false;
        return storageInfo;
    }

    GmmRequirements gmmRequirements{};
};

TEST_F(PhysicalAdaptersGmmTests, givenMultiplePhysicalAdaptersWhenBufferGmmOfSubDeviceIsCreatedInLocalMemoryThenPhysicalAdapterIndexOfThatSubDeviceIsSet) {
    const std::pair<uint32_t, uint32_t> subDeviceBitfieldsAndAdapterIndices[] = {{0b10u, 1u}, {0b01u, 0u}};
    for (const auto &[subDeviceBitfield, expectedAdapterIndex] : subDeviceBitfieldsAndAdapterIndices) {
        Gmm gmm(getGmmHelper(), nullptr, 1, 0, GmmResourceUsageType::oclBuffer, createLocalStorageInfo(subDeviceBitfield), gmmRequirements);

        auto mockResourceInfo = static_cast<MockGmmResourceInfo *>(gmm.gmmResourceInfo.get());
        EXPECT_EQ(1u, mockResourceInfo->setPhysicalAdapterIndexCalled);
        EXPECT_EQ(expectedAdapterIndex, mockResourceInfo->physicalAdapterIndex);
    }
}

TEST_F(PhysicalAdaptersGmmTests, givenMultiplePhysicalAdaptersWhenImageGmmOfSubDeviceIsCreatedInLocalMemoryThenPhysicalAdapterIndexOfThatSubDeviceIsSet) {
    ImageDescriptor imgDesc = {};
    imgDesc.imageType = ImageType::image2D;
    imgDesc.imageWidth = 4;
    imgDesc.imageHeight = 4;
    imgDesc.imageDepth = 1;
    auto imgInfo = MockGmm::initImgInfo(imgDesc, 0, nullptr);
    Gmm gmm(getGmmHelper(), imgInfo, createLocalStorageInfo(0b10u), false);

    auto mockResourceInfo = static_cast<MockGmmResourceInfo *>(gmm.gmmResourceInfo.get());
    EXPECT_EQ(1u, mockResourceInfo->setPhysicalAdapterIndexCalled);
    EXPECT_EQ(1u, mockResourceInfo->physicalAdapterIndex);
}

TEST_F(PhysicalAdaptersGmmTests, givenMultiplePhysicalAdaptersWhenGmmOfRootDeviceIsCreatedInLocalMemoryOfOneBankThenPhysicalAdapterIndexIsNotSet) {
    for (const auto subDeviceBitfield : {0b11u, 0u}) {
        auto storageInfo = createLocalStorageInfo(subDeviceBitfield);
        storageInfo.memoryBanks = 0b10u;
        Gmm gmm(getGmmHelper(), nullptr, 1, 0, GmmResourceUsageType::oclBuffer, storageInfo, gmmRequirements);

        EXPECT_EQ(0u, static_cast<MockGmmResourceInfo *>(gmm.gmmResourceInfo.get())->setPhysicalAdapterIndexCalled);
    }
}

TEST_F(PhysicalAdaptersGmmTests, givenMultiplePhysicalAdaptersWhenGmmOfSubDeviceBeyondPhysicalAdaptersIsCreatedThenPhysicalAdapterIndexIsNotSet) {
    Gmm gmm(getGmmHelper(), nullptr, 1, 0, GmmResourceUsageType::oclBuffer, createLocalStorageInfo(0b100u), gmmRequirements);

    EXPECT_EQ(0u, static_cast<MockGmmResourceInfo *>(gmm.gmmResourceInfo.get())->setPhysicalAdapterIndexCalled);
}

TEST_F(PhysicalAdaptersGmmTests, givenMultiplePhysicalAdaptersWhenGmmIsCreatedInSystemMemoryThenPhysicalAdapterIndexIsNotSet) {
    StorageInfo storageInfo;
    storageInfo.subDeviceBitfield = 0b10u;
    storageInfo.memoryBanks = 0b10u;
    Gmm gmm(getGmmHelper(), nullptr, 1, 0, GmmResourceUsageType::oclBuffer, storageInfo, gmmRequirements);

    EXPECT_EQ(0u, static_cast<MockGmmResourceInfo *>(gmm.gmmResourceInfo.get())->setPhysicalAdapterIndexCalled);
}

TEST_F(PhysicalAdaptersGmmTests, givenMultiplePhysicalAdaptersWhenGmmIsCreatedForHostPointerThenPhysicalAdapterIndexIsNotSet) {
    alignas(MemoryConstants::pageSize) uint8_t hostMemory[MemoryConstants::pageSize];
    Gmm gmm(getGmmHelper(), hostMemory, sizeof(hostMemory), 0, GmmResourceUsageType::oclBuffer, createLocalStorageInfo(0b10u), gmmRequirements);

    EXPECT_EQ(0u, static_cast<MockGmmResourceInfo *>(gmm.gmmResourceInfo.get())->setPhysicalAdapterIndexCalled);
}

TEST_F(PhysicalAdaptersGmmTests, givenMultiplePhysicalAdaptersAndLocalMemoryDisabledWhenGmmIsCreatedThenPhysicalAdapterIndexIsNotSet) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableLocalMemory.set(0);
    Gmm gmm(getGmmHelper(), nullptr, 1, 0, GmmResourceUsageType::oclBuffer, createLocalStorageInfo(0b10u), gmmRequirements);

    EXPECT_EQ(0u, static_cast<MockGmmResourceInfo *>(gmm.gmmResourceInfo.get())->setPhysicalAdapterIndexCalled);
}

TEST_F(PhysicalAdaptersGmmTests, givenSinglePhysicalAdapterWhenGmmIsCreatedInLocalMemoryThenPhysicalAdapterIndexIsNotSet) {
    for (const auto numPhysicalAdapters : {0u, 1u}) {
        executionEnvironment->rootDeviceEnvironments[0]->getMutableHardwareInfo()->capabilityTable.numPhysicalAdapters = numPhysicalAdapters;
        Gmm gmm(getGmmHelper(), nullptr, 1, 0, GmmResourceUsageType::oclBuffer, createLocalStorageInfo(0b10u), gmmRequirements);

        EXPECT_EQ(0u, static_cast<MockGmmResourceInfo *>(gmm.gmmResourceInfo.get())->setPhysicalAdapterIndexCalled);
    }
}

TEST(GmmFormatTest, givenEachGmmFormatWhenTranslatingToGmmResourceFormatThenFormatWithSameNameIsReturned) {
#define NEO_GMM_FORMAT(neoName, gmmName) \
    EXPECT_EQ(GMM_FORMAT_##gmmName, toGmmResourceFormat(GmmFormat::neoName));
#include "shared/source/gmm_helper/gmm_formats.inl"
#undef NEO_GMM_FORMAT
}

TEST(GmmFormatTest, givenInvalidGmmFormatWhenTranslatingToGmmResourceFormatThenInvalidFormatIsReturned) {
    EXPECT_EQ(GMM_FORMAT_INVALID, toGmmResourceFormat(GmmFormat::invalid));
}

TEST(GmmResourceUsageTest, givenEachGmmResourceUsageWhenTranslatingToGmmResourceUsageThenUsageWithSameNameIsReturned) {
#define NEO_GMM_RESOURCE_USAGE(neoName, gmmUsage) \
    EXPECT_EQ(gmmUsage, toGmmResourceUsage(GmmResourceUsageType::neoName));
#include "gmm_resource_usages.inl"
#undef NEO_GMM_RESOURCE_USAGE
}

TEST(GmmResourceUsageTest, givenUnknownGmmResourceUsageWhenTranslatingToGmmResourceUsageThenUnknownUsageIsReturned) {
    EXPECT_EQ(GMM_RESOURCE_USAGE_UNKNOWN, toGmmResourceUsage(GmmResourceUsageType::unknown));
}

TEST(GmmResourceCreateDescTest, givenResourceCreateDescWhenTranslatingToGmmResCreateParamsThenShapeFormatAndUsageAreTranslated) {
    GmmResourceCreateDesc resourceDesc{};
    resourceDesc.type = GmmResourceType::image3D;
    resourceDesc.format = GmmFormat::r8g8b8a8Unorm;
    resourceDesc.usage = GmmResourceUsageType::oclImage;
    resourceDesc.width = 0x1'0000'0001ULL;
    resourceDesc.height = 32;
    resourceDesc.depth = 4;
    resourceDesc.arraySize = 2;
    resourceDesc.maxLod = 3;
    resourceDesc.alignment = 4096;

    auto params = toGmmResCreateParams(resourceDesc);

    EXPECT_EQ(RESOURCE_3D, params.Type);
    EXPECT_EQ(GMM_FORMAT_R8G8B8A8_UNORM, params.Format);
    EXPECT_EQ(GMM_RESOURCE_USAGE_OCL_IMAGE, params.Usage);
    EXPECT_EQ(0x1'0000'0001ULL, params.BaseWidth64);
    EXPECT_EQ(32u, params.BaseHeight);
    EXPECT_EQ(4u, params.Depth);
    EXPECT_EQ(2u, params.ArraySize);
    EXPECT_EQ(3u, params.MaxLod);
    EXPECT_EQ(4096u, params.BaseAlignment);
}

TEST(GmmResourceCreateDescTest, givenEachResourceTypeWhenTranslatingToGmmResCreateParamsThenGmmResourceTypeIsSet) {
    for (const auto &[type, gmmType] : {std::pair{GmmResourceType::invalid, RESOURCE_INVALID}, std::pair{GmmResourceType::buffer, RESOURCE_BUFFER},
                                        std::pair{GmmResourceType::image1D, RESOURCE_1D}, std::pair{GmmResourceType::image2D, RESOURCE_2D},
                                        std::pair{GmmResourceType::image3D, RESOURCE_3D}}) {
        GmmResourceCreateDesc resourceDesc{};
        resourceDesc.type = type;
        EXPECT_EQ(gmmType, toGmmResCreateParams(resourceDesc).Type);
    }
}

TEST(GmmResourceCreateDescTest, givenEachTilingModeWhenTranslatingToGmmResCreateParamsThenOnlyMatchingTilingFlagIsSet) {
    for (const auto tiling : {ImageTilingMode::notTiled, ImageTilingMode::tiledW, ImageTilingMode::tiledX, ImageTilingMode::tiledY,
                              ImageTilingMode::tiledYf, ImageTilingMode::tiledYs, ImageTilingMode::tiled4, ImageTilingMode::tiled64}) {
        GmmResourceCreateDesc resourceDesc{};
        resourceDesc.tiling = tiling;
        auto params = toGmmResCreateParams(resourceDesc);
        EXPECT_EQ(tiling == ImageTilingMode::tiledW, params.Flags.Info.TiledW);
        EXPECT_EQ(tiling == ImageTilingMode::tiledX, params.Flags.Info.TiledX);
        EXPECT_EQ(tiling == ImageTilingMode::tiledY, params.Flags.Info.TiledY);
        EXPECT_EQ(tiling == ImageTilingMode::tiledYf, params.Flags.Info.TiledYf);
        EXPECT_EQ(tiling == ImageTilingMode::tiledYs, params.Flags.Info.TiledYs);
        EXPECT_EQ(tiling == ImageTilingMode::tiled4, params.Flags.Info.Tile4);
        EXPECT_EQ(tiling == ImageTilingMode::tiled64, params.Flags.Info.Tile64);
    }
}

TEST(GmmResourceCreateDescTest, givenExistingSystemMemoryWhenTranslatingToGmmResCreateParamsThenExistingSysMemIsSet) {
    uintptr_t addressWithHighestBitSet = 0xffff0000;
    GmmResourceCreateDesc resourceDesc{};
    resourceDesc.existingSysMem = reinterpret_cast<const void *>(addressWithHighestBitSet);
    resourceDesc.existingSysMemSize = MemoryConstants::pageSize;

    auto params = toGmmResCreateParams(resourceDesc);

    EXPECT_EQ(1u, params.Flags.Info.ExistingSysMem);
    EXPECT_EQ(0x00000000ffff0000ULL, params.pExistingSysMem);
    EXPECT_EQ(MemoryConstants::pageSize, params.ExistingSysMemSize);
}

TEST(GmmResourceCreateDescTest, givenNoExistingSystemMemoryWhenTranslatingToGmmResCreateParamsThenExistingSysMemIsNotSet) {
    GmmResourceCreateDesc resourceDesc{};
    resourceDesc.existingSysMemSize = MemoryConstants::pageSize;

    auto params = toGmmResCreateParams(resourceDesc);

    EXPECT_EQ(0u, params.Flags.Info.ExistingSysMem);
    EXPECT_EQ(0u, params.pExistingSysMem);
    EXPECT_EQ(0u, params.ExistingSysMemSize);
}

namespace {
using GmmResourceCreateDescSetter = void (*)(GmmResourceCreateDesc &);

constexpr std::array<GmmResourceCreateDescSetter, 18> gmmResourceCreateDescBoolSetters = {
    [](GmmResourceCreateDesc &desc) { desc.flags.linear = true; },
    [](GmmResourceCreateDesc &desc) { desc.flags.cpuCacheable = true; },
    [](GmmResourceCreateDesc &desc) { desc.flags.localOnly = true; },
    [](GmmResourceCreateDesc &desc) { desc.flags.nonLocalOnly = true; },
    [](GmmResourceCreateDesc &desc) { desc.flags.notLockable = true; },
    [](GmmResourceCreateDesc &desc) { desc.flags.noGfxMemory = true; },
    [](GmmResourceCreateDesc &desc) { desc.flags.noOptimizationPadding = true; },
    [](GmmResourceCreateDesc &desc) { desc.flags.noRestriction = true; },
    [](GmmResourceCreateDesc &desc) { desc.flags.texture = true; },
    [](GmmResourceCreateDesc &desc) { desc.flags.hvAlign4Forced = true; },
    [](GmmResourceCreateDesc &desc) { desc.compression.renderCompressed = true; },
    [](GmmResourceCreateDesc &desc) { desc.compression.mediaCompressed = true; },
    [](GmmResourceCreateDesc &desc) { desc.compression.notCompressed = true; },
    [](GmmResourceCreateDesc &desc) { desc.compression.ccs = true; },
    [](GmmResourceCreateDesc &desc) { desc.compression.unifiedAuxSurface = true; },
    [](GmmResourceCreateDesc &desc) { desc.compression.indirectClearColor = true; },
    [](GmmResourceCreateDesc &desc) { desc.multiTileArch.enable = true; },
    [](GmmResourceCreateDesc &desc) { desc.multiTileArch.tileInstanced = true; }};

std::array<bool, 18> getGmmResCreateParamsBoolFlags(const GMM_RESCREATE_PARAMS &params) {
    return {params.Flags.Info.Linear != 0, params.Flags.Info.Cacheable != 0, params.Flags.Info.LocalOnly != 0,
            params.Flags.Info.NonLocalOnly != 0, params.Flags.Info.NotLockable != 0, params.NoGfxMemory != 0,
            params.Flags.Info.NoOptimizationPadding != 0, params.Flags.Gpu.NoRestriction != 0, params.Flags.Gpu.Texture != 0,
            params.Flags.Wa.__ForceOtherHVALIGN4 != 0, params.Flags.Info.RenderCompressed != 0, params.Flags.Info.MediaCompressed != 0,
            params.Flags.Info.NotCompressed != 0, params.Flags.Gpu.CCS != 0, params.Flags.Gpu.UnifiedAuxSurface != 0,
            params.Flags.Gpu.IndirectClearColor != 0, params.MultiTileArch.Enable != 0, params.MultiTileArch.TileInstanced != 0};
}
} // namespace

TEST(GmmResourceCreateDescTest, givenSingleFlagSetWhenTranslatingToGmmResCreateParamsThenOnlyMatchingGmmFlagIsSet) {
    for (size_t setterIndex = 0; setterIndex < gmmResourceCreateDescBoolSetters.size(); setterIndex++) {
        GmmResourceCreateDesc resourceDesc{};
        gmmResourceCreateDescBoolSetters[setterIndex](resourceDesc);

        auto translatedFlags = getGmmResCreateParamsBoolFlags(toGmmResCreateParams(resourceDesc));

        for (size_t flagIndex = 0; flagIndex < translatedFlags.size(); flagIndex++) {
            EXPECT_EQ(setterIndex == flagIndex, translatedFlags[flagIndex]) << "set " << setterIndex << ", checked " << flagIndex;
        }
    }
}

TEST(GmmResourceCreateDescTest, givenMultiTileArchMasksWhenTranslatingToGmmResCreateParamsThenEachMaskIsCopiedToItsField) {
    GmmResourceCreateDesc resourceDesc{};
    resourceDesc.multiTileArch.gpuVaMappingSet = 0b0001;
    resourceDesc.multiTileArch.localMemPreferredSet = 0b0010;
    resourceDesc.multiTileArch.localMemEligibilitySet = 0b0100;

    auto params = toGmmResCreateParams(resourceDesc);

    EXPECT_EQ(0b0001u, params.MultiTileArch.GpuVaMappingSet);
    EXPECT_EQ(0b0010u, params.MultiTileArch.LocalMemPreferredSet);
    EXPECT_EQ(0b0100u, params.MultiTileArch.LocalMemEligibilitySet);
}
