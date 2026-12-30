/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/command_stream/command_stream_receiver.h"
#include "shared/source/gmm_helper/gmm.h"
#include "shared/source/gmm_helper/gmm_helper.h"
#include "shared/source/gmm_helper/gmm_resource_usage_type.h"
#include "shared/source/helpers/compiler_product_helper.h"
#include "shared/source/os_interface/driver_info.h"
#include "shared/source/os_interface/windows/wddm/um_km_data_translator.h"
#include "shared/source/os_interface/windows/wddm_allocation.h"
#include "shared/source/release_helpers/caps/caps_setup.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/helpers/stream_capture.h"
#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/mocks/mock_device.h"
#include "shared/test/common/mocks/mock_gmm_client_context.h"
#include "shared/test/common/mocks/mock_io_functions.h"
#include "shared/test/common/mocks/mock_os_context.h"
#include "shared/test/common/mocks/mock_product_helper.h"
#include "shared/test/common/os_interface/windows/wddm_fixture.h"

namespace NEO {
std::unique_ptr<HwDeviceIdWddm> createHwDeviceIdFromAdapterLuid(OsEnvironmentWin &osEnvironment, LUID adapterLuid, uint32_t nodeMask);

using WddmTests = WddmTestWithMockGdiDll;

TEST_F(WddmTests, givenNonZeroRenderBlockIdAndOverrideHwIpVersionWhenPopulatingIpVersionThenOverrideIsUsed) {
    DebugManagerStateRestore restorer;
    constexpr int32_t overrideHwIpVersion = 0x12345678;
    debugManager.flags.OverrideHwIpVersion.set(overrideHwIpVersion);
    wddm->gfxPlatform->sRenderBlockID.Value = 0x01020304;

    HardwareInfo hwInfo = *defaultHwInfo;
    wddm->populateIpVersion(hwInfo);

    EXPECT_EQ(static_cast<uint32_t>(overrideHwIpVersion), hwInfo.ipVersion.value);
}

TEST_F(WddmTests, givenDefaultPlatformWhenTranslatingFromKmdThenProductFamilyIsNotChanged) {
    auto platform = defaultHwInfo->platform;
    platform.eProductFamily = defaultHwInfo->platform.eProductFamily;
    wddm->translateFromKmd(platform);
    EXPECT_EQ(defaultHwInfo->platform.eProductFamily, platform.eProductFamily);
}

TEST_F(WddmTests, givenNotMappedProductWhenTranslatingFromKmdThenPlatformIsNotChanged) {
    auto platform = defaultHwInfo->platform;
    platform.eProductFamily = IGFX_DG2;
    platform.eRenderCoreFamily = IGFX_UNKNOWN_CORE;
    platform.usDeviceID = 0x1234u;
    wddm->translateFromKmd(platform);
    EXPECT_EQ(IGFX_DG2, platform.eProductFamily);
    EXPECT_EQ(IGFX_UNKNOWN_CORE, platform.eRenderCoreFamily);
    EXPECT_EQ(0x1234u, platform.usDeviceID);
}

TEST_F(WddmTests, whenCreatingAllocation64kThenDoNotCreateResource) {
    init();

    D3DKMT_HANDLE handle;
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = true;
    Gmm gmm(executionEnvironment->rootDeviceEnvironments[0]->getGmmHelper(), nullptr, 20, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements);

    EXPECT_TRUE(wddm->createAllocation(&gmm, handle));
    auto gdiParam = getMockAllocationFcn();
    EXPECT_EQ(0u, gdiParam->Flags.CreateResource);
    EXPECT_TRUE(wddm->destroyAllocations(&handle, 1, 0));
}

TEST_F(WddmTests, whenInitializingWddmThenSetTimestampFrequencyToCorrectValue) {
    EXPECT_EQ(0u, wddm->timestampFrequency);
    init();
    EXPECT_EQ(1u, wddm->timestampFrequency);
}

TEST_F(WddmTests, whenInitializingWddmThenCapsAreSetupBasedOnIpVersion) {
    auto hardwareInfo = rootDeviceEnvironment->getMutableHardwareInfo();
    auto &compilerProductHelper = rootDeviceEnvironment->getHelper<CompilerProductHelper>();

    HardwareIpVersion expectedIpVersion{};
    expectedIpVersion.value = compilerProductHelper.getHwIpVersion(*hardwareInfo);
    auto expectedCaps = resolveCaps(expectedIpVersion);
    ASSERT_TRUE(expectedCaps.has_value());

    hardwareInfo->caps.dotProductAccumulateSystolicSupported = !expectedCaps->dotProductAccumulateSystolicSupported;

    init();

    EXPECT_EQ(expectedIpVersion.value, hardwareInfo->ipVersion.value);
    EXPECT_EQ(expectedCaps->dotProductAccumulateSystolicSupported, hardwareInfo->caps.dotProductAccumulateSystolicSupported);
}

TEST_F(WddmTests, givenWddmWhenPassesCorrectHandleToVerifySharedHandleThenReturnTrue) {
    init();
    D3DKMT_HANDLE handle = 1u;
    EXPECT_TRUE(wddm->verifySharedHandle(handle));
}

TEST_F(WddmTests, givenWddmWhenPassesIncorrectHandleToVerifySharedHandleThenReturnFalse) {
    init();
    D3DKMT_HANDLE handle = 0u;
    EXPECT_FALSE(wddm->verifySharedHandle(handle));
}

TEST_F(WddmTests, givenWddmWhenPassesCorrectHandleToVerifyNTHandleThenReturnTrue) {
    init();
    uint32_t temp = 0;
    HANDLE handle = &temp;
    EXPECT_TRUE(wddm->verifyNTHandle(handle));
}

TEST_F(WddmTests, givenWddmWhenPassesIncorrectHandleToVerifyNTHandleThenReturnFalse) {
    init();
    HANDLE handle = nullptr;
    EXPECT_FALSE(wddm->verifyNTHandle(handle));
}

TEST_F(WddmTests, whenCheckedIfResourcesCleanupCanBeSkippedThenReturnsFalse) {
    init();
    EXPECT_FALSE(wddm->skipResourceCleanup());
    EXPECT_TRUE(wddm->isDriverAvailable());
}

TEST_F(WddmTests, whenCheckedIfDebugAttachAvailableThenReturnsFalse) {
    init();
    EXPECT_FALSE(wddm->isDebugAttachAvailable());
}

TEST_F(WddmTests, whenGettingDeviceMemoryPhysicalSizeThenZeroIsReturned) {
    init();
    EXPECT_EQ(0u, wddm->getDeviceMemoryPhysicalSizeInBytes(0));
}

TEST_F(WddmTests, whenGettingDeviceMemoryMaxClockRateThenZeroIsReturned) {
    init();
    EXPECT_EQ(0u, wddm->getDeviceMemoryMaxClockRateInMhz(0));
}

TEST_F(WddmTests, whenGettingDeviceMemoryMaxBandwidthThenZeroIsReturned) {
    init();
    EXPECT_EQ(0u, wddm->getDeviceMemoryMaxBandwidthInMegaBytesPerSecond(0));
}

TEST_F(WddmTests, whenCreatingContextWithPowerHintSuccessIsReturned) {
    init();
    auto newContext = osContext.get();
    newContext->setUmdPowerHintValue(1);
    EXPECT_EQ(1, newContext->getUmdPowerHintValue());
    wddm->createContext(*newContext);
    EXPECT_TRUE(wddm->createContext(*newContext));
}

TEST_F(WddmTests, whenCreatingContextThenUmdTypeInPrivateDataIsSetToOpenCL) {
    init();
    auto newContext = osContext.get();
    wddm->createContext(*newContext);
    auto data = getCreateContextDataFcn();
    auto umdType = reinterpret_cast<CREATECONTEXT_PVTDATA *>(data->pPrivateDriverData)->UmdContextType;
    EXPECT_EQ(umdType, UMD_OCL);
}

TEST_F(WddmTests, givenPeerPagingQueuesCreatedWhenInitializingWddmThenEveryPhysicalAdapterIsExposedAsSubDevice) {
    wddm->numPhysicalAdapters = 3u;
    init();
    auto hwInfo = rootDeviceEnvironment->getHardwareInfo();
    EXPECT_EQ(3u, hwInfo->capabilityTable.numPhysicalAdapters);
    EXPECT_EQ(3u, GfxCoreHelper::getSubDevicesCount(hwInfo));
}

TEST_F(WddmTests, givenFtrMultiTileArchReportedWhenInitializingWddmWithMultiplePhysicalAdaptersThenFtrMultiTileArchIsCleared) {
    VariableBackup<SKU_FEATURE_TABLE> skuTableBackup(&getAdapterInfoAddressFcn()->SkuTable);
    getAdapterInfoAddressFcn()->SkuTable.FtrMultiTileArch = 1;

    wddm->numPhysicalAdapters = 2u;
    init();
    EXPECT_FALSE(wddm->featureTable->flags.ftrMultiTileArch);
    EXPECT_FALSE(rootDeviceEnvironment->getHardwareInfo()->featureTable.flags.ftrMultiTileArch);
}

TEST_F(WddmTests, whenftrEuDebugIsFalseThenDebuggingEnabledReturnsFalse) {
    init();
    EXPECT_FALSE(wddm->isDebugAttachAvailable());
}

TEST_F(WddmTests, whenProgramDebugIsEnabledAndCreatingContextWithInternalEngineThenDebuggableContextReturnsFalse) {
    executionEnvironment->setDebuggingMode(NEO::DebuggingMode::online);
    wddm->init();
    OsContextWin osContext(*wddm, 0, 5u, EngineDescriptorHelper::getDefaultDescriptor({aub_stream::EngineType::ENGINE_RCS, EngineUsage::internal}));
    osContext.ensureContextInitialized();
    EXPECT_FALSE(osContext.isDebuggableContext());
}

TEST_F(WddmTests, WhenCallingInitializeContextWithContextCreateDisabledFlagEnabledThenContextHandleIsNull) {
    DebugManagerStateRestore restorer;
    debugManager.flags.NEO_L0_SYSMAN_NO_CONTEXT_MODE.set(true);
    init();
    auto newContext = osContext.get();
    EXPECT_TRUE(newContext->ensureContextInitialized());
    EXPECT_EQ(0u, newContext->getWddmContextHandle());
}

TEST_F(WddmTests, WhenCallingReInitializeContextWithContextCreateDisabledFlagEnabledThenContextHandleIsNull) {
    DebugManagerStateRestore restorer;
    debugManager.flags.NEO_L0_SYSMAN_NO_CONTEXT_MODE.set(true);
    init();
    auto newContext = osContext.get();
    newContext->reInitializeContext();
    EXPECT_EQ(0u, newContext->getWddmContextHandle());
}

TEST_F(WddmTests, givenFailedAilInitializationResultWhenInitializingWddmThenReturnFalse) {
    MockExecutionEnvironment executionEnvironment;
    MockRootDeviceEnvironment mockRootDeviceEnvironment(executionEnvironment);
    mockRootDeviceEnvironment.ailInitializationResult = false;

    auto wddm = Wddm::createWddm(nullptr, mockRootDeviceEnvironment);
    auto res = wddm->init();
    EXPECT_FALSE(res);
}

TEST(WddmNewRsourceTest, whenSetNewResourcesBoundToPageTableThenSetInContextFromProperRootDeviceEnvironment) {
    MockExecutionEnvironment executionEnvironment;
    executionEnvironment.prepareRootDeviceEnvironments(2);
    WddmMock *mockWddm;
    for (int i = 0; i < 2; ++i) {
        *executionEnvironment.rootDeviceEnvironments[i]->getMutableHardwareInfo() = *defaultHwInfo;
        auto wddm = static_cast<WddmMock *>(Wddm::createWddm(nullptr, *executionEnvironment.rootDeviceEnvironments[i]));
        auto wddmMockInterface = new WddmMockInterface20(*wddm);
        wddm->wddmInterface.reset(wddmMockInterface);
        mockWddm = wddm;
        executionEnvironment.rootDeviceEnvironments[i]->osInterface = std::make_unique<OSInterface>();
        executionEnvironment.rootDeviceEnvironments[i]->osInterface->setDriverModel(std::unique_ptr<DriverModel>(wddm));
        executionEnvironment.rootDeviceEnvironments[i]->memoryOperationsInterface = std::make_unique<WddmMemoryOperationsHandler>(wddm);
        executionEnvironment.rootDeviceEnvironments[i]->initHelpers();
    }
    executionEnvironment.initializeMemoryManager();
    auto csr1 = std::unique_ptr<CommandStreamReceiver>(createCommandStream(executionEnvironment, 0, 1));
    auto csr2 = std::unique_ptr<CommandStreamReceiver>(createCommandStream(executionEnvironment, 1, 1));
    EngineDescriptor engineDesc({aub_stream::ENGINE_CCS, EngineUsage::regular}, 1, PreemptionMode::Disabled, false);
    executionEnvironment.memoryManager->createAndRegisterOsContext(csr1.get(), engineDesc);
    executionEnvironment.memoryManager->createAndRegisterOsContext(csr2.get(), engineDesc);

    auto engines = executionEnvironment.memoryManager->getRegisteredEngines(0);
    for (const auto &engine : engines) {
        EXPECT_EQ(engine.osContext->peekTlbFlushCounter(), 0u);
    }
    engines = executionEnvironment.memoryManager->getRegisteredEngines(1);
    for (const auto &engine : engines) {
        EXPECT_EQ(engine.osContext->peekTlbFlushCounter(), 0u);
    }

    mockWddm->setNewResourceBoundToPageTable();

    engines = executionEnvironment.memoryManager->getRegisteredEngines(0);
    for (const auto &engine : engines) {
        EXPECT_EQ(engine.osContext->peekTlbFlushCounter(), 0u);
    }
    engines = executionEnvironment.memoryManager->getRegisteredEngines(1);
    for (const auto &engine : engines) {
        EXPECT_EQ(engine.osContext->peekTlbFlushCounter(), executionEnvironment.rootDeviceEnvironments[1]->getProductHelper().isTlbFlushRequired());
    }

    executionEnvironment.memoryManager->unregisterEngineForCsr(csr1.get());
    executionEnvironment.memoryManager->unregisterEngineForCsr(csr2.get());
}

TEST(WddmPciSpeedInfoTest, WhenGetPciSpeedInfoIsCalledThenUnknownIsReturned) {
    MockExecutionEnvironment executionEnvironment;
    RootDeviceEnvironment rootDeviceEnvironment(executionEnvironment);
    auto wddm = Wddm::createWddm(nullptr, rootDeviceEnvironment);
    wddm->init();
    auto speedInfo = wddm->getPciSpeedInfo();

    EXPECT_EQ(-1, speedInfo.genVersion);
    EXPECT_EQ(-1, speedInfo.width);
    EXPECT_EQ(-1, speedInfo.maxBandwidth);
}

TEST_F(WddmTests, whenGetAdapterLuidThenLuidIsReturned) {
    HwDeviceIdWddm *hwDeviceId = new HwDeviceIdWddm(0, {0, 0}, 1u, executionEnvironment->osEnvironment.get(), nullptr);
    wddm->hwDeviceId.reset(hwDeviceId);

    auto luid = wddm->getAdapterLuid();
    EXPECT_TRUE(luid.HighPart == 0 && luid.LowPart == 0);
}

TEST_F(WddmTests, GivenDebugFlagDisablesEvictIfNecessarySupportThenFlagIsFalse) {
    DebugManagerStateRestore restorer{};
    debugManager.flags.PlaformSupportEvictIfNecessaryFlag.set(0);

    wddm->setPlatformSupportEvictIfNecessaryFlag();
    EXPECT_FALSE(wddm->platformSupportsEvictIfNecessary);
}

TEST_F(WddmTests, GivenDebugFlagEnablesEvictIfNecessarySupportThenFlagIsTrue) {
    DebugManagerStateRestore restorer{};
    debugManager.flags.PlaformSupportEvictIfNecessaryFlag.set(1);

    wddm->setPlatformSupportEvictIfNecessaryFlag();
    EXPECT_TRUE(wddm->platformSupportsEvictIfNecessary);
}

TEST_F(WddmTests, givenDebugFlagForceEvictOnlyIfNecessaryAllValuesThenForceSettingIsSetCorrectly) {
    DebugManagerStateRestore restorer{};

    wddm->setPlatformSupportEvictIfNecessaryFlag();
    EXPECT_EQ(-1, wddm->forceEvictOnlyIfNecessary);

    debugManager.flags.ForceEvictOnlyIfNecessaryFlag.set(0);
    wddm->setPlatformSupportEvictIfNecessaryFlag();
    EXPECT_EQ(0, wddm->forceEvictOnlyIfNecessary);

    debugManager.flags.ForceEvictOnlyIfNecessaryFlag.set(1);
    wddm->setPlatformSupportEvictIfNecessaryFlag();
    EXPECT_EQ(1, wddm->forceEvictOnlyIfNecessary);
}

TEST_F(WddmTests, GivengtSystemInfoSliceInfoHasEnabledSlicesAtHigherIndicesThenExpectTopologyMapCreateAndReturnTrue) {
    {
        auto hwInfo = *defaultHwInfo;
        hwInfo.gtSystemInfo.MaxSlicesSupported = 2;
        hwInfo.gtSystemInfo.SliceCount = 1; // Only one slice enabled
        hwInfo.gtSystemInfo.IsDynamicallyPopulated = true;

        for (auto &sliceInfo : hwInfo.gtSystemInfo.SliceInfo) {
            sliceInfo.Enabled = false;
        }

        hwInfo.gtSystemInfo.SliceInfo[3].Enabled = true;
        hwInfo.gtSystemInfo.SliceInfo[3].DualSubSliceEnabledCount = 1;
        hwInfo.gtSystemInfo.SliceInfo[3].DSSInfo[0].Enabled = true;
        hwInfo.gtSystemInfo.SliceInfo[3].DSSInfo[0].SubSlice[0].Enabled = true;
        hwInfo.gtSystemInfo.SliceInfo[3].DSSInfo[0].SubSlice[0].EuEnabledCount = 4;
        hwInfo.gtSystemInfo.SliceInfo[3].DSSInfo[0].SubSlice[1].Enabled = true;
        hwInfo.gtSystemInfo.SliceInfo[3].DSSInfo[0].SubSlice[1].EuEnabledCount = 4;

        setAdapterInfo(&hwInfo);
    }

    EXPECT_TRUE(wddm->init());
    const auto &topologyMap = wddm->getTopologyMap();
    EXPECT_EQ(topologyMap.size(), 1u);
    {
        auto hwInfo = *defaultHwInfo;
        setAdapterInfo(&hwInfo);
    }
}

TEST_F(WddmTests, givenGmmInitializationFailureWhenInitializingWddmThenFalseIsReturnedAndDependencyUnavailableErrorIsSet) {
    auto gmmHelper = std::move(rootDeviceEnvironment->gmmHelper);
    {
        VariableBackup<decltype(GmmHelper::createGmmContextWrapperFunc)> createGmmContextBackup(&GmmHelper::createGmmContextWrapperFunc, GmmClientContext::create<MockGmmClientContextWithFailingInitialize>);
        EXPECT_FALSE(wddm->init());
    }
    EXPECT_EQ(nullptr, rootDeviceEnvironment->getGmmHelper());
    EXPECT_TRUE(executionEnvironment->isDependencyUnavailableError());
    rootDeviceEnvironment->gmmHelper = std::move(gmmHelper);
}

TEST_F(WddmTests, GivenProperTopologyDataWhenInitializingWddmThenExpectTopologyMapCreateAndReturnTrue) {
    {
        auto hwInfo = *defaultHwInfo;
        hwInfo.gtSystemInfo.MaxSlicesSupported = GT_MAX_SLICE;
        hwInfo.gtSystemInfo.SliceCount = 1; // Only one slice enabled
        hwInfo.gtSystemInfo.IsDynamicallyPopulated = true;

        hwInfo.gtSystemInfo.SliceInfo[0].Enabled = true;
        hwInfo.gtSystemInfo.SliceInfo[0].DualSubSliceEnabledCount = 1;
        hwInfo.gtSystemInfo.SliceInfo[0].DSSInfo[0].Enabled = true;
        hwInfo.gtSystemInfo.SliceInfo[0].DSSInfo[0].SubSlice[0].Enabled = true;
        hwInfo.gtSystemInfo.SliceInfo[0].DSSInfo[0].SubSlice[0].EuEnabledCount = 4;
        hwInfo.gtSystemInfo.SliceInfo[0].DSSInfo[0].SubSlice[1].Enabled = true;
        hwInfo.gtSystemInfo.SliceInfo[0].DSSInfo[0].SubSlice[1].EuEnabledCount = 4;

        setAdapterInfo(&hwInfo);
    }
    EXPECT_TRUE(wddm->init());
    const auto &topologyMap = wddm->getTopologyMap();
    EXPECT_EQ(topologyMap.size(), 1u);
    {
        auto hwInfo = *defaultHwInfo;
        setAdapterInfo(&hwInfo);
    }
}

TEST_F(WddmTests, GivenNoSubsliceEnabledWhenInitializingWddmThenExpectIntializationFailureAndTopologyMapNotCreated) {
    {
        auto hwInfo = *defaultHwInfo;
        hwInfo.gtSystemInfo.MaxSlicesSupported = GT_MAX_SLICE;
        hwInfo.gtSystemInfo.SliceCount = 1; // Only one slice enabled
        hwInfo.gtSystemInfo.IsDynamicallyPopulated = true;

        for (auto slice = 0; slice < GT_MAX_SLICE; slice++) {
            hwInfo.gtSystemInfo.SliceInfo[slice].DualSubSliceEnabledCount = 1;
            hwInfo.gtSystemInfo.SliceInfo[slice].DSSInfo[0].Enabled = true;
            hwInfo.gtSystemInfo.SliceInfo[slice].DSSInfo[0].SubSlice[0].Enabled = false;
            hwInfo.gtSystemInfo.SliceInfo[slice].DSSInfo[0].SubSlice[1].Enabled = false;
            hwInfo.gtSystemInfo.SliceInfo[slice].SubSliceInfo[0].Enabled = false;
        }
        setAdapterInfo(&hwInfo);
    }
    EXPECT_FALSE(wddm->init());
    const auto &topologyMap = wddm->getTopologyMap();
    EXPECT_TRUE(topologyMap.empty());
    {
        auto hwInfo = *defaultHwInfo;
        setAdapterInfo(&hwInfo);
    }
}

TEST_F(WddmTests, GivenProperTopologyDataWhenQueryingTopologyThenExpectTrue) {
    VariableBackup<HardwareInfo> backupHwInfo(defaultHwInfo.get());
    defaultHwInfo.get()->gtSystemInfo.MultiTileArchInfo.TileCount = 1;
    defaultHwInfo.get()->gtSystemInfo.MaxSlicesSupported = GT_MAX_SLICE;
    defaultHwInfo.get()->gtSystemInfo.IsDynamicallyPopulated = true;
    defaultHwInfo.get()->gtSystemInfo.SliceCount = 1; // Only one slice enabled

    for (auto &sliceInfo : defaultHwInfo->gtSystemInfo.SliceInfo) {
        sliceInfo.Enabled = false;
    }

    defaultHwInfo.get()->gtSystemInfo.SliceInfo[0].Enabled = true;
    defaultHwInfo.get()->gtSystemInfo.SliceInfo[0].DualSubSliceEnabledCount = 2;
    defaultHwInfo.get()->gtSystemInfo.SliceInfo[0].DSSInfo[0].Enabled = false; // DSS[0] disabled
    defaultHwInfo.get()->gtSystemInfo.SliceInfo[0].DSSInfo[1].Enabled = true;  // DSS[1] enabled
    defaultHwInfo.get()->gtSystemInfo.SliceInfo[0].DSSInfo[1].SubSlice[0].Enabled = false;
    defaultHwInfo.get()->gtSystemInfo.SliceInfo[0].DSSInfo[1].SubSlice[1].Enabled = true;
    defaultHwInfo.get()->gtSystemInfo.SliceInfo[0].DSSInfo[1].SubSlice[1].EuEnabledCount = 4;
    defaultHwInfo.get()->gtSystemInfo.SliceInfo[0].DSSInfo[2].Enabled = false; // DSS[2] disabled
    defaultHwInfo.get()->gtSystemInfo.SliceInfo[0].DSSInfo[3].Enabled = true;  // DSS[3] enabled
    defaultHwInfo.get()->gtSystemInfo.SliceInfo[0].DSSInfo[3].SubSlice[0].Enabled = true;
    defaultHwInfo.get()->gtSystemInfo.SliceInfo[0].DSSInfo[3].SubSlice[1].Enabled = true;
    defaultHwInfo.get()->gtSystemInfo.SliceInfo[0].DSSInfo[3].SubSlice[1].EuEnabledCount = 4;

    wddm->rootDeviceEnvironment.setHwInfoAndInitHelpers(defaultHwInfo.get());
    EXPECT_TRUE(wddm->buildTopologyMapping());
    const auto &topologyMap = wddm->getTopologyMap();
    EXPECT_EQ(topologyMap.size(), 1u);
    EXPECT_EQ(topologyMap.at(0).sliceIndices.size(), 1u);
    EXPECT_EQ(topologyMap.at(0).sliceIndices[0], 0);
    EXPECT_EQ(topologyMap.at(0).subsliceIndices.size(), 3u);
    EXPECT_EQ(topologyMap.at(0).subsliceIndices[0], 3);
    EXPECT_EQ(topologyMap.at(0).subsliceIndices[1], 6);
    EXPECT_EQ(topologyMap.at(0).subsliceIndices[2], 7);
}

TEST_F(WddmTests, GivenMoreThanOneEnabledSliceWhenQueryingTopologyThenExpectTrueAndNoSubSliceIndicesInTopology) {
    VariableBackup<HardwareInfo> backupHwInfo(defaultHwInfo.get());
    defaultHwInfo.get()->gtSystemInfo.MultiTileArchInfo.TileCount = 1;
    defaultHwInfo.get()->gtSystemInfo.MaxSlicesSupported = GT_MAX_SLICE;
    defaultHwInfo.get()->gtSystemInfo.SliceCount = 2;
    defaultHwInfo.get()->gtSystemInfo.IsDynamicallyPopulated = true;

    for (auto &sliceInfo : defaultHwInfo->gtSystemInfo.SliceInfo) {
        sliceInfo.Enabled = false;
    }

    uint32_t index = 1;
    for (uint32_t enabledSliceCount = 0; enabledSliceCount < defaultHwInfo.get()->gtSystemInfo.SliceCount; enabledSliceCount++) {
        defaultHwInfo.get()->gtSystemInfo.SliceInfo[index].Enabled = true;
        defaultHwInfo.get()->gtSystemInfo.SliceInfo[index].DualSubSliceEnabledCount = 1;
        defaultHwInfo.get()->gtSystemInfo.SliceInfo[index].DSSInfo[0].Enabled = true;
        defaultHwInfo.get()->gtSystemInfo.SliceInfo[index].DSSInfo[0].SubSlice[0].Enabled = true;
        defaultHwInfo.get()->gtSystemInfo.SliceInfo[index].DSSInfo[0].SubSlice[0].EuEnabledCount = 4;
        defaultHwInfo.get()->gtSystemInfo.SliceInfo[index].DSSInfo[0].SubSlice[1].Enabled = true;
        defaultHwInfo.get()->gtSystemInfo.SliceInfo[index].DSSInfo[0].SubSlice[1].EuEnabledCount = 4;
        index++;
    }

    wddm->rootDeviceEnvironment.setHwInfoAndInitHelpers(defaultHwInfo.get());
    EXPECT_TRUE(wddm->buildTopologyMapping());
    const auto &topologyMap = wddm->getTopologyMap();
    EXPECT_EQ(topologyMap.size(), 1u);
    EXPECT_EQ(topologyMap.at(0).sliceIndices.size(), 2u);
    EXPECT_EQ(topologyMap.at(0).sliceIndices[0], 1);
    EXPECT_EQ(topologyMap.at(0).sliceIndices[1], 2);
    EXPECT_TRUE(topologyMap.at(0).subsliceIndices.empty());
}

TEST_F(WddmTests, GivenNoSubsliceEnabledWhenQueryingTopologyThenExpectFalse) {
    VariableBackup<HardwareInfo> backupHwInfo(defaultHwInfo.get());
    defaultHwInfo.get()->gtSystemInfo.MultiTileArchInfo.TileCount = 1;
    defaultHwInfo.get()->gtSystemInfo.MaxSlicesSupported = GT_MAX_SLICE;
    defaultHwInfo.get()->gtSystemInfo.SliceCount = 1;
    defaultHwInfo.get()->gtSystemInfo.IsDynamicallyPopulated = true;

    for (auto slice = 0; slice < GT_MAX_SLICE; slice++) {
        defaultHwInfo.get()->gtSystemInfo.SliceInfo[slice].DualSubSliceEnabledCount = 1;
        // Lets say, DSS 0 is disabled and dss 1 is enabled, thus overall DSS enable count is 1
        defaultHwInfo.get()->gtSystemInfo.SliceInfo[slice].DSSInfo[0].Enabled = false;
        defaultHwInfo.get()->gtSystemInfo.SliceInfo[slice].DSSInfo[1].Enabled = true;
        defaultHwInfo.get()->gtSystemInfo.SliceInfo[slice].DSSInfo[0].SubSlice[0].Enabled = false;
        defaultHwInfo.get()->gtSystemInfo.SliceInfo[slice].DSSInfo[0].SubSlice[1].Enabled = false;
        defaultHwInfo.get()->gtSystemInfo.SliceInfo[slice].SubSliceInfo[0].Enabled = false;
    }
    wddm->rootDeviceEnvironment.setHwInfoAndInitHelpers(defaultHwInfo.get());
    EXPECT_FALSE(wddm->buildTopologyMapping());
}

TEST_F(WddmTests, GivenNoEuThreadsEnabledWhenQueryingTopologyThenExpectFalse) {
    VariableBackup<HardwareInfo> backupHwInfo(defaultHwInfo.get());
    defaultHwInfo.get()->gtSystemInfo.MultiTileArchInfo.TileCount = 1;
    defaultHwInfo.get()->gtSystemInfo.MaxSlicesSupported = GT_MAX_SLICE;
    defaultHwInfo.get()->gtSystemInfo.SliceCount = 1;
    defaultHwInfo.get()->gtSystemInfo.IsDynamicallyPopulated = true;

    for (auto slice = 0; slice < GT_MAX_SLICE; slice++) {
        defaultHwInfo.get()->gtSystemInfo.SliceInfo[slice].DualSubSliceEnabledCount = 1;
        defaultHwInfo.get()->gtSystemInfo.SliceInfo[slice].DSSInfo[0].Enabled = true;
        defaultHwInfo.get()->gtSystemInfo.SliceInfo[slice].DSSInfo[0].SubSlice[0].Enabled = true;
        defaultHwInfo.get()->gtSystemInfo.SliceInfo[slice].DSSInfo[0].SubSlice[0].EuEnabledCount = 0;
        defaultHwInfo.get()->gtSystemInfo.SliceInfo[slice].DSSInfo[0].SubSlice[1].Enabled = false;
        defaultHwInfo.get()->gtSystemInfo.SliceInfo[slice].SubSliceInfo[0].Enabled = false;
    }
    wddm->rootDeviceEnvironment.setHwInfoAndInitHelpers(defaultHwInfo.get());
    EXPECT_FALSE(wddm->buildTopologyMapping());
}

TEST_F(WddmTests, GivenNoSliceEnabledWhenQueryingTopologyThenExpectFalse) {
    VariableBackup<HardwareInfo> backupHwInfo(defaultHwInfo.get());
    defaultHwInfo.get()->gtSystemInfo.MultiTileArchInfo.TileCount = 1;
    for (auto &sliceInfo : defaultHwInfo->gtSystemInfo.SliceInfo) {
        sliceInfo.Enabled = false;
    }
    wddm->rootDeviceEnvironment.setHwInfoAndInitHelpers(defaultHwInfo.get());
    EXPECT_FALSE(wddm->buildTopologyMapping());
}

TEST_F(WddmTests, GivenOnlySubsliceEnabledWhenQueryingTopologyThenExpectTrue) {
    HardwareInfo hwInfo = *defaultHwInfo.get();
    hwInfo.gtSystemInfo.MultiTileArchInfo.TileCount = 1;
    hwInfo.gtSystemInfo.MaxSlicesSupported = GT_MAX_SLICE;
    hwInfo.gtSystemInfo.IsDynamicallyPopulated = true;
    hwInfo.gtSystemInfo.SliceCount = 1; // Only one slice enabled

    for (auto &sliceInfo : hwInfo.gtSystemInfo.SliceInfo) {
        sliceInfo.Enabled = false;
    }

    hwInfo.gtSystemInfo.SliceInfo[0].Enabled = true;
    hwInfo.gtSystemInfo.SliceInfo[0].DualSubSliceEnabledCount = 0;
    hwInfo.gtSystemInfo.SliceInfo[0].SubSliceEnabledCount = 2;
    hwInfo.gtSystemInfo.SliceInfo[0].SubSliceInfo[0].Enabled = false; // SS[0] disabled
    hwInfo.gtSystemInfo.SliceInfo[0].SubSliceInfo[1].Enabled = true;  // SS[1] enabled
    hwInfo.gtSystemInfo.SliceInfo[0].SubSliceInfo[1].EuEnabledCount = 4;
    hwInfo.gtSystemInfo.SliceInfo[0].SubSliceInfo[2].Enabled = false; // SS[2] disabled
    hwInfo.gtSystemInfo.SliceInfo[0].SubSliceInfo[3].Enabled = true;  // SS[3] enabled
    hwInfo.gtSystemInfo.SliceInfo[0].SubSliceInfo[3].EuEnabledCount = 4;

    wddm->rootDeviceEnvironment.setHwInfoAndInitHelpers(&hwInfo);
    EXPECT_TRUE(wddm->buildTopologyMapping());
    const auto &topologyMap = wddm->getTopologyMap();
    EXPECT_EQ(topologyMap.size(), 1u);
    EXPECT_EQ(topologyMap.at(0).sliceIndices.size(), 1u);
    EXPECT_EQ(topologyMap.at(0).sliceIndices[0], 0);
    EXPECT_EQ(topologyMap.at(0).subsliceIndices.size(), 2u);
    EXPECT_EQ(topologyMap.at(0).subsliceIndices[0], 1);
    EXPECT_EQ(topologyMap.at(0).subsliceIndices[1], 3);
}

TEST_F(WddmTests, GivenBothSublicesAndDualSubslicesEnabledWhenQueryingTopologyThenOnlyDSSInfoCounted) {
    HardwareInfo hwInfo = *defaultHwInfo.get();
    hwInfo.gtSystemInfo.MultiTileArchInfo.TileCount = 1;
    hwInfo.gtSystemInfo.MaxSlicesSupported = GT_MAX_SLICE;
    hwInfo.gtSystemInfo.IsDynamicallyPopulated = true;
    hwInfo.gtSystemInfo.SliceCount = 1; // Only one slice enabled

    for (auto &sliceInfo : hwInfo.gtSystemInfo.SliceInfo) {
        sliceInfo.Enabled = false;
    }

    hwInfo.gtSystemInfo.SliceInfo[0].Enabled = true;
    hwInfo.gtSystemInfo.SliceInfo[0].DualSubSliceEnabledCount = 2;
    hwInfo.gtSystemInfo.SliceInfo[0].DSSInfo[0].Enabled = false; // DSS[0] disabled
    hwInfo.gtSystemInfo.SliceInfo[0].DSSInfo[1].Enabled = true;  // DSS[1] enabled
    hwInfo.gtSystemInfo.SliceInfo[0].DSSInfo[1].SubSlice[0].Enabled = false;
    hwInfo.gtSystemInfo.SliceInfo[0].DSSInfo[1].SubSlice[1].Enabled = true;
    hwInfo.gtSystemInfo.SliceInfo[0].DSSInfo[1].SubSlice[1].EuEnabledCount = 4;
    hwInfo.gtSystemInfo.SliceInfo[0].DSSInfo[2].Enabled = false; // DSS[2] disabled
    hwInfo.gtSystemInfo.SliceInfo[0].DSSInfo[3].Enabled = true;  // DSS[3] enabled
    hwInfo.gtSystemInfo.SliceInfo[0].DSSInfo[3].SubSlice[0].Enabled = true;
    hwInfo.gtSystemInfo.SliceInfo[0].DSSInfo[3].SubSlice[1].Enabled = true;
    hwInfo.gtSystemInfo.SliceInfo[0].DSSInfo[3].SubSlice[1].EuEnabledCount = 4;

    hwInfo.gtSystemInfo.SliceInfo[0].DualSubSliceEnabledCount = 2;
    hwInfo.gtSystemInfo.SliceInfo[0].SubSliceEnabledCount = 2;
    hwInfo.gtSystemInfo.SliceInfo[0].SubSliceInfo[0].Enabled = false; // SS[0] disabled
    hwInfo.gtSystemInfo.SliceInfo[0].SubSliceInfo[1].Enabled = true;  // SS[1] enabled
    hwInfo.gtSystemInfo.SliceInfo[0].SubSliceInfo[1].EuEnabledCount = 4;
    hwInfo.gtSystemInfo.SliceInfo[0].SubSliceInfo[2].Enabled = true; // SS[2] enabled
    hwInfo.gtSystemInfo.SliceInfo[0].SubSliceInfo[3].Enabled = true; // SS[3] enabled
    hwInfo.gtSystemInfo.SliceInfo[0].SubSliceInfo[3].EuEnabledCount = 4;

    wddm->rootDeviceEnvironment.setHwInfoAndInitHelpers(&hwInfo);
    EXPECT_TRUE(wddm->buildTopologyMapping());
    const auto &topologyMap = wddm->getTopologyMap();
    EXPECT_EQ(topologyMap.size(), 1u);
    EXPECT_EQ(topologyMap.at(0).sliceIndices.size(), 1u);
    EXPECT_EQ(topologyMap.at(0).sliceIndices[0], 0);
    EXPECT_EQ(topologyMap.at(0).subsliceIndices.size(), 3u);
    EXPECT_EQ(topologyMap.at(0).subsliceIndices[0], 3);
    EXPECT_EQ(topologyMap.at(0).subsliceIndices[1], 6);
    EXPECT_EQ(topologyMap.at(0).subsliceIndices[2], 7);
}

TEST_F(WddmTests, GivenPlatformSupportsEvictIfNecessaryWhenAdjustingEvictNeededTrueThenExpectTrue) {
    wddm->platformSupportsEvictIfNecessary = true;
    bool value = wddm->adjustEvictNeededParameter(true);
    EXPECT_TRUE(value);
}

TEST_F(WddmTests, GivenWddmWhenAdditionalAdapterInfoOptionIsSetThenCorrectValueIsReturned) {
    wddm->additionalAdapterInfoOptions = 13u;
    EXPECT_EQ(13u, wddm->getAdditionalAdapterInfoOptions());
}

TEST_F(WddmTests, GivenPlatformNotSupportEvictIfNecessaryWhenAdjustingEvictNeededTrueThenExpectTrue) {
    wddm->platformSupportsEvictIfNecessary = false;
    bool value = wddm->adjustEvictNeededParameter(true);
    EXPECT_TRUE(value);
}

TEST_F(WddmTests, GivenPlatformSupportsEvictIfNecessaryWhenAdjustingEvictNeededFalseThenExpectFalse) {
    wddm->platformSupportsEvictIfNecessary = true;
    bool value = wddm->adjustEvictNeededParameter(false);
    EXPECT_FALSE(value);
}

TEST_F(WddmTests, GivenForceEvictOnlyIfNecessarySetToNotUseTheEvictFlagWhenAdjustingEvictNeededAlwaysIsFalseThenExpectTrue) {
    wddm->platformSupportsEvictIfNecessary = true;
    wddm->forceEvictOnlyIfNecessary = 0;
    bool value = wddm->adjustEvictNeededParameter(false);
    EXPECT_TRUE(value);
}

TEST_F(WddmTests, GivenForceEvictOnlyIfNecessarySetToUseEvictFlagWhenAdjustingEvictNeededAlwaysIsTrueThenExpectFalse) {
    wddm->forceEvictOnlyIfNecessary = 1;
    bool value = wddm->adjustEvictNeededParameter(true);
    EXPECT_FALSE(value);
}

TEST_F(WddmTests, GivenPlatformNotSupportEvictIfNecessaryWhenAdjustingEvictNeededFalseThenExpectTrue) {
    wddm->platformSupportsEvictIfNecessary = false;
    bool value = wddm->adjustEvictNeededParameter(false);
    EXPECT_TRUE(value);
}

TEST_F(WddmTests, whenCallingEvictWithNoAllocationsThenDontCallGdi) {
    uint64_t sizeToTrim = 0;
    wddm->callBaseEvict = true;
    EXPECT_TRUE(wddm->evict(nullptr, 0, sizeToTrim, false));
    bool value = wddm->adjustEvictNeededParameter(false);
    EXPECT_TRUE(value);
}

TEST_F(WddmTests, GivenWddmWhenMapGpuVaCalledThenGmmClientCallsMapGpuVa) {
    wddm->callBaseDestroyAllocations = false;
    wddm->pagingQueue = PAGINGQUEUE_HANDLE;
    auto memoryManager = std::make_unique<MockWddmMemoryManager>(*executionEnvironment);
    auto allocation = static_cast<WddmAllocation *>(memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{0, MemoryConstants::pageSize}));
    wddm->mapGpuVirtualAddress(allocation);
    EXPECT_GT(reinterpret_cast<MockGmmClientContextBase *>(allocation->getDefaultGmm()->getGmmHelper()->getClientContext())->mapGpuVirtualAddressCalled, 0u);
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmTests, GivenWddmWhenMapGpuVaCalledWithNonNullFlagsThenFlagsAreAppliedToProtectionType) {
    init();
    wddm->callBaseDestroyAllocations = false;
    wddm->pagingQueue = PAGINGQUEUE_HANDLE;
    auto memoryManager = std::make_unique<MockWddmMemoryManager>(*executionEnvironment);
    auto allocation = static_cast<WddmAllocation *>(memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{0, MemoryConstants::pageSize}));

    MemoryFlags flags{};
    flags.readWrite = true;
    flags.noAccess = false;
    wddm->memoryFlagsToPass = &flags;

    auto prevCallCount = reinterpret_cast<MockGmmClientContextBase *>(allocation->getDefaultGmm()->getGmmHelper()->getClientContext())->mapGpuVirtualAddressCalled;
    wddm->mapGpuVirtualAddress(allocation);
    EXPECT_GT(reinterpret_cast<MockGmmClientContextBase *>(allocation->getDefaultGmm()->getGmmHelper()->getClientContext())->mapGpuVirtualAddressCalled, prevCallCount);

    wddm->memoryFlagsToPass = nullptr;
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmTests, givenCheckDeviceStateSetToTrueAndForceExecutionStateWhenSubmitThenProperValueIsReturned) {
    DebugManagerStateRestore restorer{};
    debugManager.flags.EnableDebugBreak.set(false);

    wddm->checkDeviceState = true;
    uint64_t pagingFenceValue = 0u;
    VariableBackup<volatile uint64_t *> pagingFenceBackup(&wddm->pagingFenceAddress, &pagingFenceValue);
    auto executionState = D3DKMT_DEVICEEXECUTION_ERROR_OUTOFMEMORY;
    setMockDeviceExecutionStateFcn(executionState);
    StreamCapture capture;
    capture.captureStderr();
    WddmSubmitArguments submitArguments{};
    EXPECT_FALSE(wddm->submit(0, 0, nullptr, submitArguments));
    std::string output = capture.getCapturedStderr();
    EXPECT_EQ(std::string("Device execution error, out of memory " + std::to_string(executionState) + "\n"), output);

    setMockDeviceExecutionStateFcn(D3DKMT_DEVICEEXECUTION_ACTIVE);
    capture.captureStderr();

    COMMAND_BUFFER_HEADER commandBufferHeader{};
    MonitoredFence monitoredFence{};
    submitArguments.monitorFence = &monitoredFence;
    EXPECT_TRUE(wddm->submit(0, 0, &commandBufferHeader, submitArguments));
    output = capture.getCapturedStderr();
    EXPECT_EQ(std::string(""), output);
}

