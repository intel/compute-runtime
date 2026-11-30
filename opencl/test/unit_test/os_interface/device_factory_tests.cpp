/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/device/device.h"
#include "shared/source/device/device_group_sort_key.h"
#include "shared/source/execution_environment/execution_environment.h"
#include "shared/source/helpers/constants.h"
#include "shared/source/helpers/gfx_core_helper.h"
#include "shared/source/helpers/hw_info.h"
#include "shared/source/os_interface/device_factory.h"
#include "shared/source/os_interface/os_interface.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/helpers/default_hw_info.h"
#include "shared/test/common/helpers/ult_hw_config.h"
#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/mocks/mock_execution_environment.h"
#include "shared/test/common/mocks/mock_io_functions.h"
#include "shared/test/common/mocks/mock_memory_manager.h"
#include "shared/test/common/mocks/ult_device_factory.h"
#include "shared/test/common/test_macros/test.h"

#include "opencl/source/platform/platform.h"
#include "opencl/test/unit_test/mocks/mock_platform.h"

#include "hw_device_id.h"

#include <set>

using namespace NEO;

void setAdapterInfo(const HardwareInfo *hwInfo);

struct DeviceFactoryTest : public ::testing::Test {
  public:
    void SetUp() override {
        const HardwareInfo *hwInfo = defaultHwInfo.get();
        executionEnvironment = platform()->peekExecutionEnvironment();
        setAdapterInfo(hwInfo);
    }

  protected:
    ExecutionEnvironment *executionEnvironment;
};

TEST_F(DeviceFactoryTest, WhenDeviceEnvironemntIsPreparedThenItIsInitializedCorrectly) {
    const HardwareInfo *refHwinfo = defaultHwInfo.get();

    bool success = DeviceFactory::prepareDeviceEnvironments(*executionEnvironment);
    EXPECT_TRUE(success);
    const HardwareInfo *hwInfo = executionEnvironment->rootDeviceEnvironments[0]->getHardwareInfo();
    EXPECT_EQ(refHwinfo->platform.eDisplayCoreFamily, hwInfo->platform.eDisplayCoreFamily);
}