TEST_F(WddmTests, givenCheckDeviceStateSetToTrueWhenCallGetDeviceStateAndForceExecutionStateThenProperMessageIsVisible) {
    DebugManagerStateRestore restorer{};
    debugManager.flags.EnableDebugBreak.set(false);

    wddm->checkDeviceState = true;
    auto executionState = D3DKMT_DEVICEEXECUTION_ERROR_OUTOFMEMORY;
    setMockDeviceExecutionStateFcn(executionState);

    StreamCapture capture;
    capture.captureStderr();
    EXPECT_FALSE(wddm->getDeviceState());
    std::string output = capture.getCapturedStderr();
    EXPECT_EQ(std::string("Device execution error, out of memory " + std::to_string(executionState) + "\n"), output);

    setMockDeviceExecutionStateFcn(D3DKMT_DEVICEEXECUTION_ACTIVE);

    capture.captureStderr();
    EXPECT_TRUE(wddm->getDeviceState());
    output = capture.getCapturedStderr();
    EXPECT_EQ(std::string(""), output);
}

TEST_F(WddmTests, givenCheckDeviceStateSetToTrueWhenCallGetDeviceStateReturnsFailThenNoMessageIsVisible) {
    DebugManagerStateRestore restorer{};
    debugManager.flags.EnableDebugBreak.set(false);

    wddm->checkDeviceState = true;
    auto executionState = D3DKMT_DEVICEEXECUTION_ERROR_OUTOFMEMORY;
    setMockDeviceExecutionStateFcn(executionState);
    setMockGetDeviceStateReturnValueFcn(STATUS_SUCCESS + 1, true);

    StreamCapture capture;
    capture.captureStderr();
    EXPECT_FALSE(wddm->getDeviceState());
    std::string output = capture.getCapturedStderr();
    EXPECT_EQ(std::string(""), output);

    setMockDeviceExecutionStateFcn(D3DKMT_DEVICEEXECUTION_ACTIVE);
    setMockGetDeviceStateReturnValueFcn(STATUS_SUCCESS, true);

    capture.captureStderr();
    EXPECT_TRUE(wddm->getDeviceState());
    output = capture.getCapturedStderr();
    EXPECT_EQ(std::string(""), output);
}

TEST_F(WddmTests, givenCheckDeviceStateSetToFalseWhenCallGetDeviceStateAndForceExecutionStateThenNoMessageIsVisible) {
    DebugManagerStateRestore restorer{};
    debugManager.flags.EnableDebugBreak.set(false);

    wddm->checkDeviceState = false;
    auto executionState = D3DKMT_DEVICEEXECUTION_ERROR_OUTOFMEMORY;
    setMockDeviceExecutionStateFcn(executionState);

    StreamCapture capture;
    capture.captureStderr();
    EXPECT_TRUE(wddm->getDeviceState());
    std::string output = capture.getCapturedStderr();
    EXPECT_EQ(std::string(""), output);

    setMockDeviceExecutionStateFcn(D3DKMT_DEVICEEXECUTION_ACTIVE);

    capture.captureStderr();
    EXPECT_TRUE(wddm->getDeviceState());
    output = capture.getCapturedStderr();
    EXPECT_EQ(std::string(""), output);
}

TEST_F(WddmTests, givenDebugFlagSetWhenFailedOnSubmissionThenCheckDeviceState) {
    DebugManagerStateRestore restorer;

    constexpr uint32_t submitId = 0;
    constexpr uint32_t deviceStateId = 1;

    std::vector<uint32_t> operations;

    class MyMockWddm : public WddmMock {
      public:
        MyMockWddm(RootDeviceEnvironment &rootDeviceEnvironment, std::vector<uint32_t> &operations, uint32_t deviceStateId)
            : WddmMock(rootDeviceEnvironment), operations(operations), deviceStateId(deviceStateId) {
        }

        bool getDeviceState() override {
            operations.push_back(deviceStateId);

            return true;
        }

        std::vector<uint32_t> &operations;
        const uint32_t deviceStateId;
    };

    class MyWddmMockInterface20 : public WddmMockInterface20 {
      public:
        MyWddmMockInterface20(Wddm &wddm, std::vector<uint32_t> &operations, uint32_t submitId) : WddmMockInterface20(wddm), operations(operations), submitId(submitId) {
        }

        bool submit(uint64_t commandBuffer, size_t size, void *commandHeader, WddmSubmitArguments &submitArguments) override {
            operations.push_back(submitId);

            return submitRetVal;
        }

        std::vector<uint32_t> &operations;
        const uint32_t submitId;
        bool submitRetVal = true;
    };

    MyMockWddm myMockWddm(*rootDeviceEnvironment, operations, deviceStateId);
    auto wddmMockInterface = new MyWddmMockInterface20(myMockWddm, operations, submitId);

    myMockWddm.init();

    myMockWddm.wddmInterface.reset(wddmMockInterface);

    COMMAND_BUFFER_HEADER commandBufferHeader{};
    MonitoredFence monitoredFence{};
    WddmSubmitArguments submitArguments{};
    submitArguments.monitorFence = &monitoredFence;

    EXPECT_TRUE(myMockWddm.submit(0, 0, &commandBufferHeader, submitArguments));

    ASSERT_EQ(2u, operations.size());
    EXPECT_EQ(deviceStateId, operations[0]);
    EXPECT_EQ(submitId, operations[1]);

    wddmMockInterface->submitRetVal = false;

    EXPECT_FALSE(myMockWddm.submit(0, 0, &commandBufferHeader, submitArguments));

    ASSERT_EQ(4u, operations.size());
    EXPECT_EQ(deviceStateId, operations[2]);
    EXPECT_EQ(submitId, operations[3]);

    debugManager.flags.EnableDeviceStateVerificationAfterFailedSubmission.set(1);

    EXPECT_FALSE(myMockWddm.submit(0, 0, &commandBufferHeader, submitArguments));

    ASSERT_EQ(7u, operations.size());
    EXPECT_EQ(deviceStateId, operations[4]);
    EXPECT_EQ(submitId, operations[5]);
    EXPECT_EQ(deviceStateId, operations[6]);

    wddmMockInterface->submitRetVal = true;

    EXPECT_TRUE(myMockWddm.submit(0, 0, &commandBufferHeader, submitArguments));

    ASSERT_EQ(9u, operations.size());
    EXPECT_EQ(deviceStateId, operations[7]);
    EXPECT_EQ(submitId, operations[8]);
}