TEST_F(DeviceFactoryTest, WhenOverridingUsingDebugManagerThenOverridesAreAppliedCorrectly) {
    DebugManagerStateRestore stateRestore;

    bool success = DeviceFactory::prepareDeviceEnvironments(*executionEnvironment);
    auto hwInfo = executionEnvironment->rootDeviceEnvironments[0]->getHardwareInfo();
    ASSERT_TRUE(success);
    auto refEnableKmdNotify = hwInfo->capabilityTable.kmdNotifyProperties.enableKmdNotify;
    auto refDelayKmdNotifyMicroseconds = hwInfo->capabilityTable.kmdNotifyProperties.delayKmdNotifyMicroseconds;
    auto refEnableQuickKmdSleep = hwInfo->capabilityTable.kmdNotifyProperties.enableQuickKmdSleep;
    auto refDelayQuickKmdSleepMicroseconds = hwInfo->capabilityTable.kmdNotifyProperties.delayQuickKmdSleepMicroseconds;
    auto refEnableQuickKmdSleepForSporadicWaits = hwInfo->capabilityTable.kmdNotifyProperties.enableQuickKmdSleepForSporadicWaits;
    auto refDelayQuickKmdSleepForSporadicWaitsMicroseconds = hwInfo->capabilityTable.kmdNotifyProperties.delayQuickKmdSleepForSporadicWaitsMicroseconds;
    auto refEnableQuickKmdSleepForDirectSubmission = hwInfo->capabilityTable.kmdNotifyProperties.enableQuickKmdSleepForDirectSubmission;
    auto refDelayQuickKmdSleepForDirectSubmissionMicroseconds = hwInfo->capabilityTable.kmdNotifyProperties.delayQuickKmdSleepForDirectSubmissionMicroseconds;

    debugManager.flags.OverrideEnableKmdNotify.set(!refEnableKmdNotify);
    debugManager.flags.OverrideKmdNotifyDelayMicroseconds.set(static_cast<int32_t>(refDelayKmdNotifyMicroseconds) + 10);

    debugManager.flags.OverrideEnableQuickKmdSleep.set(!refEnableQuickKmdSleep);
    debugManager.flags.OverrideQuickKmdSleepDelayMicroseconds.set(static_cast<int32_t>(refDelayQuickKmdSleepMicroseconds) + 11);

    debugManager.flags.OverrideEnableQuickKmdSleepForSporadicWaits.set(!refEnableQuickKmdSleepForSporadicWaits);
    debugManager.flags.OverrideDelayQuickKmdSleepForSporadicWaitsMicroseconds.set(static_cast<int32_t>(refDelayQuickKmdSleepForSporadicWaitsMicroseconds) + 12);

    debugManager.flags.OverrideEnableQuickKmdSleepForDirectSubmission.set(!refEnableQuickKmdSleepForDirectSubmission);
    debugManager.flags.OverrideDelayQuickKmdSleepForDirectSubmissionMicroseconds.set(static_cast<int32_t>(refDelayQuickKmdSleepForDirectSubmissionMicroseconds) + 15);

    platformsImpl->clear();
    executionEnvironment = constructPlatform()->peekExecutionEnvironment();
    success = DeviceFactory::prepareDeviceEnvironments(*executionEnvironment);
    ASSERT_TRUE(success);
    hwInfo = executionEnvironment->rootDeviceEnvironments[0]->getHardwareInfo();

    EXPECT_EQ(!refEnableKmdNotify, hwInfo->capabilityTable.kmdNotifyProperties.enableKmdNotify);
    EXPECT_EQ(refDelayKmdNotifyMicroseconds + 10, hwInfo->capabilityTable.kmdNotifyProperties.delayKmdNotifyMicroseconds);

    EXPECT_EQ(!refEnableQuickKmdSleep, hwInfo->capabilityTable.kmdNotifyProperties.enableQuickKmdSleep);
    EXPECT_EQ(refDelayQuickKmdSleepMicroseconds + 11, hwInfo->capabilityTable.kmdNotifyProperties.delayQuickKmdSleepMicroseconds);

    EXPECT_EQ(!refEnableQuickKmdSleepForSporadicWaits,
              hwInfo->capabilityTable.kmdNotifyProperties.enableQuickKmdSleepForSporadicWaits);
    EXPECT_EQ(refDelayQuickKmdSleepForSporadicWaitsMicroseconds + 12,
              hwInfo->capabilityTable.kmdNotifyProperties.delayQuickKmdSleepForSporadicWaitsMicroseconds);

    EXPECT_EQ(!refEnableQuickKmdSleepForDirectSubmission,
              hwInfo->capabilityTable.kmdNotifyProperties.enableQuickKmdSleepForDirectSubmission);
    EXPECT_EQ(refDelayQuickKmdSleepForDirectSubmissionMicroseconds + 15,
              hwInfo->capabilityTable.kmdNotifyProperties.delayQuickKmdSleepForDirectSubmissionMicroseconds);
}

TEST_F(DeviceFactoryTest, givenDebugFlagSetWhenCreatingDevicesThenForceImagesSupport) {
    DebugManagerStateRestore stateRestore;

    for (int32_t flag : {0, 1}) {
        debugManager.flags.ForceImagesSupport.set(flag);

        MockExecutionEnvironment mockExecutionEnvironment(defaultHwInfo.get());

        auto success = DeviceFactory::prepareDeviceEnvironments(mockExecutionEnvironment);
        ASSERT_TRUE(success);
        auto hwInfo = mockExecutionEnvironment.rootDeviceEnvironments[0]->getHardwareInfo();

        EXPECT_EQ(!!flag, hwInfo->capabilityTable.supportsImages);
    }
}

TEST_F(DeviceFactoryTest, givenZeAffinityMaskSetWhenCreateDevicesThenProperNumberOfDevicesIsReturned) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ZE_FLAT_DEVICE_HIERARCHY.set("COMPOSITE");
    debugManager.flags.CreateMultipleRootDevices.set(5);
    debugManager.flags.CreateMultipleSubDevices.set(4);
    debugManager.flags.ZE_AFFINITY_MASK.set("1.0,2.3,2.1,1.3,0,2.0,4.0,4.2,4.3,4.1");
    VariableBackup<UltHwConfig> backup(&ultHwConfig);
    ultHwConfig.useMockedPrepareDeviceEnvironmentsFunc = false;

    auto devices = DeviceFactory::createDevices(*executionEnvironment);

    EXPECT_EQ(devices.size(), 4u);
    EXPECT_EQ(devices[0]->getNumSubDevices(), 4u);
    EXPECT_EQ(devices[1]->getNumSubDevices(), 2u);
    EXPECT_EQ(devices[2]->getNumSubDevices(), 3u);
    EXPECT_EQ(devices[3]->getNumSubDevices(), 4u);
}

TEST_F(DeviceFactoryTest, givenZeAffinityMaskSetToGreaterRootDeviceThanAvailableWhenCreateDevicesThenProperNumberOfDevicesIsReturned) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ZE_FLAT_DEVICE_HIERARCHY.set("COMPOSITE");
    debugManager.flags.CreateMultipleRootDevices.set(2);
    debugManager.flags.CreateMultipleSubDevices.set(4);
    debugManager.flags.ZE_AFFINITY_MASK.set("0,92,1.1");
    VariableBackup<UltHwConfig> backup(&ultHwConfig);
    ultHwConfig.useMockedPrepareDeviceEnvironmentsFunc = false;

    auto devices = DeviceFactory::createDevices(*executionEnvironment);

    EXPECT_EQ(devices.size(), 2u);
    EXPECT_EQ(devices[0]->getNumSubDevices(), 4u);
    EXPECT_EQ(devices[0]->getNumGenericSubDevices(), 4u);
    EXPECT_EQ(devices[1]->getNumGenericSubDevices(), 0u);
}

TEST_F(DeviceFactoryTest, givenZeAffinityMaskSetToGreaterSubDeviceThanAvailableWhenCreateDevicesThenProperNumberOfDevicesIsReturned) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ZE_FLAT_DEVICE_HIERARCHY.set("COMPOSITE");
    debugManager.flags.CreateMultipleRootDevices.set(2);
    debugManager.flags.CreateMultipleSubDevices.set(4);
    debugManager.flags.ZE_AFFINITY_MASK.set("0,1.54");
    VariableBackup<UltHwConfig> backup(&ultHwConfig);
    ultHwConfig.useMockedPrepareDeviceEnvironmentsFunc = false;

    auto devices = DeviceFactory::createDevices(*executionEnvironment);

    EXPECT_EQ(devices.size(), 1u);
    EXPECT_EQ(devices[0]->getNumSubDevices(), 4u);
}

TEST_F(DeviceFactoryTest, givenZeAffinityMaskSetToRootDevicesOnlyWhenCreateDevicesThenProperNumberOfDevicesIsReturned) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ZE_FLAT_DEVICE_HIERARCHY.set("COMPOSITE");
    debugManager.flags.CreateMultipleRootDevices.set(2);
    debugManager.flags.CreateMultipleSubDevices.set(4);
    debugManager.flags.ZE_AFFINITY_MASK.set("0,1");
    VariableBackup<UltHwConfig> backup(&ultHwConfig);
    ultHwConfig.useMockedPrepareDeviceEnvironmentsFunc = false;

    auto devices = DeviceFactory::createDevices(*executionEnvironment);

    EXPECT_EQ(devices.size(), 2u);
    EXPECT_EQ(devices[0]->getNumSubDevices(), 4u);
    EXPECT_EQ(devices[1]->getNumSubDevices(), 4u);
}

TEST_F(DeviceFactoryTest, WhenOverridingEngineTypeThenDebugEngineIsReported) {
    DebugManagerStateRestore dbgRestorer;
    int32_t debugEngineType = 2;
    debugManager.flags.NodeOrdinal.set(debugEngineType);

    bool success = DeviceFactory::prepareDeviceEnvironments(*executionEnvironment);
    ASSERT_TRUE(success);
    auto hwInfo = executionEnvironment->rootDeviceEnvironments[0]->getHardwareInfo();

    int32_t actualEngineType = static_cast<int32_t>(hwInfo->capabilityTable.defaultEngineType);
    EXPECT_EQ(debugEngineType, actualEngineType);
}