TEST_F(WddmTests, givenCheckDeviceStateSetToTrueWhenCallGetDeviceStateReturnsPageFaultThenProperMessageIsVisible) {
    DebugManagerStateRestore restorer{};
    debugManager.flags.EnableDebugBreak.set(false);

    wddm->checkDeviceState = true;
    setMockDeviceExecutionStateFcn(D3DKMT_DEVICEEXECUTION_ERROR_DMAPAGEFAULT);

    StreamCapture capture;
    capture.captureStderr();
    EXPECT_FALSE(wddm->getDeviceState());
    std::string output = capture.getCapturedStderr();
    std::string expected = "Device execution error, page fault\nfaulted gpuva 0xabc000, pipeline stage 0, bind table entry 2, flags 0x1, error code(is device) 1, error code 10\n";
    EXPECT_EQ(expected, output);

    setMockDeviceExecutionStateFcn(D3DKMT_DEVICEEXECUTION_ACTIVE);

    capture.captureStderr();
    EXPECT_TRUE(wddm->getDeviceState());
    output = capture.getCapturedStderr();
    EXPECT_EQ(std::string(""), output);
}

TEST_F(WddmTests, givenCheckDeviceStateSetToTrueWhenCallGetDeviceStateReturnsFailureThenBasicMessageDisplayed) {
    DebugManagerStateRestore restorer{};
    debugManager.flags.EnableDebugBreak.set(false);

    wddm->checkDeviceState = true;
    setMockDeviceExecutionStateFcn(D3DKMT_DEVICEEXECUTION_ERROR_DMAPAGEFAULT);
    setMockGetDeviceStateReturnValueFcn(STATUS_SUCCESS + 1, false);

    StreamCapture capture;
    capture.captureStderr();
    EXPECT_FALSE(wddm->getDeviceState());
    std::string output = capture.getCapturedStderr();
    std::string expected = "Device execution error, page fault\n";
    EXPECT_EQ(expected, output);

    setMockDeviceExecutionStateFcn(D3DKMT_DEVICEEXECUTION_ACTIVE);
    setMockGetDeviceStateReturnValueFcn(STATUS_SUCCESS, false);

    capture.captureStderr();
    EXPECT_TRUE(wddm->getDeviceState());
    output = capture.getCapturedStderr();
    EXPECT_EQ(std::string(""), output);
}

TEST_F(WddmTests, givenCheckDeviceStateSetToTrueWhenCallGetDeviceStateReturnsOtherNonActiveStateThenGenericMessageDisplayed) {
    DebugManagerStateRestore restorer{};
    debugManager.flags.EnableDebugBreak.set(false);

    wddm->checkDeviceState = true;
    auto executionState = D3DKMT_DEVICEEXECUTION_RESET;
    setMockDeviceExecutionStateFcn(executionState);

    StreamCapture capture;
    capture.captureStderr();
    EXPECT_FALSE(wddm->getDeviceState());
    std::string output = capture.getCapturedStderr();
    std::string expected = std::string("Device execution error " + std::to_string(executionState) + "\n");
    EXPECT_EQ(expected, output);

    setMockDeviceExecutionStateFcn(D3DKMT_DEVICEEXECUTION_ACTIVE);

    capture.captureStderr();
    EXPECT_TRUE(wddm->getDeviceState());
    output = capture.getCapturedStderr();
    EXPECT_EQ(std::string(""), output);
}

TEST_F(WddmTests, givenGetDeviceExecutionStatusWhenGdiCallFailsThenReturnFalse) {
    setMockGetDeviceStateReturnValueFcn(STATUS_SUCCESS + 1, true);
    setMockDeviceExecutionStateFcn(D3DKMT_DEVICEEXECUTION_ACTIVE);

    auto status = wddm->getDeviceExecutionState(D3DKMT_DEVICESTATE_EXECUTION, nullptr);
    EXPECT_FALSE(status);

    setMockGetDeviceStateReturnValueFcn(STATUS_SUCCESS, true);

    status = wddm->getDeviceExecutionState(D3DKMT_DEVICESTATE_EXECUTION, nullptr);
    EXPECT_TRUE(status);
}

TEST_F(WddmTests, givenGetDeviceExecutionStatusWhenUnsupportedStatusProvidedThenReturnsFalse) {
    auto status = wddm->getDeviceExecutionState(D3DKMT_DEVICESTATE_PRESENT, nullptr);
    EXPECT_FALSE(status);
}

TEST_F(WddmTests, givenGetDeviceExecutionStatusWhenGettingPageFaultStatusReturnsFailThenReturnFalse) {
    setMockGetDeviceStateReturnValueFcn(STATUS_SUCCESS + 1, false);
    auto status = wddm->getDeviceExecutionState(D3DKMT_DEVICESTATE_PAGE_FAULT, nullptr);
    EXPECT_FALSE(status);

    setMockGetDeviceStateReturnValueFcn(STATUS_SUCCESS, false);
    status = wddm->getDeviceExecutionState(D3DKMT_DEVICESTATE_PAGE_FAULT, nullptr);
    EXPECT_TRUE(status);
}

TEST(WddmConstructorTest, givenEnableDeviceStateVerificationSetTrueWhenCreateWddmThenCheckDeviceStateIsTrue) {
    DebugManagerStateRestore restorer{};
    debugManager.flags.EnableDeviceStateVerification.set(1);
    auto executionEnvironment = std::make_unique<MockExecutionEnvironment>();
    auto rootDeviceEnvironment = executionEnvironment->rootDeviceEnvironments[0].get();
    auto mockWddm = std::make_unique<WddmMock>(*rootDeviceEnvironment);
    EXPECT_TRUE(mockWddm->checkDeviceState);
}