TEST_F(DeviceFactoryTest, givenPointerToHwInfoWhenGetDevicedCalledThenRequiedSurfaceSizeIsSettedProperly) {
    bool success = DeviceFactory::prepareDeviceEnvironments(*executionEnvironment);
    ASSERT_TRUE(success);
    auto &rootDeviceEnvironment = executionEnvironment->rootDeviceEnvironments[0];
    auto hwInfo = rootDeviceEnvironment->getHardwareInfo();

    auto expextedSize = static_cast<size_t>(hwInfo->gtSystemInfo.CsrSizeInMb * MemoryConstants::megaByte);
    EXPECT_EQ(expextedSize, hwInfo->capabilityTable.requiredPreemptionSurfaceSize);
}

TEST_F(DeviceFactoryTest, givenCreateMultipleRootDevicesDebugFlagWhenPrepareDeviceEnvironmentsIsCalledThenNumberOfReturnedDevicesIsEqualToDebugVariable) {
    DebugManagerStateRestore stateRestore;
    auto requiredDeviceCount = 2u;
    debugManager.flags.CreateMultipleRootDevices.set(requiredDeviceCount);

    bool success = DeviceFactory::prepareDeviceEnvironments(*executionEnvironment);

    ASSERT_TRUE(success);
    EXPECT_EQ(requiredDeviceCount, executionEnvironment->rootDeviceEnvironments.size());
}

TEST_F(DeviceFactoryTest, whenPrepareDeviceEnvironmentsIsCalledThenAllRootDeviceEnvironmentMembersAreInitialized) {
    DebugManagerStateRestore stateRestore;
    auto requiredDeviceCount = 2u;
    debugManager.flags.CreateMultipleRootDevices.set(requiredDeviceCount);

    MockExecutionEnvironment executionEnvironment(defaultHwInfo.get(), true, requiredDeviceCount);

    bool success = DeviceFactory::prepareDeviceEnvironments(executionEnvironment);
    ASSERT_TRUE(success);

    std::set<MemoryOperationsHandler *> memoryOperationHandlers;
    std::set<OSInterface *> osInterfaces;
    for (auto rootDeviceIndex = 0u; rootDeviceIndex < requiredDeviceCount; rootDeviceIndex++) {
        auto rootDeviceEnvironment = static_cast<MockRootDeviceEnvironment *>(executionEnvironment.rootDeviceEnvironments[rootDeviceIndex].get());

        auto memoryOperationInterface = rootDeviceEnvironment->memoryOperationsInterface.get();
        EXPECT_NE(nullptr, memoryOperationInterface);
        EXPECT_FALSE(memoryOperationHandlers.contains(memoryOperationInterface));
        memoryOperationHandlers.insert(memoryOperationInterface);

        auto osInterface = rootDeviceEnvironment->osInterface.get();
        EXPECT_NE(nullptr, osInterface);
        EXPECT_FALSE(osInterfaces.contains(osInterface));
        osInterfaces.insert(osInterface);
    }
}

TEST_F(DeviceFactoryTest, givenInvalidHwConfigStringWhenPreparingDeviceEnvironmentsForProductFamilyOverrideThenFalseIsReturned) {
    DebugManagerStateRestore stateRestore;
    debugManager.flags.HardwareInfoOverride.set("1x3");

    MockExecutionEnvironment executionEnvironment(defaultHwInfo.get());

    bool success = DeviceFactory::prepareDeviceEnvironmentsForProductFamilyOverride(executionEnvironment);
    EXPECT_FALSE(success);
}

TEST_F(DeviceFactoryTest, givenPrepareDeviceEnvironmentsCallWhenItIsDoneThenOsInterfaceIsAllocated) {
    bool success = DeviceFactory::prepareDeviceEnvironments(*executionEnvironment);
    EXPECT_TRUE(success);
    EXPECT_NE(nullptr, executionEnvironment->rootDeviceEnvironments[0]->osInterface);
}

TEST(DeviceFactory, givenCreateMultipleRootDevicesWhenCreateDevicesIsCalledThenVectorReturnedWouldContainDevicesInTheSameOrder) {
    uint32_t numRootDevices = 8u;
    NEO::HardwareInfo hwInfo[8];
    auto executionEnvironment = new NEO::ExecutionEnvironment();
    executionEnvironment->prepareRootDeviceEnvironments(numRootDevices);
    for (auto i = 0u; i < executionEnvironment->rootDeviceEnvironments.size(); i++) {
        hwInfo[i] = *NEO::defaultHwInfo.get();
        executionEnvironment->rootDeviceEnvironments[i]->setHwInfoAndInitHelpers(&hwInfo[i]);
        executionEnvironment->rootDeviceEnvironments[i]->initGmm();
    }
    executionEnvironment->rootDeviceEnvironments[0]->getMutableHardwareInfo()->capabilityTable.isIntegratedDevice = true;
    executionEnvironment->rootDeviceEnvironments[1]->getMutableHardwareInfo()->capabilityTable.isIntegratedDevice = true;
    executionEnvironment->rootDeviceEnvironments[2]->getMutableHardwareInfo()->capabilityTable.isIntegratedDevice = true;
    executionEnvironment->rootDeviceEnvironments[3]->getMutableHardwareInfo()->capabilityTable.isIntegratedDevice = false;
    executionEnvironment->rootDeviceEnvironments[4]->getMutableHardwareInfo()->capabilityTable.isIntegratedDevice = false;
    executionEnvironment->rootDeviceEnvironments[5]->getMutableHardwareInfo()->capabilityTable.isIntegratedDevice = true;
    executionEnvironment->rootDeviceEnvironments[6]->getMutableHardwareInfo()->capabilityTable.isIntegratedDevice = true;
    executionEnvironment->rootDeviceEnvironments[7]->getMutableHardwareInfo()->capabilityTable.isIntegratedDevice = false;
    auto devices = DeviceFactory::createDevices(*executionEnvironment);
    for (auto iterator = 0u; iterator < 8; iterator++) {
        EXPECT_EQ(iterator, devices[iterator]->getRootDeviceIndex());
    }
}

namespace {
std::vector<uint32_t> leoTestCreatedRootDeviceIndices;
} // namespace

struct DeviceFactoryLeoTest : public ::testing::Test {
    void SetUp() override {
        debugManager.flags.EnableLEO.set(-1);
        ultHwConfig.leoDetectionEnabled = true;
        std::vector<uint32_t>{}.swap(leoTestCreatedRootDeviceIndices);
        DeviceFactory::createRootDeviceFunc = [](ExecutionEnvironment &, uint32_t rootDeviceIndex) -> std::unique_ptr<Device> {
            leoTestCreatedRootDeviceIndices.push_back(rootDeviceIndex);
            return nullptr;
        };
    }

    void TearDown() override {
        std::vector<uint32_t>{}.swap(leoTestCreatedRootDeviceIndices);
    }

    MockExecutionEnvironment &prepareEnvWithLeoSupport(const std::vector<bool> &leoSupportPerRootDevice) {
        executionEnvironment = std::make_unique<MockExecutionEnvironment>(defaultHwInfo.get(), true, static_cast<uint32_t>(leoSupportPerRootDevice.size()));
        for (size_t i = 0; i < leoSupportPerRootDevice.size(); i++) {
            executionEnvironment->rootDeviceEnvironments[i]->getMutableHardwareInfo()->caps.leoSupported = leoSupportPerRootDevice[i];
        }
        return *executionEnvironment;
    }

    DebugManagerStateRestore restorer;
    VariableBackup<UltHwConfig> ultHwConfigBackup{&ultHwConfig};
    VariableBackup<decltype(DeviceFactory::createRootDeviceFunc)> createRootDeviceFuncBackup{&DeviceFactory::createRootDeviceFunc};
    std::unique_ptr<MockExecutionEnvironment> executionEnvironment;
};

TEST_F(DeviceFactoryLeoTest, givenAffinityMaskSelectingNativeDeviceThenItSurvivesAndNoLeoKeyIsRecorded) {
    debugManager.flags.ZE_AFFINITY_MASK.set("1");
    auto &executionEnvironment = prepareEnvWithLeoSupport({true, false});

    executionEnvironment.parseAffinityMask();
    dropLeoRootDeviceEnvironments(executionEnvironment);

    EXPECT_EQ(1u, executionEnvironment.rootDeviceEnvironments.size());
    EXPECT_TRUE(executionEnvironment.getLeoPlatformKeys().empty());
}