TEST(WddmConstructorTest, givenEnableDeviceStateVerificationSetFalseWhenCreateWddmThenCheckDeviceStateIsFalse) {
    DebugManagerStateRestore restorer{};
    debugManager.flags.EnableDeviceStateVerification.set(0);
    auto executionEnvironment = std::make_unique<MockExecutionEnvironment>();
    auto rootDeviceEnvironment = executionEnvironment->rootDeviceEnvironments[0].get();
    auto mockWddm = std::make_unique<WddmMock>(*rootDeviceEnvironment);
    EXPECT_FALSE(mockWddm->checkDeviceState);
}

uint64_t waitForSynchronizationObjectFromCpuCounter = 0u;
HANDLE waitForSynchronizationObjectFromCpuAsyncEvent = nullptr;
uint64_t waitForSynchronizationObjectFromCpuFenceValue = 0u;
NTSTATUS waitForSynchronizationObjectFromCpuReturnValue = STATUS_SUCCESS;

NTSTATUS __stdcall waitForSynchronizationObjectFromCpuNoOpMock(const D3DKMT_WAITFORSYNCHRONIZATIONOBJECTFROMCPU *waitStruct) {
    waitForSynchronizationObjectFromCpuCounter++;
    waitForSynchronizationObjectFromCpuAsyncEvent = waitStruct->hAsyncEvent;
    waitForSynchronizationObjectFromCpuFenceValue = *waitStruct->FenceValueArray;
    return waitForSynchronizationObjectFromCpuReturnValue;
}

struct RegisteredFenceWait {
    UINT objectCount = 0;
    UINT waitAny = 0;
    D3DKMT_HANDLE secondHandle = 0;
    uint64_t secondFenceValue = 0;
    volatile uint64_t *fenceAddressToHangOnRegistration = nullptr;
};
RegisteredFenceWait registeredFenceWait;

NTSTATUS __stdcall registerFenceWaitAndHangMock(const D3DKMT_WAITFORSYNCHRONIZATIONOBJECTFROMCPU *waitStruct) {
    registeredFenceWait.objectCount = waitStruct->ObjectCount;
    registeredFenceWait.waitAny = waitStruct->Flags.WaitAny;
    if (waitStruct->ObjectCount > 1) {
        registeredFenceWait.secondHandle = waitStruct->ObjectHandleArray[1];
        registeredFenceWait.secondFenceValue = waitStruct->FenceValueArray[1];
    }
    if (registeredFenceWait.fenceAddressToHangOnRegistration != nullptr) {
        *registeredFenceWait.fenceAddressToHangOnRegistration = Wddm::gpuHangIndication;
    }
    return STATUS_SUCCESS;
}

class WddmSkipResourceCleanupMock : public WddmMock {
  public:
    using NEO::DriverModel::skipResourceCleanupVar;
};

struct WddmSkipResourceCleanupFixtureWithMockGdiDll : public GdiDllFixture, public MockExecutionEnvironmentGmmFixture {
    void setUp() {
        MockExecutionEnvironmentGmmFixture::setUp();
        GdiDllFixture::setUp();
        rootDeviceEnvironment = executionEnvironment->rootDeviceEnvironments[0].get();
        wddm = static_cast<WddmSkipResourceCleanupMock *>(Wddm::createWddm(nullptr, *rootDeviceEnvironment));
        wddmMockInterface = new WddmMockInterface20(*wddm);
        wddm->wddmInterface.reset(wddmMockInterface);
        rootDeviceEnvironment->osInterface = std::make_unique<OSInterface>();
        rootDeviceEnvironment->osInterface->setDriverModel(std::unique_ptr<DriverModel>(wddm));
        rootDeviceEnvironment->memoryOperationsInterface = std::make_unique<WddmMemoryOperationsHandler>(wddm);
        osInterface = rootDeviceEnvironment->osInterface.get();
    }

    void init() {
        auto preemptionMode = PreemptionHelper::getDefaultPreemptionMode(*defaultHwInfo);
        wddmMockInterface = static_cast<WddmMockInterface20 *>(wddm->wddmInterface.release());
        wddm->init();
        wddm->wddmInterface.reset(wddmMockInterface);
        auto &gfxCoreHelper = rootDeviceEnvironment->getHelper<GfxCoreHelper>();
        auto engine = gfxCoreHelper.getGpgpuEngineInstances(*rootDeviceEnvironment)[0];
        osContext = std::make_unique<OsContextWin>(*osInterface->getDriverModel()->as<Wddm>(), 0, 0u, EngineDescriptorHelper::getDefaultDescriptor(engine, preemptionMode));
        osContext->ensureContextInitialized();
    }

    void tearDown() {
        osContext.reset(nullptr);
        GdiDllFixture::tearDown();
        MockExecutionEnvironmentGmmFixture::tearDown();
    }

    WddmSkipResourceCleanupMock *wddm = nullptr;
    OSInterface *osInterface;
    std::unique_ptr<OsContextWin> osContext;
    WddmMockInterface20 *wddmMockInterface = nullptr;
    RootDeviceEnvironment *rootDeviceEnvironment = nullptr;
};

using WddmSkipResourceCleanupFixtureTests = Test<WddmSkipResourceCleanupFixtureWithMockGdiDll>;

TEST_F(WddmSkipResourceCleanupFixtureTests, givenWaitForSynchronizationObjectFromCpuWhenSkipResourceCleanupIsTrueThenSuccessIsReturnedAndGdiFunctionIsNotCalled) {
    VariableBackup<uint64_t> varBackup(&waitForSynchronizationObjectFromCpuCounter);
    init();
    executionEnvironment->initializeMemoryManager();
    wddm->skipResourceCleanupVar = true;
    EXPECT_TRUE(wddm->skipResourceCleanup());
    wddm->getGdi()->waitForSynchronizationObjectFromCpu = &waitForSynchronizationObjectFromCpuNoOpMock;
    MonitoredFence monitoredFence = {};
    EXPECT_TRUE(wddm->waitFromCpu(0, monitoredFence, true));
    EXPECT_EQ(0u, waitForSynchronizationObjectFromCpuCounter);
}

TEST_F(WddmSkipResourceCleanupFixtureTests, givenWaitForSynchronizationObjectFromCpuWhenSkipResourceCleanupIsFalseThenSuccessIsReturnedAndGdiFunctionIsCalled) {
    VariableBackup<uint64_t> varBackup(&waitForSynchronizationObjectFromCpuCounter);
    VariableBackup<HANDLE> asyncEventBackup(&waitForSynchronizationObjectFromCpuAsyncEvent);
    VariableBackup<uint64_t> fenceValueBackup(&waitForSynchronizationObjectFromCpuFenceValue);
    init();
    executionEnvironment->initializeMemoryManager();
    wddm->skipResourceCleanupVar = false;
    EXPECT_FALSE(wddm->skipResourceCleanup());
    wddm->getGdi()->waitForSynchronizationObjectFromCpu = &waitForSynchronizationObjectFromCpuNoOpMock;
    uint64_t fenceValue = 0u;
    D3DKMT_HANDLE fenceHandle = 1u;
    MonitoredFence monitoredFence = {};
    monitoredFence.lastSubmittedFence = 1u;
    monitoredFence.cpuAddress = &fenceValue;
    monitoredFence.fenceHandle = fenceHandle;
    EXPECT_TRUE(wddm->waitFromCpu(1u, monitoredFence, true));
    EXPECT_EQ(1u, waitForSynchronizationObjectFromCpuCounter);
}

TEST_F(WddmSkipResourceCleanupFixtureTests, givenWaitForSynchronizationObjectFromCpuWhenSkipResourceCleanupIsFalseAndFenceWasNotUpdatedThenSuccessIsReturnedAndGdiFunctionIsNotCalled) {
    VariableBackup<uint64_t> varBackup(&waitForSynchronizationObjectFromCpuCounter);
    init();
    executionEnvironment->initializeMemoryManager();
    wddm->skipResourceCleanupVar = false;
    EXPECT_FALSE(wddm->skipResourceCleanup());
    wddm->getGdi()->waitForSynchronizationObjectFromCpu = &waitForSynchronizationObjectFromCpuNoOpMock;
    uint64_t fenceValue = 1u;
    MonitoredFence monitoredFence = {};
    monitoredFence.lastSubmittedFence = 0u;
    monitoredFence.cpuAddress = &fenceValue;
    EXPECT_TRUE(wddm->waitFromCpu(1u, monitoredFence, true));
    EXPECT_EQ(0u, waitForSynchronizationObjectFromCpuCounter);
}

TEST_F(WddmSkipResourceCleanupFixtureTests, givenFiniteTimeoutWhenWaitingFromCpuThenAsyncEventIsUsedAndTimeoutIsConvertedToMilliseconds) {
    VariableBackup<uint64_t> waitCallCounterBackup(&waitForSynchronizationObjectFromCpuCounter, 0u);
    VariableBackup<HANDLE> asyncEventBackup(&waitForSynchronizationObjectFromCpuAsyncEvent, nullptr);
    VariableBackup<uint64_t> fenceValueBackup(&waitForSynchronizationObjectFromCpuFenceValue, 0u);
    VariableBackup<NTSTATUS> waitReturnValueBackup(&waitForSynchronizationObjectFromCpuReturnValue, STATUS_SUCCESS);

    init();
    executionEnvironment->initializeMemoryManager();
    wddm->skipResourceCleanupVar = false;
    wddm->getGdi()->waitForSynchronizationObjectFromCpu = &waitForSynchronizationObjectFromCpuNoOpMock;

    auto &monitoredFence = osContext->getMonitoredFence();
    VariableBackup<volatile uint64_t> monitoredFenceValueBackup(monitoredFence.cpuAddress);
    *monitoredFence.cpuAddress = 0u;
    monitoredFence.lastSubmittedFence = 1u;

    EXPECT_EQ(WaitStatus::notReady, wddm->waitFromCpu(1u, *osContext, 123456789u));
    EXPECT_EQ(1u, waitForSynchronizationObjectFromCpuCounter);
    EXPECT_NE(nullptr, waitForSynchronizationObjectFromCpuAsyncEvent);
    EXPECT_EQ(1u, waitForSynchronizationObjectFromCpuFenceValue);
    EXPECT_EQ(1u, wddm->monitoredFenceKmdWaitEventResult.waitCalled);
    EXPECT_EQ(123u, wddm->monitoredFenceKmdWaitEventResult.timeoutMilliseconds);
}

TEST_F(WddmSkipResourceCleanupFixtureTests, givenPendingFiniteWaitWhenWaitingAgainForSameFenceThenKmdWaitRegistrationIsReused) {
    VariableBackup<uint64_t> waitCallCounterBackup(&waitForSynchronizationObjectFromCpuCounter, 0u);
    VariableBackup<HANDLE> asyncEventBackup(&waitForSynchronizationObjectFromCpuAsyncEvent, nullptr);
    VariableBackup<uint64_t> fenceValueBackup(&waitForSynchronizationObjectFromCpuFenceValue, 0u);
    VariableBackup<NTSTATUS> waitReturnValueBackup(&waitForSynchronizationObjectFromCpuReturnValue, STATUS_SUCCESS);

    init();
    executionEnvironment->initializeMemoryManager();
    wddm->skipResourceCleanupVar = false;
    wddm->getGdi()->waitForSynchronizationObjectFromCpu = &waitForSynchronizationObjectFromCpuNoOpMock;

    auto &monitoredFence = osContext->getMonitoredFence();
    VariableBackup<volatile uint64_t> monitoredFenceValueBackup(monitoredFence.cpuAddress);
    *monitoredFence.cpuAddress = 0u;
    monitoredFence.lastSubmittedFence = 1u;

    EXPECT_EQ(WaitStatus::notReady, wddm->waitFromCpu(1u, *osContext, 10000000u));
    EXPECT_EQ(WaitStatus::notReady, wddm->waitFromCpu(1u, *osContext, 10000000u));
    EXPECT_EQ(1u, waitForSynchronizationObjectFromCpuCounter);
    EXPECT_EQ(2u, wddm->monitoredFenceKmdWaitEventResult.waitCalled);
}

TEST_F(WddmSkipResourceCleanupFixtureTests, givenAsyncEventSignalWhenWaitingFromCpuThenReadyIsReturned) {
    VariableBackup<uint64_t> waitCallCounterBackup(&waitForSynchronizationObjectFromCpuCounter, 0u);
    VariableBackup<HANDLE> asyncEventBackup(&waitForSynchronizationObjectFromCpuAsyncEvent, nullptr);
    VariableBackup<uint64_t> fenceValueBackup(&waitForSynchronizationObjectFromCpuFenceValue, 0u);
    VariableBackup<NTSTATUS> waitReturnValueBackup(&waitForSynchronizationObjectFromCpuReturnValue, STATUS_SUCCESS);

    init();
    executionEnvironment->initializeMemoryManager();
    wddm->skipResourceCleanupVar = false;
    wddm->getGdi()->waitForSynchronizationObjectFromCpu = &waitForSynchronizationObjectFromCpuNoOpMock;

    auto &monitoredFence = osContext->getMonitoredFence();
    VariableBackup<volatile uint64_t> monitoredFenceValueBackup(monitoredFence.cpuAddress);
    *monitoredFence.cpuAddress = 0u;
    monitoredFence.lastSubmittedFence = 1u;
    wddm->monitoredFenceKmdWaitEventResult.waitResult = true;
    wddm->monitoredFenceKmdWaitEventResult.fenceAddressToSignal = monitoredFence.cpuAddress;
    wddm->monitoredFenceKmdWaitEventResult.fenceValueToSignal = 1u;

    EXPECT_EQ(WaitStatus::ready, wddm->waitFromCpu(1u, *osContext, 10000000u));
    EXPECT_EQ(1u, waitForSynchronizationObjectFromCpuCounter);
}

TEST_F(WddmSkipResourceCleanupFixtureTests, givenPendingWaitForNewerFenceWhenWaitingForOlderFenceThenActivePollingFallbackIsUsed) {
    VariableBackup<uint64_t> waitCallCounterBackup(&waitForSynchronizationObjectFromCpuCounter, 0u);
    VariableBackup<HANDLE> asyncEventBackup(&waitForSynchronizationObjectFromCpuAsyncEvent, nullptr);
    VariableBackup<uint64_t> fenceValueBackup(&waitForSynchronizationObjectFromCpuFenceValue, 0u);
    VariableBackup<NTSTATUS> waitReturnValueBackup(&waitForSynchronizationObjectFromCpuReturnValue, STATUS_SUCCESS);

    init();
    executionEnvironment->initializeMemoryManager();
    wddm->skipResourceCleanupVar = false;
    wddm->getGdi()->waitForSynchronizationObjectFromCpu = &waitForSynchronizationObjectFromCpuNoOpMock;

    auto &monitoredFence = osContext->getMonitoredFence();
    VariableBackup<volatile uint64_t> monitoredFenceValueBackup(monitoredFence.cpuAddress);
    *monitoredFence.cpuAddress = 0u;
    monitoredFence.lastSubmittedFence = 2u;

    EXPECT_EQ(WaitStatus::notReady, wddm->waitFromCpu(2u, *osContext, 10000000u));
    EXPECT_EQ(WaitStatus::notReady, wddm->waitFromCpu(1u, *osContext, 10000000u));
    EXPECT_EQ(1u, waitForSynchronizationObjectFromCpuCounter);
    EXPECT_EQ(1u, wddm->monitoredFenceKmdWaitEventResult.waitCalled);
}

TEST_F(WddmSkipResourceCleanupFixtureTests, givenSubMillisecondTimeoutWhenWaitingFromCpuThenAsyncWaitIsRegisteredWithoutBlocking) {
    VariableBackup<uint64_t> waitCallCounterBackup(&waitForSynchronizationObjectFromCpuCounter, 0u);
    VariableBackup<HANDLE> asyncEventBackup(&waitForSynchronizationObjectFromCpuAsyncEvent, nullptr);
    VariableBackup<uint64_t> fenceValueBackup(&waitForSynchronizationObjectFromCpuFenceValue, 0u);
    VariableBackup<NTSTATUS> waitReturnValueBackup(&waitForSynchronizationObjectFromCpuReturnValue, STATUS_SUCCESS);

    init();
    executionEnvironment->initializeMemoryManager();
    wddm->skipResourceCleanupVar = false;
    wddm->getGdi()->waitForSynchronizationObjectFromCpu = &waitForSynchronizationObjectFromCpuNoOpMock;

    auto &monitoredFence = osContext->getMonitoredFence();
    VariableBackup<volatile uint64_t> monitoredFenceValueBackup(monitoredFence.cpuAddress);
    *monitoredFence.cpuAddress = 0u;
    monitoredFence.lastSubmittedFence = 1u;

    EXPECT_EQ(WaitStatus::notReady, wddm->waitFromCpu(1u, *osContext, 999999u));
    EXPECT_EQ(1u, waitForSynchronizationObjectFromCpuCounter);
    EXPECT_EQ(0u, wddm->monitoredFenceKmdWaitEventResult.waitCalled);
}

TEST_F(WddmSkipResourceCleanupFixtureTests, givenCompletedPendingWaitWhenWaitingForNewerFenceThenAsyncWaitIsRegisteredAgain) {
    VariableBackup<uint64_t> waitCallCounterBackup(&waitForSynchronizationObjectFromCpuCounter, 0u);
    VariableBackup<HANDLE> asyncEventBackup(&waitForSynchronizationObjectFromCpuAsyncEvent, nullptr);
    VariableBackup<uint64_t> fenceValueBackup(&waitForSynchronizationObjectFromCpuFenceValue, 0u);
    VariableBackup<NTSTATUS> waitReturnValueBackup(&waitForSynchronizationObjectFromCpuReturnValue, STATUS_SUCCESS);

    init();
    executionEnvironment->initializeMemoryManager();
    wddm->skipResourceCleanupVar = false;
    wddm->getGdi()->waitForSynchronizationObjectFromCpu = &waitForSynchronizationObjectFromCpuNoOpMock;

    auto &monitoredFence = osContext->getMonitoredFence();
    VariableBackup<volatile uint64_t> monitoredFenceValueBackup(monitoredFence.cpuAddress);
    *monitoredFence.cpuAddress = 0u;
    monitoredFence.lastSubmittedFence = 2u;
    wddm->monitoredFenceKmdWaitEventResult.waitResult = true;

    EXPECT_EQ(WaitStatus::notReady, wddm->waitFromCpu(1u, *osContext, 10000000u));
    *monitoredFence.cpuAddress = 1u;
    EXPECT_EQ(WaitStatus::notReady, wddm->waitFromCpu(2u, *osContext, 10000000u));
    EXPECT_EQ(2u, waitForSynchronizationObjectFromCpuCounter);
    EXPECT_EQ(3u, wddm->monitoredFenceKmdWaitEventResult.waitCalled);
    EXPECT_EQ(2u, waitForSynchronizationObjectFromCpuFenceValue);
}

TEST_F(WddmSkipResourceCleanupFixtureTests, givenCompletedFenceWithPendingEventNotSignaledWhenWaitingForNewerFenceThenPendingRegistrationIsKept) {
    VariableBackup<uint64_t> waitCallCounterBackup(&waitForSynchronizationObjectFromCpuCounter, 0u);
    VariableBackup<HANDLE> asyncEventBackup(&waitForSynchronizationObjectFromCpuAsyncEvent, nullptr);
    VariableBackup<uint64_t> fenceValueBackup(&waitForSynchronizationObjectFromCpuFenceValue, 0u);
    VariableBackup<NTSTATUS> waitReturnValueBackup(&waitForSynchronizationObjectFromCpuReturnValue, STATUS_SUCCESS);

    init();
    executionEnvironment->initializeMemoryManager();
    wddm->skipResourceCleanupVar = false;
    wddm->getGdi()->waitForSynchronizationObjectFromCpu = &waitForSynchronizationObjectFromCpuNoOpMock;

    auto &monitoredFence = osContext->getMonitoredFence();
    VariableBackup<volatile uint64_t> monitoredFenceValueBackup(monitoredFence.cpuAddress);
    *monitoredFence.cpuAddress = 0u;
    monitoredFence.lastSubmittedFence = 2u;

    EXPECT_EQ(WaitStatus::notReady, wddm->waitFromCpu(1u, *osContext, 10000000u));
    *monitoredFence.cpuAddress = 1u;
    EXPECT_EQ(WaitStatus::notReady, wddm->waitFromCpu(2u, *osContext, 10000000u));
    EXPECT_EQ(1u, waitForSynchronizationObjectFromCpuCounter);
    EXPECT_EQ(3u, wddm->monitoredFenceKmdWaitEventResult.waitCalled);
    EXPECT_EQ(1u, waitForSynchronizationObjectFromCpuFenceValue);
}

TEST_F(WddmSkipResourceCleanupFixtureTests, givenAsyncWaitRegistrationFailureWhenWaitingFromCpuThenNotReadyIsReturnedWithoutWaitingOnEvent) {
    VariableBackup<uint64_t> waitCallCounterBackup(&waitForSynchronizationObjectFromCpuCounter, 0u);
    VariableBackup<HANDLE> asyncEventBackup(&waitForSynchronizationObjectFromCpuAsyncEvent, nullptr);
    VariableBackup<uint64_t> fenceValueBackup(&waitForSynchronizationObjectFromCpuFenceValue, 0u);
    VariableBackup<NTSTATUS> waitReturnValueBackup(&waitForSynchronizationObjectFromCpuReturnValue, STATUS_UNSUCCESSFUL);

    init();
    executionEnvironment->initializeMemoryManager();
    wddm->skipResourceCleanupVar = false;
    wddm->getGdi()->waitForSynchronizationObjectFromCpu = &waitForSynchronizationObjectFromCpuNoOpMock;

    auto &monitoredFence = osContext->getMonitoredFence();
    VariableBackup<volatile uint64_t> monitoredFenceValueBackup(monitoredFence.cpuAddress);
    *monitoredFence.cpuAddress = 0u;
    monitoredFence.lastSubmittedFence = 1u;

    EXPECT_EQ(WaitStatus::notReady, wddm->waitFromCpu(1u, *osContext, 10000000u));
    EXPECT_EQ(1u, waitForSynchronizationObjectFromCpuCounter);
    EXPECT_EQ(0u, wddm->monitoredFenceKmdWaitEventResult.waitCalled);
    EXPECT_EQ(0u, osContext->getMonitoredFenceKmdWaitData().pendingFenceValue);
}

TEST_F(WddmSkipResourceCleanupFixtureTests, givenGpuHangIndicationWhenWaitingFromCpuThenGpuHangIsReturnedWithoutRegisteringWait) {
    VariableBackup<uint64_t> waitCallCounterBackup(&waitForSynchronizationObjectFromCpuCounter, 0u);

    init();
    executionEnvironment->initializeMemoryManager();
    wddm->skipResourceCleanupVar = false;
    wddm->getGdi()->waitForSynchronizationObjectFromCpu = &waitForSynchronizationObjectFromCpuNoOpMock;

    auto &monitoredFence = osContext->getMonitoredFence();
    VariableBackup<volatile uint64_t> monitoredFenceValueBackup(monitoredFence.cpuAddress);
    *monitoredFence.cpuAddress = Wddm::gpuHangIndication;
    monitoredFence.lastSubmittedFence = 1u;

    EXPECT_EQ(WaitStatus::gpuHang, wddm->waitFromCpu(1u, *osContext, 10000000u));
    EXPECT_EQ(0u, waitForSynchronizationObjectFromCpuCounter);
}

TEST_F(WddmSkipResourceCleanupFixtureTests, givenSecondaryContextWhosePrimaryContextHasGpuHangIndicationWhenWaitingFromCpuWithTimeoutThenGpuHangIsReturnedWithoutRegisteringWait) {
    VariableBackup<uint64_t> waitCallCounterBackup(&waitForSynchronizationObjectFromCpuCounter, 0u);

    init();
    executionEnvironment->initializeMemoryManager();
    wddm->skipResourceCleanupVar = false;
    wddm->getGdi()->waitForSynchronizationObjectFromCpu = &waitForSynchronizationObjectFromCpuNoOpMock;

    osContext->setContextGroupCount(8u);
    auto secondaryContext = std::make_unique<OsContextWin>(*wddm, 0, 1u, EngineDescriptorHelper::getDefaultDescriptor({osContext->getEngineType(), EngineUsage::regular}, osContext->getPreemptionMode()));
    secondaryContext->setPrimaryContext(osContext.get());

    uint64_t secondaryFenceCpuValue = 0u;
    D3DKMT_HANDLE secondaryFenceHandle = 2u;
    D3DGPU_VIRTUAL_ADDRESS secondaryFenceGpuAddress = castToUint64(&secondaryFenceCpuValue);
    secondaryContext->resetMonitoredFenceParams(secondaryFenceHandle, &secondaryFenceCpuValue, secondaryFenceGpuAddress);

    auto &primaryMonitoredFence = osContext->getMonitoredFence();
    VariableBackup<volatile uint64_t> primaryFenceValueBackup(primaryMonitoredFence.cpuAddress);
    *primaryMonitoredFence.cpuAddress = Wddm::gpuHangIndication;

    EXPECT_EQ(WaitStatus::gpuHang, wddm->waitFromCpu(1u, *secondaryContext, 10000000u));
    EXPECT_EQ(0u, waitForSynchronizationObjectFromCpuCounter);
}

TEST_F(WddmSkipResourceCleanupFixtureTests, givenSecondaryContextWhenPrimaryContextHangsDuringWaitFromCpuWithTimeoutThenWaitIsRegisteredOnBothFencesAndGpuHangIsReturned) {
    VariableBackup<RegisteredFenceWait> registeredFenceWaitBackup(&registeredFenceWait, {});

    init();
    executionEnvironment->initializeMemoryManager();
    wddm->skipResourceCleanupVar = false;
    wddm->getGdi()->waitForSynchronizationObjectFromCpu = &registerFenceWaitAndHangMock;
    wddm->monitoredFenceKmdWaitEventResult.waitResult = false;

    osContext->setContextGroupCount(8u);
    auto secondaryContext = std::make_unique<OsContextWin>(*wddm, 0, 1u, EngineDescriptorHelper::getDefaultDescriptor({osContext->getEngineType(), EngineUsage::regular}, osContext->getPreemptionMode()));
    secondaryContext->setPrimaryContext(osContext.get());

    uint64_t secondaryFenceCpuValue = 0u;
    D3DKMT_HANDLE secondaryFenceHandle = 2u;
    D3DGPU_VIRTUAL_ADDRESS secondaryFenceGpuAddress = castToUint64(&secondaryFenceCpuValue);
    secondaryContext->resetMonitoredFenceParams(secondaryFenceHandle, &secondaryFenceCpuValue, secondaryFenceGpuAddress);
    secondaryContext->getMonitoredFence().lastSubmittedFence = 1u;

    auto &primaryMonitoredFence = osContext->getMonitoredFence();
    VariableBackup<volatile uint64_t> primaryFenceValueBackup(primaryMonitoredFence.cpuAddress);
    *primaryMonitoredFence.cpuAddress = 0u;
    registeredFenceWait.fenceAddressToHangOnRegistration = primaryMonitoredFence.cpuAddress;

    EXPECT_EQ(WaitStatus::gpuHang, wddm->waitFromCpu(1u, *secondaryContext, 10000000u));
    EXPECT_EQ(2u, registeredFenceWait.objectCount);
    EXPECT_EQ(1u, registeredFenceWait.waitAny);
    EXPECT_EQ(primaryMonitoredFence.fenceHandle, registeredFenceWait.secondHandle);
    EXPECT_EQ(Wddm::gpuHangIndication, registeredFenceWait.secondFenceValue);
    EXPECT_EQ(1u, wddm->monitoredFenceKmdWaitEventResult.waitCalled);
}

TEST(WddmAllocationTest, whenAllocationIsShareableThenSharedHandleToModifyIsSharedHandleOfAllocation) {
    WddmAllocation allocation(0, 1u /*num gmms*/, AllocationType::unknown, nullptr, 0, MemoryConstants::pageSize, nullptr, MemoryPool::memoryNull, true, 1u);
    auto sharedHandleToModify = allocation.getSharedHandleToModify();
    EXPECT_NE(nullptr, sharedHandleToModify);
    *sharedHandleToModify = 1234u;
    uint64_t handle = 0;
    int ret = allocation.peekInternalHandle(nullptr, handle, nullptr);
    EXPECT_EQ(ret, 0);
    EXPECT_EQ(*sharedHandleToModify, handle);
}