TEST_F(DeviceFactoryLeoTest, givenAffinityMaskSelectingLeoDeviceThenOnlyItsKeyIsRecordedAndNoNativeDeviceSurvives) {
    debugManager.flags.ZE_AFFINITY_MASK.set("1");
    auto &executionEnvironment = prepareEnvWithLeoSupport({false, true});

    executionEnvironment.parseAffinityMask();
    dropLeoRootDeviceEnvironments(executionEnvironment);

    EXPECT_TRUE(executionEnvironment.rootDeviceEnvironments.empty());
    EXPECT_EQ(1u, executionEnvironment.getLeoPlatformKeys().size());
}

TEST_F(DeviceFactoryLeoTest, givenNoAffinityMaskThenLeoDevicesAreDroppedAndTheirKeysRecorded) {
    auto &executionEnvironment = prepareEnvWithLeoSupport({true, false});

    executionEnvironment.parseAffinityMask();
    dropLeoRootDeviceEnvironments(executionEnvironment);

    EXPECT_EQ(1u, executionEnvironment.rootDeviceEnvironments.size());
    EXPECT_EQ(1u, executionEnvironment.getLeoPlatformKeys().size());
}

TEST_F(DeviceFactoryLeoTest, givenOpenClApiAndAutoEnableLeoWhenProductSupportsLeoThenNoNativeDeviceIsCreatedAndDetectionIsReported) {
    auto &executionEnvironment = prepareEnvWithLeoSupport({true});
    DeviceFactory::createDevices(executionEnvironment);
    EXPECT_FALSE(executionEnvironment.getLeoPlatformKeys().empty());
    EXPECT_TRUE(leoTestCreatedRootDeviceIndices.empty());
}

TEST_F(DeviceFactoryLeoTest, givenOpenClApiAndAutoEnableLeoWhenProductDoesNotSupportLeoThenNativeDeviceIsCreated) {
    auto &executionEnvironment = prepareEnvWithLeoSupport({false});
    DeviceFactory::createDevices(executionEnvironment);
    EXPECT_TRUE(executionEnvironment.getLeoPlatformKeys().empty());
    EXPECT_EQ(std::vector<uint32_t>{0u}, leoTestCreatedRootDeviceIndices);
}

TEST_F(DeviceFactoryLeoTest, givenMixedRootDevicesWhenOnlySomeSupportLeoThenOnlyTheRestAreCreatedNatively) {
    auto &executionEnvironment = prepareEnvWithLeoSupport({false, true, false});
    DeviceFactory::createDevices(executionEnvironment);
    EXPECT_FALSE(executionEnvironment.getLeoPlatformKeys().empty());
    const std::vector<uint32_t> expected{0u, 2u};
    EXPECT_EQ(expected, leoTestCreatedRootDeviceIndices);
}

TEST_F(DeviceFactoryLeoTest, givenLeoForcedOffWhenProductSupportsLeoThenNativeDeviceIsStillCreated) {
    debugManager.flags.EnableLEO.set(0);
    auto &executionEnvironment = prepareEnvWithLeoSupport({true});
    DeviceFactory::createDevices(executionEnvironment);
    EXPECT_TRUE(executionEnvironment.getLeoPlatformKeys().empty());
    EXPECT_EQ(std::vector<uint32_t>{0u}, leoTestCreatedRootDeviceIndices);
}

TEST_F(DeviceFactoryLeoTest, givenLeoForcedOnWhenProductSupportsLeoThenDetectionIsNotReported) {
    debugManager.flags.EnableLEO.set(1);
    auto &executionEnvironment = prepareEnvWithLeoSupport({true});
    DeviceFactory::createDevices(executionEnvironment);
    EXPECT_TRUE(executionEnvironment.getLeoPlatformKeys().empty());
}