TEST(WddmAllocationTest, whenAllocationIsNotShareableThenItDoesntReturnSharedHandleToModifyAndCantPeekInternalHandle) {
    WddmAllocation allocation(0, 1u /*num gmms*/, AllocationType::unknown, nullptr, 0, MemoryConstants::pageSize, nullptr, MemoryPool::memoryNull, false, 1u);
    auto sharedHandleToModify = allocation.getSharedHandleToModify();
    EXPECT_EQ(nullptr, sharedHandleToModify);
    uint64_t handle = 0;
    int ret = allocation.peekInternalHandle(nullptr, handle, nullptr);
    EXPECT_NE(ret, 0);
}

TEST_F(WddmTests, whenInitializeFailureThenInitOsInterfaceWddmFails) {

    auto hwDeviceId = std::make_unique<HwDeviceIdWddm>(0, LUID{0, 0}, 1u, executionEnvironment->osEnvironment.get(), nullptr);

    rootDeviceEnvironment->osInterface.reset();
    auto productHelper = std::make_unique<MockProductHelper>();
    productHelper->configureHwInfoWddmResult = 1; // failure
    rootDeviceEnvironment->productHelper = std::move(productHelper);

    EXPECT_FALSE(rootDeviceEnvironment->initOsInterface(std::move(hwDeviceId), 0u));
}

TEST_F(WddmTests, givenPageMisalignedHostMemoryPassedToCreateAllocationThenAllocationCreatedWithReadOnlyFlagPassed) {
    wddm->init();
    setCapturingCreateAllocationFlagsFcn();

    void *pageAlignedPtr = reinterpret_cast<void *>(MemoryConstants::pageSize);
    void *pageMisalignedPtr = reinterpret_cast<void *>(MemoryConstants::pageSize + MemoryConstants::cacheLineSize);

    D3DKMT_HANDLE handle, resHandle;
    GmmRequirements gmmRequirements{};
    Gmm gmm(executionEnvironment->rootDeviceEnvironments[0]->getGmmHelper(), pageAlignedPtr, 10, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements);

    EXPECT_EQ(STATUS_SUCCESS, wddm->createAllocation(pageMisalignedPtr, &gmm, handle, resHandle, nullptr));
    D3DKMT_CREATEALLOCATIONFLAGS createAllocationFlags{};
    uint32_t createAllocation2NumCalled = 0;
    getCapturedCreateAllocationFlagsFcn(createAllocationFlags, createAllocation2NumCalled);
    EXPECT_EQ(createAllocationFlags.ReadOnly, wddm->getReadOnlyFlagValue(pageMisalignedPtr));
    EXPECT_EQ(1u, createAllocation2NumCalled);
    EXPECT_TRUE(wddm->destroyAllocations(&handle, 1, resHandle));
}

TEST_F(WddmTests, givenPageAlignedReadWriteHostMemoryPassedToCreateAllocationThenAllocationCreatedWithoutReadOnlyFlagPassed) {
    wddm->init();
    setCapturingCreateAllocationFlagsFcn();

    void *pageAlignedPtr = reinterpret_cast<void *>(MemoryConstants::pageSize);

    D3DKMT_HANDLE handle, resHandle;
    GmmRequirements gmmRequirements{};
    Gmm gmm(executionEnvironment->rootDeviceEnvironments[0]->getGmmHelper(), pageAlignedPtr, 10, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements);

    EXPECT_EQ(STATUS_SUCCESS, wddm->createAllocation(pageAlignedPtr, &gmm, handle, resHandle, nullptr));
    D3DKMT_CREATEALLOCATIONFLAGS createAllocationFlags{};
    uint32_t createAllocation2NumCalled = 0;
    getCapturedCreateAllocationFlagsFcn(createAllocationFlags, createAllocation2NumCalled);
    EXPECT_FALSE(createAllocationFlags.ReadOnly);
    EXPECT_EQ(1u, createAllocation2NumCalled);
    EXPECT_TRUE(wddm->destroyAllocations(&handle, 1, resHandle));
}

TEST_F(WddmTests, givenPageAlignedReadOnlyHostMemoryPassedToCreateAllocationWhenReadOnlyFallbackIsSupportedThenAllocationCreatedWithReadOnlyFlagPassedOtherwiseAllocationFails) {
    wddm->init();
    setCapturingCreateAllocationFlagsFcn();

    bool readOnlyFallbackSupported = wddm->isReadOnlyFlagFallbackSupported();
    bool readWriteExistingSysMemSupported{};
    setSupportCreateAllocationWithReadWriteExisitingSysMemory(false, readWriteExistingSysMemSupported);

    void *pageAlignedPtr = reinterpret_cast<void *>(MemoryConstants::pageSize);

    D3DKMT_HANDLE handle, resHandle;
    GmmRequirements gmmRequirements{};
    Gmm gmm(executionEnvironment->rootDeviceEnvironments[0]->getGmmHelper(), pageAlignedPtr, 10, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements);

    auto allocationStatus = wddm->createAllocation(pageAlignedPtr, &gmm, handle, resHandle, nullptr);
    D3DKMT_CREATEALLOCATIONFLAGS createAllocationFlags{};
    uint32_t createAllocation2NumCalled = 0;
    getCapturedCreateAllocationFlagsFcn(createAllocationFlags, createAllocation2NumCalled);

    if (readOnlyFallbackSupported) {
        EXPECT_EQ(STATUS_SUCCESS, allocationStatus);
        EXPECT_TRUE(createAllocationFlags.ReadOnly);
        EXPECT_EQ(2u, createAllocation2NumCalled);
        EXPECT_TRUE(wddm->destroyAllocations(&handle, 1, resHandle));
    } else {
        EXPECT_EQ(STATUS_GRAPHICS_NO_VIDEO_MEMORY, allocationStatus);
        EXPECT_FALSE(createAllocationFlags.ReadOnly);
        EXPECT_EQ(1u, createAllocation2NumCalled);
    }
    bool readWriteExistingSysMemSupportedForTest{};
    setSupportCreateAllocationWithReadWriteExisitingSysMemory(readWriteExistingSysMemSupported, readWriteExistingSysMemSupportedForTest);
    EXPECT_FALSE(readWriteExistingSysMemSupportedForTest);
}

TEST_F(WddmTests, givenPageMisalignedMemoryPassedToCreateAllocationsAndMapGpuVaThenAllocationCreatedWithReadOnlyFlagPassed) {
    wddm->init();
    wddm->callBaseMapGpuVa = false;
    setCapturingCreateAllocationFlagsFcn();

    void *pageAlignedPtr = reinterpret_cast<void *>(MemoryConstants::pageSize);
    void *pageMisalignedPtr = reinterpret_cast<void *>(MemoryConstants::pageSize + MemoryConstants::cacheLineSize);

    GmmRequirements gmmRequirements{};
    Gmm gmm(executionEnvironment->rootDeviceEnvironments[0]->getGmmHelper(), pageAlignedPtr, 10, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements);

    OsHandleStorage handleStorage;
    OsHandleWin osHandle;
    auto maxOsContextCount = 1u;
    ResidencyData residency(maxOsContextCount);

    handleStorage.fragmentCount = 1;
    handleStorage.fragmentStorageData[0].cpuPtr = pageMisalignedPtr;
    handleStorage.fragmentStorageData[0].fragmentSize = 10;
    handleStorage.fragmentStorageData[0].freeTheFragment = false;
    handleStorage.fragmentStorageData[0].osHandleStorage = &osHandle;
    handleStorage.fragmentStorageData[0].residency = &residency;
    osHandle.gmm = &gmm;

    EXPECT_EQ(STATUS_SUCCESS, wddm->createAllocationsAndMapGpuVa(handleStorage));
    D3DKMT_CREATEALLOCATIONFLAGS createAllocationFlags{};
    uint32_t createAllocation2NumCalled = 0;
    getCapturedCreateAllocationFlagsFcn(createAllocationFlags, createAllocation2NumCalled);
    EXPECT_EQ(createAllocationFlags.ReadOnly, wddm->getReadOnlyFlagValue(pageMisalignedPtr));
    EXPECT_EQ(1u, createAllocation2NumCalled);
    auto allocationHandle = static_cast<OsHandleWin *>(handleStorage.fragmentStorageData[0].osHandleStorage)->handle;
    EXPECT_TRUE(wddm->destroyAllocations(&allocationHandle, 1, 0));
}

TEST_F(WddmTests, givenPageAlignedReadWriteMemoryPassedToCreateAllocationsAndMapGpuVaThenAllocationCreatedWithoutReadOnlyFlagPassed) {
    wddm->init();
    wddm->callBaseMapGpuVa = false;
    setCapturingCreateAllocationFlagsFcn();

    void *pageAlignedPtr = reinterpret_cast<void *>(MemoryConstants::pageSize);

    GmmRequirements gmmRequirements{};
    Gmm gmm(executionEnvironment->rootDeviceEnvironments[0]->getGmmHelper(), pageAlignedPtr, 10, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements);

    OsHandleStorage handleStorage;
    OsHandleWin osHandle;
    auto maxOsContextCount = 1u;
    ResidencyData residency(maxOsContextCount);

    handleStorage.fragmentCount = 1;
    handleStorage.fragmentStorageData[0].cpuPtr = pageAlignedPtr;
    handleStorage.fragmentStorageData[0].fragmentSize = 10;
    handleStorage.fragmentStorageData[0].freeTheFragment = false;
    handleStorage.fragmentStorageData[0].osHandleStorage = &osHandle;
    handleStorage.fragmentStorageData[0].residency = &residency;
    osHandle.gmm = &gmm;

    EXPECT_EQ(STATUS_SUCCESS, wddm->createAllocationsAndMapGpuVa(handleStorage));
    D3DKMT_CREATEALLOCATIONFLAGS createAllocationFlags{};
    uint32_t createAllocation2NumCalled = 0;
    getCapturedCreateAllocationFlagsFcn(createAllocationFlags, createAllocation2NumCalled);
    EXPECT_FALSE(createAllocationFlags.ReadOnly);
    EXPECT_EQ(1u, createAllocation2NumCalled);
    auto allocationHandle = static_cast<OsHandleWin *>(handleStorage.fragmentStorageData[0].osHandleStorage)->handle;
    EXPECT_TRUE(wddm->destroyAllocations(&allocationHandle, 1, 0));
}

TEST_F(WddmTests, givenPageAlignedReadOnlyMemoryPassedToCreateAllocationsAndMapGpuVaThenAllocationCreatedWithReadOnlyFlagPassedOtherwiseAllocationFails) {
    wddm->init();
    wddm->callBaseMapGpuVa = false;
    setCapturingCreateAllocationFlagsFcn();

    bool readOnlyFallbackSupported = wddm->isReadOnlyFlagFallbackSupported();
    bool readWriteExistingSysMemSupported{};
    setSupportCreateAllocationWithReadWriteExisitingSysMemory(false, readWriteExistingSysMemSupported);

    void *pageAlignedPtr = reinterpret_cast<void *>(MemoryConstants::pageSize);

    GmmRequirements gmmRequirements{};
    Gmm gmm(executionEnvironment->rootDeviceEnvironments[0]->getGmmHelper(), pageAlignedPtr, 10, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements);

    OsHandleStorage handleStorage;
    OsHandleWin osHandle;
    auto maxOsContextCount = 1u;
    ResidencyData residency(maxOsContextCount);

    handleStorage.fragmentCount = 1;
    handleStorage.fragmentStorageData[0].cpuPtr = pageAlignedPtr;
    handleStorage.fragmentStorageData[0].fragmentSize = 10;
    handleStorage.fragmentStorageData[0].freeTheFragment = false;
    handleStorage.fragmentStorageData[0].osHandleStorage = &osHandle;
    handleStorage.fragmentStorageData[0].residency = &residency;
    osHandle.gmm = &gmm;

    auto allocationStatus = wddm->createAllocationsAndMapGpuVa(handleStorage);
    D3DKMT_CREATEALLOCATIONFLAGS createAllocationFlags{};
    uint32_t createAllocation2NumCalled = 0;
    getCapturedCreateAllocationFlagsFcn(createAllocationFlags, createAllocation2NumCalled);

    if (readOnlyFallbackSupported) {
        EXPECT_EQ(STATUS_SUCCESS, allocationStatus);
        EXPECT_TRUE(createAllocationFlags.ReadOnly);
        EXPECT_EQ(2u, createAllocation2NumCalled);
        auto allocationHandle = static_cast<OsHandleWin *>(handleStorage.fragmentStorageData[0].osHandleStorage)->handle;
        EXPECT_TRUE(wddm->destroyAllocations(&allocationHandle, 1, 0));
    } else {
        EXPECT_EQ(STATUS_GRAPHICS_NO_VIDEO_MEMORY, allocationStatus);
        EXPECT_FALSE(createAllocationFlags.ReadOnly);
        EXPECT_EQ(1u, createAllocation2NumCalled);
    }

    bool readWriteExistingSysMemSupportedForTest{};
    setSupportCreateAllocationWithReadWriteExisitingSysMemory(readWriteExistingSysMemSupported, readWriteExistingSysMemSupportedForTest);
    EXPECT_FALSE(readWriteExistingSysMemSupportedForTest);
}

TEST_F(WddmTests, givenOsHandleDataWithoutOpaqueInformationWhenGettingSharedHandleThenReturnOriginalHandle) {
    uint64_t originalHandle = 0x12345678;
    MemoryManager::OsHandleData osHandleData(originalHandle);

    HANDLE sharedHandle = wddm->getSharedHandle(osHandleData);

    EXPECT_EQ(reinterpret_cast<HANDLE>(static_cast<uintptr_t>(originalHandle)), sharedHandle);
}

TEST_F(WddmTests, whenThereIsNoExisitngSysMemoryThenReadOnlyFallbackIsNotAvailable) {
    D3DKMT_CREATEALLOCATION createAllocation{};
    D3DDDI_ALLOCATIONINFO2 allocationInfo2{};
    createAllocation.pAllocationInfo2 = &allocationInfo2;
    allocationInfo2.pSystemMem = nullptr;

    EXPECT_FALSE(wddm->isReadOnlyFlagFallbackAvailable(createAllocation));
}