TEST_F(DeviceFactoryLeoTest, givenLeoDetectionDisabledWhenProductSupportsLeoThenNativeDeviceIsCreated) {
    ultHwConfig.leoDetectionEnabled = false;
    auto &executionEnvironment = prepareEnvWithLeoSupport({true});
    DeviceFactory::createDevices(executionEnvironment);
    EXPECT_TRUE(executionEnvironment.getLeoPlatformKeys().empty());
    EXPECT_EQ(std::vector<uint32_t>{0u}, leoTestCreatedRootDeviceIndices);
}

TEST_F(DeviceFactoryLeoTest, givenProductFamilyOverrideWhenPreparingDeviceEnvironmentsThenLeoDetectionMatchesProductCaps) {
    debugManager.flags.OverrideHwIpVersion.set(defaultHwInfo->ipVersion.value);
    ExecutionEnvironment executionEnvironment{};

    bool success = DeviceFactory::prepareDeviceEnvironmentsForProductFamilyOverride(executionEnvironment);

    const bool leoSupported = defaultHwInfo->caps.leoSupported;
    EXPECT_NE(leoSupported, success);
    EXPECT_EQ(leoSupported, !executionEnvironment.getLeoPlatformKeys().empty());
}

TEST(DeviceFactory, givenHwModeSelectedWhenIsHwModeSelectedIsCalledThenTrueIsReturned) {
    DebugManagerStateRestore stateRestore;
    constexpr int32_t hwModes[] = {-1, static_cast<int32_t>(CommandStreamReceiverType::hardware), static_cast<int32_t>(CommandStreamReceiverType::hardwareWithAub)};
    for (const auto &hwMode : hwModes) {
        debugManager.flags.SetCommandStreamReceiver.set(static_cast<int32_t>(hwMode));
        EXPECT_TRUE(DeviceFactory::isHwModeSelected());
    }
}

TEST(DeviceFactory, givenNonHwModeSelectedWhenIsHwModeSelectedIsCalledThenFalseIsReturned) {
    DebugManagerStateRestore stateRestore;
    constexpr CommandStreamReceiverType nonHwModes[] = {CommandStreamReceiverType::aub, CommandStreamReceiverType::tbx, CommandStreamReceiverType::tbxWithAub, CommandStreamReceiverType::nullAub};
    for (const auto &nonHwMode : nonHwModes) {
        debugManager.flags.SetCommandStreamReceiver.set(static_cast<int32_t>(nonHwMode));
        EXPECT_FALSE(DeviceFactory::isHwModeSelected());
    }
}

TEST(DiscoverDevices, whenDiscoverDevicesAndFilterDifferentFromTheExistingDeviceThenReturnNullptr) {
    DebugManagerStateRestore stateRestore;
    debugManager.flags.FilterDeviceId.set("invalid");
    debugManager.flags.FilterBdfPath.set("invalid");
    ExecutionEnvironment executionEnvironment;
    auto hwDeviceIds = OSInterface::discoverDevices(executionEnvironment);
    EXPECT_TRUE(hwDeviceIds.empty());
}

TEST(DiscoverDevices, whenDiscoverDevicesAndFilterDifferentFromTheExistingDeviceThenPrepareDeviceEnvironmentsReturnsFalse) {
    DebugManagerStateRestore stateRestore;
    debugManager.flags.FilterDeviceId.set("invalid");
    debugManager.flags.FilterBdfPath.set("invalid");
    ExecutionEnvironment executionEnvironment;

    auto result = DeviceFactory::prepareDeviceEnvironments(executionEnvironment);
    EXPECT_FALSE(result);
}

using UltDeviceFactoryTest = DeviceFactoryTest;

TEST_F(UltDeviceFactoryTest, givenExecutionEnvironmentWhenCreatingUltDeviceFactoryThenMockMemoryManagerIsAllocated) {
    executionEnvironment->rootDeviceEnvironments.clear();
    executionEnvironment->memoryManager.reset();
    UltDeviceFactory ultDeviceFactory{2, 0, *executionEnvironment};

    EXPECT_EQ(2u, executionEnvironment->rootDeviceEnvironments.size());
    EXPECT_NE(nullptr, executionEnvironment->memoryManager.get());
    EXPECT_EQ(true, executionEnvironment->memoryManager->isInitialized());
}