TEST_F(WddmTests, givenReadOnlyFlagAlreadySetInCreateAllocationFlagsThenReadOnlyFallbackIsNotAvailable) {
    D3DKMT_CREATEALLOCATION createAllocation{};
    D3DDDI_ALLOCATIONINFO2 allocationInfo2{};
    createAllocation.pAllocationInfo2 = &allocationInfo2;

    allocationInfo2.pSystemMem = reinterpret_cast<void *>(MemoryConstants::pageSize);
    createAllocation.Flags.ReadOnly = true;

    EXPECT_FALSE(wddm->isReadOnlyFlagFallbackAvailable(createAllocation));
}

TEST_F(WddmTests, givenSysMemoryPointerAndReadOnlyFlagNotSetInCreateAllocationFlagsThenReadOnlyFallbackIsAvailableBasedOnFallbackSupport) {
    D3DKMT_CREATEALLOCATION createAllocation{};
    D3DDDI_ALLOCATIONINFO2 allocationInfo2{};
    createAllocation.pAllocationInfo2 = &allocationInfo2;

    allocationInfo2.pSystemMem = reinterpret_cast<void *>(MemoryConstants::pageSize);
    createAllocation.Flags.ReadOnly = false;

    auto readOnlyFallbackSupported = wddm->isReadOnlyFlagFallbackSupported();
    EXPECT_EQ(readOnlyFallbackSupported, wddm->isReadOnlyFlagFallbackAvailable(createAllocation));
}

// Mock class for testing createNTHandle scenarios
class WddmCreateNTHandleMock : public WddmMock {
  public:
    using WddmMock::WddmMock;

    NTSTATUS createNTHandle(const D3DKMT_HANDLE *resourceHandle, HANDLE *ntHandle) override {
        createNTHandleCalled = true;
        lastResourceHandle = resourceHandle ? *resourceHandle : 0;

        if (shouldCreateNTHandleFail) {
            return STATUS_UNSUCCESSFUL;
        }

        *ntHandle = reinterpret_cast<HANDLE>(0x12345678);
        return STATUS_SUCCESS;
    }

    bool createNTHandleCalled = false;
    D3DKMT_HANDLE lastResourceHandle = 0;
    bool shouldCreateNTHandleFail = false;
};

class WddmCreateAllocationNTHandleTests : public WddmTestWithMockGdiDll {
  public:
    void SetUp() override {
        WddmTestWithMockGdiDll::SetUp();

        // Replace the wddm with our mock
        mockWddm = new WddmCreateNTHandleMock(*rootDeviceEnvironment);
        auto wddmMockInterface = new WddmMockInterface20(*mockWddm);
        mockWddm->wddmInterface.reset(wddmMockInterface);
        rootDeviceEnvironment->osInterface = std::make_unique<OSInterface>();
        rootDeviceEnvironment->osInterface->setDriverModel(std::unique_ptr<DriverModel>(mockWddm));
        rootDeviceEnvironment->memoryOperationsInterface = std::make_unique<WddmMemoryOperationsHandler>(mockWddm);

        // Initialize the mock WDDM
        mockWddm->init();
    }

    void initGmm() {
        GmmRequirements gmmRequirements{};
        gmmRequirements.allowLargePages = true;
        gmmRequirements.preferCompressed = true;
        gmm = std::make_unique<Gmm>(executionEnvironment->rootDeviceEnvironments[0]->getGmmHelper(),
                                    nullptr, 20, 0, GmmResourceUsageType::oclBuffer, StorageInfo{}, gmmRequirements);
    }

    WddmCreateNTHandleMock *mockWddm = nullptr;
    std::unique_ptr<Gmm> gmm;
};

TEST_F(WddmCreateAllocationNTHandleTests, givenOutSharedHandleAndCreateNTHandleTrueThenCreateNTHandleIsCalled) {
    initGmm();

    D3DKMT_HANDLE handle = 0;
    D3DKMT_HANDLE resourceHandle = 0;
    uint64_t sharedHandle = 0;

    // Test the condition: outSharedHandle && createNTHandle (both true)
    auto result = mockWddm->createAllocation(nullptr, gmm.get(), handle, resourceHandle, &sharedHandle, true);

    EXPECT_EQ(STATUS_SUCCESS, result);
    EXPECT_TRUE(mockWddm->createNTHandleCalled);
    EXPECT_NE(0u, handle);
    EXPECT_NE(0u, resourceHandle);
    EXPECT_NE(0u, sharedHandle);

    // Cleanup
    EXPECT_TRUE(mockWddm->destroyAllocations(&handle, 1, resourceHandle));
}

TEST_F(WddmCreateAllocationNTHandleTests, givenOutSharedHandleNullAndCreateNTHandleTrueThenCreateNTHandleIsNotCalled) {
    initGmm();

    D3DKMT_HANDLE handle = 0;
    D3DKMT_HANDLE resourceHandle = 0;

    // Test the condition: outSharedHandle is null, createNTHandle is true
    auto result = mockWddm->createAllocation(nullptr, gmm.get(), handle, resourceHandle, nullptr, true);

    EXPECT_EQ(STATUS_SUCCESS, result);
    EXPECT_FALSE(mockWddm->createNTHandleCalled);
    EXPECT_NE(0u, handle);
    // When outSharedHandle is null, CreateResource flag is FALSE, so resourceHandle stays 0
    EXPECT_EQ(0u, resourceHandle);

    // Cleanup only the handle (no resource handle to clean up)
    EXPECT_TRUE(mockWddm->destroyAllocations(&handle, 1, 0));
}

TEST_F(WddmCreateAllocationNTHandleTests, givenOutSharedHandleAndCreateNTHandleFalseThenCreateNTHandleIsNotCalled) {
    initGmm();

    D3DKMT_HANDLE handle = 0;
    D3DKMT_HANDLE resourceHandle = 0;
    uint64_t sharedHandle = 0;

    // Test the condition: outSharedHandle is valid, createNTHandle is false
    auto result = mockWddm->createAllocation(nullptr, gmm.get(), handle, resourceHandle, &sharedHandle, false);

    EXPECT_EQ(STATUS_SUCCESS, result);
    EXPECT_FALSE(mockWddm->createNTHandleCalled);
    EXPECT_NE(0u, handle);
    EXPECT_NE(0u, resourceHandle);
    EXPECT_EQ(0u, sharedHandle); // Should remain 0 since no NT handle was created

    // Cleanup
    EXPECT_TRUE(mockWddm->destroyAllocations(&handle, 1, resourceHandle));
}

TEST_F(WddmCreateAllocationNTHandleTests, givenCreateNTHandleFailsThenAllocationIsDestroyedAndHandlesAreReset) {
    initGmm();

    D3DKMT_HANDLE handle = 0;
    D3DKMT_HANDLE resourceHandle = 0;
    uint64_t sharedHandle = 0;

    // Set up the mock to fail createNTHandle
    mockWddm->shouldCreateNTHandleFail = true;

    // Test the condition: outSharedHandle && createNTHandle (both true) but createNTHandle fails
    auto result = mockWddm->createAllocation(nullptr, gmm.get(), handle, resourceHandle, &sharedHandle, true);

    EXPECT_NE(STATUS_SUCCESS, result);
    EXPECT_TRUE(mockWddm->createNTHandleCalled);
    EXPECT_EQ(0u, handle);         // Should be reset to NULL_HANDLE
    EXPECT_EQ(0u, resourceHandle); // Should be reset to NULL_HANDLE
    // sharedHandle value is not modified on failure in this path
}

TEST_F(WddmCreateAllocationNTHandleTests, givenCreateNTHandleSucceedsThenSharedHandleIsSet) {
    initGmm();

    D3DKMT_HANDLE handle = 0;
    D3DKMT_HANDLE resourceHandle = 0;
    uint64_t sharedHandle = 0;

    // Test successful createNTHandle path
    auto result = mockWddm->createAllocation(nullptr, gmm.get(), handle, resourceHandle, &sharedHandle, true);

    EXPECT_EQ(STATUS_SUCCESS, result);
    EXPECT_TRUE(mockWddm->createNTHandleCalled);
    EXPECT_EQ(mockWddm->lastResourceHandle, resourceHandle);
    EXPECT_NE(0u, handle);
    EXPECT_NE(0u, resourceHandle);
    EXPECT_EQ(0x12345678u, sharedHandle); // Should be set to the mock handle value

    // Cleanup
    EXPECT_TRUE(mockWddm->destroyAllocations(&handle, 1, resourceHandle));
}

namespace {
struct ShareObjectsCapture {
    static NTSTATUS APIENTRY shareObjects(UINT cObjects, const D3DKMT_HANDLE *hObjects,
                                          POBJECT_ATTRIBUTES pObjectAttributes, DWORD dwDesiredAccess,
                                          HANDLE *phSharedNtHandle) {
        callCount++;
        lastObjectCount = cObjects;
        lastResourceHandle = hObjects ? *hObjects : 0u;
        lastDesiredAccess = dwDesiredAccess;
        *phSharedNtHandle = reinterpret_cast<HANDLE>(static_cast<uintptr_t>(0x1234u));
        return returnValue;
    }

    static void reset() {
        callCount = 0u;
        lastObjectCount = 0u;
        lastResourceHandle = 0u;
        lastDesiredAccess = 0u;
        returnValue = STATUS_SUCCESS;
    }

    inline static uint32_t callCount = 0u;
    inline static UINT lastObjectCount = 0u;
    inline static D3DKMT_HANDLE lastResourceHandle = 0u;
    inline static DWORD lastDesiredAccess = 0u;
    inline static NTSTATUS returnValue = STATUS_SUCCESS;
};

constexpr DWORD expectedSharedResourceAccess = 0x000F0001u;
} // namespace

using WddmCreateNTHandleAccessTests = WddmTestWithMockGdiDll;

TEST_F(WddmCreateNTHandleAccessTests, givenResourceHandleWhenCreatingNTHandleThenResourceIsSharedWithReadAndWriteAccess) {
    ShareObjectsCapture::reset();
    VariableBackup<decltype(wddm->getGdi()->shareObjects)> shareObjectsBackup(&wddm->getGdi()->shareObjects,
                                                                              ShareObjectsCapture::shareObjects);

    D3DKMT_HANDLE resourceHandle = 0x40u;
    HANDLE ntHandle = nullptr;

    EXPECT_EQ(STATUS_SUCCESS, wddm->createNTHandle(&resourceHandle, &ntHandle));

    EXPECT_EQ(1u, ShareObjectsCapture::callCount);
    EXPECT_EQ(1u, ShareObjectsCapture::lastObjectCount);
    EXPECT_EQ(resourceHandle, ShareObjectsCapture::lastResourceHandle);
    EXPECT_EQ(expectedSharedResourceAccess, ShareObjectsCapture::lastDesiredAccess);
    EXPECT_EQ(reinterpret_cast<HANDLE>(static_cast<uintptr_t>(0x1234u)), ntHandle);
}

TEST_F(WddmCreateNTHandleAccessTests, givenResourceHandleWhenCreatingNTHandleThenWriteOnlyAccessIsNotRequested) {
    ShareObjectsCapture::reset();
    VariableBackup<decltype(wddm->getGdi()->shareObjects)> shareObjectsBackup(&wddm->getGdi()->shareObjects,
                                                                              ShareObjectsCapture::shareObjects);

    D3DKMT_HANDLE resourceHandle = 0x40u;
    HANDLE ntHandle = nullptr;

    EXPECT_EQ(STATUS_SUCCESS, wddm->createNTHandle(&resourceHandle, &ntHandle));

    EXPECT_NE(static_cast<DWORD>(SHARED_ALLOCATION_WRITE), ShareObjectsCapture::lastDesiredAccess);
    EXPECT_EQ(static_cast<DWORD>(SHARED_ALLOCATION_WRITE),
              ShareObjectsCapture::lastDesiredAccess & static_cast<DWORD>(SHARED_ALLOCATION_WRITE));
    EXPECT_NE(0u, ShareObjectsCapture::lastDesiredAccess & 0x00020000u);
}

TEST_F(WddmCreateNTHandleAccessTests, givenShareObjectsFailureWhenCreatingNTHandleThenStatusIsPropagated) {
    ShareObjectsCapture::reset();
    ShareObjectsCapture::returnValue = STATUS_UNSUCCESSFUL;
    VariableBackup<decltype(wddm->getGdi()->shareObjects)> shareObjectsBackup(&wddm->getGdi()->shareObjects,
                                                                              ShareObjectsCapture::shareObjects);

    D3DKMT_HANDLE resourceHandle = 0x40u;
    HANDLE ntHandle = nullptr;

    EXPECT_EQ(STATUS_UNSUCCESSFUL, wddm->createNTHandle(&resourceHandle, &ntHandle));
    EXPECT_EQ(1u, ShareObjectsCapture::callCount);
    EXPECT_EQ(expectedSharedResourceAccess, ShareObjectsCapture::lastDesiredAccess);
}

TEST(WddmEnginesTest, givenEngineControlWhenCheckingIfEngineIsInitializedThenOsContextInitializationStateIsReturned) {
    EXPECT_FALSE(Wddm::isEngineInitialized(EngineControl{}));

    MockOsContext osContext(0, EngineDescriptorHelper::getDefaultDescriptor());
    EngineControl engine{nullptr, &osContext};
    osContext.contextInitialized = false;
    EXPECT_FALSE(Wddm::isEngineInitialized(engine));

    osContext.contextInitialized = true;
    EXPECT_TRUE(Wddm::isEngineInitialized(engine));
}

TEST(WddmEnginesTest, givenRootDeviceEnvironmentNotOwnedByExecutionEnvironmentWhenGettingRegisteredEnginesThenNullptrIsReturned) {
    MockExecutionEnvironment executionEnvironment;
    RootDeviceEnvironment rootDeviceEnvironment(executionEnvironment);
    WddmMock wddm(rootDeviceEnvironment);
    EXPECT_EQ(nullptr, wddm.getRegisteredEnginesForThisDevice());
}

} // namespace NEO
