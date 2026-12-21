/*
 * Copyright (C) 2021-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/device/device.h"
#include "shared/source/gmm_helper/gmm.h"
#include "shared/source/helpers/api_specific_config.h"
#include "shared/source/helpers/array_count.h"
#include "shared/source/helpers/compiler_product_helper.h"
#include "shared/source/helpers/gfx_core_helper.h"
#include "shared/source/helpers/queue_priority.h"
#include "shared/source/helpers/ray_tracing_helper.h"
#include "shared/source/memory_manager/allocations_list.h"
#include "shared/source/memory_manager/gfx_partition.h"
#include "shared/source/memory_manager/unified_memory_pooling.h"
#include "shared/source/os_interface/device_factory.h"
#include "shared/source/os_interface/driver_info.h"
#include "shared/source/os_interface/os_context.h"
#include "shared/source/os_interface/os_interface.h"
#include "shared/source/release_helpers/release_helper/release_helper.h"
#include "shared/source/unified_memory/usm_memory_support.h"
#include "shared/test/common/cmd_parse/hw_parse.h"
#include "shared/test/common/compiler_interface/spirv_extensions_yaml_igc_sample.h"
#include "shared/test/common/fixtures/device_fixture.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/helpers/default_hw_info.h"
#include "shared/test/common/helpers/gtest_helpers.h"
#include "shared/test/common/helpers/raii_gfx_core_helper.h"
#include "shared/test/common/helpers/raii_product_helper.h"
#include "shared/test/common/helpers/stream_capture.h"
#include "shared/test/common/helpers/ult_hw_config.h"
#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/libult/ult_command_stream_receiver.h"
#include "shared/test/common/mocks/mock_allocation_properties.h"
#include "shared/test/common/mocks/mock_allocations_list.h"
#include "shared/test/common/mocks/mock_builtins.h"
#include "shared/test/common/mocks/mock_compiler_interface.h"
#include "shared/test/common/mocks/mock_compilers.h"
#include "shared/test/common/mocks/mock_device.h"
#include "shared/test/common/mocks/mock_driver_model.h"
#include "shared/test/common/mocks/mock_gfx_core_helper.h"
#include "shared/test/common/mocks/mock_io_functions.h"
#include "shared/test/common/mocks/mock_memory_manager.h"
#include "shared/test/common/mocks/mock_os_interface.h"
#include "shared/test/common/mocks/mock_ostime.h"
#include "shared/test/common/mocks/mock_product_helper.h"
#include "shared/test/common/mocks/mock_release_helper.h"
#include "shared/test/common/mocks/mock_sub_device.h"
#include "shared/test/common/mocks/mock_usm_memory_pool.h"
#include "shared/test/common/mocks/ult_device_factory.h"
#include "shared/test/common/test_macros/hw_test.h"
#include "shared/test/common/test_macros/test.h"

#include "spirv/unified1/spirv.hpp"

#include <algorithm>
#include <set>

using namespace NEO;
extern ApiSpecificConfig::ApiType apiTypeForUlts;
namespace NEO {
extern bool isDeviceUsmPoolingEnabledForUlts;
extern ApiSpecificConfig::ApiType apiTypeForUlts;
} // namespace NEO

TEST(DeviceBlitterTest, whenBlitterOperationsSupportIsDisabledThenNoInternalCopyEngineIsReturned) {
    VariableBackup<HardwareInfo> backupHwInfo(defaultHwInfo.get());
    defaultHwInfo->capabilityTable.blitterOperationsSupported = false;

    UltDeviceFactory factory{1, 0};
    EXPECT_EQ(nullptr, factory.rootDevices[0]->getInternalCopyEngine());
}

TEST(DeviceBlitterTest, givenForceBCSForInternalCopyEngineToIndexZeroWhenGetInternalCopyEngineIsCalledThenInternalMainCopyEngineIsReturned) {
    DebugManagerStateRestore dbgRestorer;
    debugManager.flags.ExperimentalUseSecondaryContextForInternalEngine.set(0);
    debugManager.flags.ForceBCSForInternalCopyEngine.set(0);

    VariableBackup<HardwareInfo> backupHwInfo(defaultHwInfo.get());
    defaultHwInfo->capabilityTable.blitterOperationsSupported = true;

    UltDeviceFactory factory{1, 0};
    factory.rootDevices[0]->createEngine({aub_stream::EngineType::ENGINE_BCS, EngineUsage::internal});
    auto engine = factory.rootDevices[0]->getInternalCopyEngine();
    ASSERT_NE(nullptr, engine);

    EXPECT_EQ(aub_stream::EngineType::ENGINE_BCS, engine->getEngineType());
    EXPECT_EQ(EngineUsage::internal, engine->getEngineUsage());
}

TEST(DeviceBlitterTest, givenForceBCSForInternalCopyEngineToIndexOneWhenGetInternalLinkCopyEngineIsCalledThenInternalLinkCopyEngineOneIsReturned) {
    DebugManagerStateRestore dbgRestorer;
    debugManager.flags.ForceBCSForInternalCopyEngine.set(1);

    VariableBackup<HardwareInfo> backupHwInfo(defaultHwInfo.get());
    defaultHwInfo->capabilityTable.blitterOperationsSupported = true;

    UltDeviceFactory factory{1, 0};
    factory.rootDevices[0]->createEngine({aub_stream::EngineType::ENGINE_BCS1, EngineUsage::internal});
    auto engine = factory.rootDevices[0]->getInternalCopyEngine();
    ASSERT_NE(nullptr, engine);

    EXPECT_EQ(aub_stream::EngineType::ENGINE_BCS1, engine->getEngineType());
    EXPECT_EQ(EngineUsage::internal, engine->getEngineUsage());
}

using InternalLinkCopyEngineTest = ::testing::Test;

HWTEST2_F(InternalLinkCopyEngineTest, givenInternalBcsEnginePreferredWhenGetInternalLinkCopyEngineIsCalledThenInternalCopyEngineIsReturned, IsAtLeastXeCore) {
    DebugManagerStateRestore dbgRestorer;
    debugManager.flags.ExperimentalUseSecondaryContextForInternalEngine.set(0);
    debugManager.flags.ForceBcsEngineIndex.set(0);
    debugManager.flags.PreferInternalBcsEngine.set(1);

    VariableBackup<HardwareInfo> backupHwInfo(defaultHwInfo.get());
    defaultHwInfo->capabilityTable.blitterOperationsSupported = true;

    UltDeviceFactory factory{1, 0};
    factory.rootDevices[0]->createEngine({aub_stream::EngineType::ENGINE_BCS, EngineUsage::internal});
    auto engine = factory.rootDevices[0]->getInternalLinkCopyEngine();
    ASSERT_NE(nullptr, engine);

    EXPECT_EQ(aub_stream::EngineType::ENGINE_BCS, engine->getEngineType());
    EXPECT_EQ(EngineUsage::internal, engine->getEngineUsage());
}

HWTEST2_F(InternalLinkCopyEngineTest, givenInternalBcsEngineNotPreferredWhenGetInternalLinkCopyEngineIsCalledThenRegularCopyEngineIsReturned, IsAtLeastXeCore) {
    DebugManagerStateRestore dbgRestorer;
    debugManager.flags.ForceBcsEngineIndex.set(0);
    debugManager.flags.PreferInternalBcsEngine.set(0);

    VariableBackup<HardwareInfo> backupHwInfo(defaultHwInfo.get());
    defaultHwInfo->capabilityTable.blitterOperationsSupported = true;

    UltDeviceFactory factory{1, 0};
    factory.rootDevices[0]->createEngine({aub_stream::EngineType::ENGINE_BCS, EngineUsage::regular});
    auto engine = factory.rootDevices[0]->getInternalLinkCopyEngine();
    ASSERT_NE(nullptr, engine);

    EXPECT_EQ(aub_stream::EngineType::ENGINE_BCS, engine->getEngineType());
    EXPECT_EQ(EngineUsage::regular, engine->getEngineUsage());
}

TEST(DeviceBlitterTest, givenBlitterOperationsDisabledWhenCreatingBlitterEngineThenAbort) {
    VariableBackup<HardwareInfo> backupHwInfo(defaultHwInfo.get());
    defaultHwInfo->capabilityTable.blitterOperationsSupported = false;

    UltDeviceFactory factory{1, 0};
    EXPECT_THROW(factory.rootDevices[0]->createEngine({aub_stream::EngineType::ENGINE_BCS, EngineUsage::regular}), std::runtime_error);
    EXPECT_THROW(factory.rootDevices[0]->createEngine({aub_stream::EngineType::ENGINE_BCS, EngineUsage::cooperative}), std::runtime_error);
    EXPECT_THROW(factory.rootDevices[0]->createEngine({aub_stream::EngineType::ENGINE_BCS, EngineUsage::internal}), std::runtime_error);
    EXPECT_THROW(factory.rootDevices[0]->createEngine({aub_stream::EngineType::ENGINE_BCS, EngineUsage::lowPriority}), std::runtime_error);
}

struct DeferredImmediateCmdListDeviceTest : public ::testing::Test {
    void SetUp() override {
        debugManager.flags.CreateMultipleSubDevices.set(2);
        debugManager.flags.ContextGroupSize.set(4);
        executionEnvironment = std::make_unique<MockExecutionEnvironment>();
        executionEnvironment->incRefInternal();
        executionEnvironment->initializeMemoryManager();
    }

    void createRootDevice(bool isWddmOnLinux, bool secondaryContextsSupported) {
        debugManager.flags.ContextGroupSize.set(secondaryContextsSupported ? 4 : 0);
        static_cast<MockRootDeviceEnvironment *>(executionEnvironment->rootDeviceEnvironments[0].get())->isWddmOnLinuxEnable = isWddmOnLinux;
        device.reset(Device::create<RootDevice>(executionEnvironment.get(), 0u));
        ASSERT_NE(nullptr, device);
        ASSERT_EQ(2u, device->getNumSubDevices());
    }

    void expectDeferredImmediateCmdListEnabled(bool expectedEnabled) {
        EXPECT_EQ(expectedEnabled, device->isDeferredImmediateCmdListEnabled());
        for (uint32_t subDeviceIndex = 0; subDeviceIndex < device->getNumSubDevices(); subDeviceIndex++) {
            EXPECT_EQ(expectedEnabled, device->getSubDevice(subDeviceIndex)->isDeferredImmediateCmdListEnabled());
        }
    }

    DebugManagerStateRestore restorer;
    std::unique_ptr<MockExecutionEnvironment> executionEnvironment;
    std::unique_ptr<Device> device;
};

TEST_F(DeferredImmediateCmdListDeviceTest, givenWddmOnLinuxWhenRootDeviceIsCreatedThenDeferredImmediateCmdListIsDisabledForRootAndSubDevices) {
    createRootDevice(true, true);
    expectDeferredImmediateCmdListEnabled(false);
}

TEST_F(DeferredImmediateCmdListDeviceTest, givenNoWddmOnLinuxAndSecondaryContextsSupportedWhenRootDeviceIsCreatedThenDeferredImmediateCmdListIsEnabledForRootAndSubDevices) {
    createRootDevice(false, true);
    expectDeferredImmediateCmdListEnabled(true);
}

TEST_F(DeferredImmediateCmdListDeviceTest, givenSecondaryContextsNotSupportedWhenRootDeviceIsCreatedThenDeferredImmediateCmdListIsDisabledForRootAndSubDevices) {
    createRootDevice(false, false);
    expectDeferredImmediateCmdListEnabled(false);
}

TEST(Device, givenNoDebuggerWhenGettingDebuggerThenNullptrIsReturned) {
    auto device = std::unique_ptr<Device>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(defaultHwInfo.get()));

    EXPECT_EQ(nullptr, device->getDebugger());
    EXPECT_EQ(nullptr, device->getL0Debugger());
}

struct DeviceWithDisabledL0DebuggerTests : public DeviceFixture, public ::testing::Test {
    void SetUp() override {
        debugManager.flags.DisableSupportForL0Debugger.set(true);
        DeviceFixture::setUp();
    }

    void TearDown() override {
        DeviceFixture::tearDown();
    }
    DebugManagerStateRestore dbgRestorer;
};

TEST_F(DeviceWithDisabledL0DebuggerTests, givenSetFlagDisableSupportForL0DebuggerWhenCreateDeviceThenCapabilityL0DebuggerSupportedIsDisabled) {
    EXPECT_FALSE(pDevice->getHardwareInfo().capabilityTable.l0DebuggerSupported);
}

TEST(Device, givenDeviceWithSharedSystemUsmAccessCapabilitiesThenQueryFunctionReturnsTrue) {
    auto hwInfo = *defaultHwInfo;
    hwInfo.capabilityTable.sharedSystemMemCapabilities = (UnifiedSharedMemoryFlags::access | UnifiedSharedMemoryFlags::atomicAccess | UnifiedSharedMemoryFlags::concurrentAccess | UnifiedSharedMemoryFlags::concurrentAtomicAccess);
    EXPECT_TRUE(Device::areSharedSystemAllocationsAllowed(hwInfo));
}

TEST(Device, givenDeviceWithDebugFlagForPageFaultsDisabledThenSharedSystemAllocationsAllowedFunctionReturnsFalse) {
    DebugManagerStateRestore dbgRestorer;
    debugManager.flags.EnableRecoverablePageFaults.set(0);
    auto hwInfo = *defaultHwInfo;
    hwInfo.capabilityTable.sharedSystemMemCapabilities = (UnifiedSharedMemoryFlags::access | UnifiedSharedMemoryFlags::atomicAccess | UnifiedSharedMemoryFlags::concurrentAccess | UnifiedSharedMemoryFlags::concurrentAtomicAccess);
    EXPECT_FALSE(Device::areSharedSystemAllocationsAllowed(hwInfo));
}

TEST(Device, givenDeviceWithDebugFlagForSharedSystemUsmDisabledThenSharedSystemAllocationsAllowedFunctionReturnsFalse) {
    DebugManagerStateRestore dbgRestorer;
    debugManager.flags.EnableSharedSystemUsmSupport.set(0);
    auto hwInfo = *defaultHwInfo;
    hwInfo.capabilityTable.sharedSystemMemCapabilities = (UnifiedSharedMemoryFlags::access | UnifiedSharedMemoryFlags::atomicAccess | UnifiedSharedMemoryFlags::concurrentAccess | UnifiedSharedMemoryFlags::concurrentAtomicAccess);
    EXPECT_FALSE(Device::areSharedSystemAllocationsAllowed(hwInfo));
}

TEST(Device, givenDeviceWithoutSharedSystemUsmAccessCapabilitiesThenQueryFunctionReturnsFalse) {
    auto hwInfo = *defaultHwInfo;
    hwInfo.capabilityTable.sharedSystemMemCapabilities = 0;
    EXPECT_FALSE(Device::areSharedSystemAllocationsAllowed(hwInfo));
}

TEST(Device, givenDeviceWithBrandingStringNameWhenGettingDeviceNameThenBrandingStringIsReturned) {
    auto hwInfo = *defaultHwInfo;

    hwInfo.capabilityTable.deviceName = "Custom Device";
    auto device = std::unique_ptr<Device>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(&hwInfo));

    EXPECT_STREQ("Custom Device", device->getDeviceName().c_str());
}

TEST(Device, givenDeviceWithoutBrandingStringNameWhenGettingDeviceNameThenGenericNameWithHexadecimalDeviceIdIsReturned) {
    auto hwInfo = *defaultHwInfo;

    hwInfo.capabilityTable.deviceName = "";
    hwInfo.platform.usDeviceID = 0x1AB;
    auto device = std::unique_ptr<Device>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(&hwInfo));

    EXPECT_STREQ("Intel(R) Graphics [0x01ab]", device->getDeviceName().c_str());
}

TEST(Device, WhenCreatingDeviceThenCapsInitilizedBeforeEnginesAreCreated) {

    class CapsInitMockDevice : public RootDevice {
      public:
        using Device::createDeviceImpl;
        using RootDevice::RootDevice;

        void initializeCaps() override {
            capsInitialized = true;
            return Device::initializeCaps();
        }

        bool createEngines() override {
            capsInitializedWhenCreatingEngines = capsInitialized;
            return RootDevice::createEngines();
        }

        bool capsInitialized = false;
        bool capsInitializedWhenCreatingEngines = false;
    };

    auto hwInfo = *defaultHwInfo;

    hwInfo.capabilityTable.deviceName = "";
    hwInfo.platform.usDeviceID = 0x1AB;

    auto executionEnvironment = new ExecutionEnvironment();
    executionEnvironment->prepareRootDeviceEnvironments(1);
    for (auto i = 0u; i < executionEnvironment->rootDeviceEnvironments.size(); i++) {
        executionEnvironment->rootDeviceEnvironments[i]->setHwInfoAndInitHelpers(&hwInfo);
        executionEnvironment->rootDeviceEnvironments[i]->initGmm();
    }
    executionEnvironment->setDeviceHierarchyMode(executionEnvironment->rootDeviceEnvironments[0]->getHelper<GfxCoreHelper>());
    executionEnvironment->calculateMaxOsContextCount();
    executionEnvironment->initializeMemoryManager();

    auto device = std::make_unique<CapsInitMockDevice>(executionEnvironment, 0);
    device->createDeviceImpl();

    EXPECT_TRUE(device->capsInitializedWhenCreatingEngines);
}

using DeviceTest = Test<DeviceFixture>;

TEST_F(DeviceTest, whenInitializeRayTracingIsCalledAndRtBackedBufferIsNullptrThenMemoryBackedBufferIsCreated) {
    if (pDevice->getCompilerProductHelper().isHeaplessModeEnabled(*defaultHwInfo)) {
        GTEST_SKIP();
    }

    EXPECT_EQ(nullptr, pDevice->getRTMemoryBackedBuffer());
    EXPECT_EQ(false, pDevice->rayTracingIsInitialized());
    pDevice->initializeRayTracing(0);
    EXPECT_NE(nullptr, pDevice->getRTMemoryBackedBuffer());
    EXPECT_EQ(true, pDevice->rayTracingIsInitialized());
    pDevice->initializeRayTracing(0);
    EXPECT_NE(nullptr, pDevice->getRTMemoryBackedBuffer());
    EXPECT_EQ(true, pDevice->rayTracingIsInitialized());
}

TEST_F(DeviceTest, whenGetRTDispatchGlobalsIsCalledWithUnsupportedBVHLevelsThenNullptrIsReturned) {
    pDevice->initializeRayTracing(5);
    EXPECT_EQ(nullptr, pDevice->getRTDispatchGlobals(100));
}

TEST_F(DeviceTest, whenInitializeRayTracingIsCalledWithMockAllocatorThenDispatchGlobalsArrayAllocationIsLockable) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ForceLocalMemoryAccessMode.set(0);
    auto maxBvhLevel = 3;
    pDevice->initializeRayTracing(maxBvhLevel);
    for (auto i = 0; i < maxBvhLevel; i++) {
        auto rtDispatchGlobals = pDevice->getRTDispatchGlobals(i);
        EXPECT_NE(nullptr, rtDispatchGlobals);
        auto dispatchGlobalsArray = rtDispatchGlobals->rtDispatchGlobalsArray;
        EXPECT_NE(nullptr, dispatchGlobalsArray);
        auto *resourceDesc = &dispatchGlobalsArray->getDefaultGmm()->resourceCreateDesc;
        EXPECT_FALSE(resourceDesc->flags.notLockable);
    }
}

TEST_F(DeviceTest, whenInitializeRayTracingIsCalledWithMockAllocatorThenRTDispatchGlobalsIsAllocated) {
    pDevice->initializeRayTracing(5);
    EXPECT_NE(nullptr, pDevice->getRTDispatchGlobals(3));
    EXPECT_NE(nullptr, pDevice->getRTDispatchGlobals(3));
    EXPECT_NE(nullptr, pDevice->getRTDispatchGlobals(5));
}

TEST_F(DeviceTest, whenInitializeRayTracingIsCalledMultipleTimesWithMockAllocatorThenInitializeRayTracingIsIdempotent) {
    pDevice->initializeRayTracing(5);
    EXPECT_NE(nullptr, pDevice->getRTDispatchGlobals(5));
    pDevice->initializeRayTracing(5);
    EXPECT_NE(nullptr, pDevice->getRTDispatchGlobals(5));
}

TEST_F(DeviceTest, whenGetRTDispatchGlobalsIsCalledBeforeInitializationThenNullPtrIsReturned) {
    EXPECT_EQ(nullptr, pDevice->getRTDispatchGlobals(1));
}

TEST_F(DeviceTest, whenGetRTDispatchGlobalsIsCalledWithZeroSizeAndMockAllocatorThenDispatchGlobalsIsReturned) {
    EXPECT_EQ(nullptr, pDevice->getRTDispatchGlobals(0));
    pDevice->initializeRayTracing(5);
    EXPECT_NE(nullptr, pDevice->getRTDispatchGlobals(0));
}

TEST_F(DeviceTest, whenAllocateRTDispatchGlobalsIsCalledThenRTDispatchGlobalsIsAllocated) {
    pDevice->initializeRayTracing(5);
    pDevice->allocateRTDispatchGlobals(3);
    EXPECT_NE(nullptr, pDevice->getRTDispatchGlobals(3));
}

TEST_F(DeviceTest, whenAllocateRTDispatchGlobalsIsCalledThenStackSizePerRayIsSetCorrectly) {
    pDevice->initializeRayTracing(5);
    pDevice->allocateRTDispatchGlobals(3);
    EXPECT_NE(nullptr, pDevice->getRTDispatchGlobals(3));
    RTDispatchGlobals dispatchGlobals = *reinterpret_cast<struct RTDispatchGlobals *>(pDevice->getRTDispatchGlobals(3)->rtDispatchGlobalsArray->getUnderlyingBuffer());

    const auto &hwInfo = pDevice->getHardwareInfo();
    EXPECT_EQ(hwInfo.caps.stackSizePerRay, dispatchGlobals.stackSizePerRay);
}

TEST_F(DeviceTest, givenNot48bResourceForRtWhenAllocateRTDispatchGlobalsIsCalledThenRTDispatchGlobalsIsAllocatedWithout48bResourceFlag) {
    auto mockProductHelper = std::make_unique<MockProductHelper>();
    mockProductHelper->is48bResourceNeededForRayTracingResult = false;
    std::unique_ptr<ProductHelper> productHelper = std::move(mockProductHelper);
    auto &rootDeviceEnvironment = pDevice->getRootDeviceEnvironmentRef();
    auto memoryManager = static_cast<MockMemoryManager *>(pDevice->getMemoryManager());
    memoryManager->validateAllocateProperties = [](const AllocationProperties &properties) -> void {
        EXPECT_FALSE(properties.flags.resource48Bit);
    };

    std::swap(rootDeviceEnvironment.productHelper, productHelper);

    pDevice->initializeRayTracing(5);
    pDevice->allocateRTDispatchGlobals(3);
    EXPECT_NE(nullptr, pDevice->getRTDispatchGlobals(3));
    std::swap(rootDeviceEnvironment.productHelper, productHelper);
}

HWTEST2_F(DeviceTest, whenAllocateRTDispatchGlobalsIsCalledAndRTStackAllocationFailsRTDispatchGlobalsIsNotAllocated, IsPVC) {
    DebugManagerStateRestore restorer;
    debugManager.flags.CreateMultipleSubDevices.set(2);
    VariableBackup<bool> mockDeviceFlagBackup(&MockDevice::createSingleDevice, false);
    auto device = std::unique_ptr<MockDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(defaultHwInfo.get()));

    std::unique_ptr<NEO::MemoryManager> otherMemoryManager;
    otherMemoryManager = std::make_unique<NEO::MockMemoryManagerWithCapacity>(*device->executionEnvironment);
    static_cast<NEO::MockMemoryManagerWithCapacity &>(*otherMemoryManager).capacity = MemoryConstants::pageSize;
    device->executionEnvironment->memoryManager.swap(otherMemoryManager);

    device->initializeRayTracing(5);
    EXPECT_EQ(nullptr, device->getRTDispatchGlobals(3));

    device->executionEnvironment->memoryManager.swap(otherMemoryManager);
}

TEST_F(DeviceTest, givenDispatchGlobalsAllocationFailsThenRTDispatchGlobalsInfoIsNull) {
    std::unique_ptr<NEO::MemoryManager> otherMemoryManager;
    otherMemoryManager = std::make_unique<NEO::FailMemoryManager>(1, *pDevice->getExecutionEnvironment());
    pDevice->getExecutionEnvironment()->memoryManager.swap(otherMemoryManager);

    pDevice->initializeRayTracing(5);
    auto rtDispatchGlobalsInfo = pDevice->getRTDispatchGlobals(5);

    EXPECT_EQ(nullptr, rtDispatchGlobalsInfo);

    pDevice->getExecutionEnvironment()->memoryManager.swap(otherMemoryManager);
}

TEST_F(DeviceTest, GivenDeviceWhenGenerateUuidThenValidValuesAreSet) {
    std::array<uint8_t, CommonConstants::uuidSize> uuid, expectedUuid;
    pDevice->generateUuid(uuid);
    uint32_t rootDeviceIndex = pDevice->getRootDeviceIndex();

    expectedUuid.fill(0);
    uint16_t vendorId = 0x8086; // Intel
    uint16_t deviceId = static_cast<uint16_t>(pDevice->getHardwareInfo().platform.usDeviceID);
    uint16_t revisionId = static_cast<uint16_t>(pDevice->getHardwareInfo().platform.usRevId);

    memcpy_s(&expectedUuid[0], sizeof(uint16_t), &vendorId, sizeof(uint16_t));
    memcpy_s(&expectedUuid[2], sizeof(uint16_t), &deviceId, sizeof(uint16_t));
    memcpy_s(&expectedUuid[4], sizeof(uint16_t), &revisionId, sizeof(uint16_t));
    memcpy_s(&expectedUuid[6], sizeof(uint32_t), &rootDeviceIndex, sizeof(rootDeviceIndex));

    EXPECT_EQ(memcmp(&uuid, &expectedUuid, CommonConstants::uuidSize), 0);
}

TEST_F(DeviceTest, GivenDeviceWhenGenerateUuidFromPciBusInfoThenValidValuesAreSet) {
    std::array<uint8_t, CommonConstants::uuidSize> uuid, expectedUuid;

    PhysicalDevicePciBusInfo pciBusInfo = {1, 1, 1, 1};

    pDevice->generateUuidFromPciBusInfo(pciBusInfo, uuid);

    expectedUuid.fill(0);
    uint16_t vendorId = 0x8086; // Intel
    uint16_t deviceId = static_cast<uint16_t>(pDevice->getHardwareInfo().platform.usDeviceID);
    uint16_t revisionId = static_cast<uint16_t>(pDevice->getHardwareInfo().platform.usRevId);
    uint16_t pciDomain = static_cast<uint16_t>(pciBusInfo.pciDomain);
    uint8_t pciBus = static_cast<uint8_t>(pciBusInfo.pciBus);
    uint8_t pciDevice = static_cast<uint8_t>(pciBusInfo.pciDevice);
    uint8_t pciFunction = static_cast<uint8_t>(pciBusInfo.pciFunction);

    memcpy_s(&expectedUuid[0], sizeof(uint16_t), &vendorId, sizeof(uint16_t));
    memcpy_s(&expectedUuid[2], sizeof(uint16_t), &deviceId, sizeof(uint16_t));
    memcpy_s(&expectedUuid[4], sizeof(uint16_t), &revisionId, sizeof(uint16_t));
    memcpy_s(&expectedUuid[6], sizeof(uint16_t), &pciDomain, sizeof(uint16_t));
    memcpy_s(&expectedUuid[8], sizeof(uint8_t), &pciBus, sizeof(uint8_t));
    memcpy_s(&expectedUuid[9], sizeof(uint8_t), &pciDevice, sizeof(uint8_t));
    memcpy_s(&expectedUuid[10], sizeof(uint8_t), &pciFunction, sizeof(uint8_t));

    EXPECT_EQ(memcmp(&uuid, &expectedUuid, CommonConstants::uuidSize), 0);
}

TEST(PhysicalDevicePciBusInfoTest, givenPciBusInfoWhenAnyFieldIsInvalidThenIsValidReturnsFalse) {
    constexpr uint32_t invalid = PhysicalDevicePciBusInfo::invalidValue;
    EXPECT_TRUE(PhysicalDevicePciBusInfo(0, 1, 2, 3).isValid());
    EXPECT_FALSE(PhysicalDevicePciBusInfo().isValid());
    EXPECT_FALSE(PhysicalDevicePciBusInfo(invalid, 1, 2, 3).isValid());
    EXPECT_FALSE(PhysicalDevicePciBusInfo(0, invalid, 2, 3).isValid());
    EXPECT_FALSE(PhysicalDevicePciBusInfo(0, 1, invalid, 3).isValid());
    EXPECT_FALSE(PhysicalDevicePciBusInfo(0, 1, 2, invalid).isValid());
}

TEST_F(DeviceTest, givenDeviceWhenUsingBufferPoolsTrackingThenCountIsUpdated) {
    pDevice->updateMaxPoolCount(0u, 3u);
    EXPECT_EQ(3u, pDevice->maxBufferPoolCount[0]);
    EXPECT_EQ(0u, pDevice->bufferPoolCount[0].load());

    EXPECT_FALSE(pDevice->requestPoolCreate(0u, 4u));
    EXPECT_EQ(0u, pDevice->bufferPoolCount[0].load());

    EXPECT_TRUE(pDevice->requestPoolCreate(0u, 3u));
    EXPECT_EQ(3u, pDevice->bufferPoolCount[0].load());

    EXPECT_FALSE(pDevice->requestPoolCreate(0u, 1u));
    EXPECT_EQ(3u, pDevice->bufferPoolCount[0].load());

    pDevice->recordPoolsFreed(0u, 2u);
    EXPECT_EQ(1u, pDevice->bufferPoolCount[0].load());
}

using DeviceGetCapsTest = Test<DeviceFixture>;

TEST_F(DeviceGetCapsTest, givenMockCompilerInterfaceWhenInitializeCapsIsCalledThenMaxParameterSizeIsSetCorrectly) {
    auto pCompilerInterface = new MockCompilerInterface;
    pDevice->getExecutionEnvironment()->rootDeviceEnvironments[pDevice->getRootDeviceIndex()]->compilerInterface.reset(pCompilerInterface);
    pDevice->maxParameterSizeFromIGC = 2u;
    pDevice->callBaseGetMaxParameterSizeFromIGC = true;
    MockIgcFeaturesAndWorkarounds mockIgcFtrWa;
    pCompilerInterface->igcFeaturesAndWorkaroundsTagOCL = &mockIgcFtrWa;

    mockIgcFtrWa.maxOCLParamSize = 0u;
    pDevice->initializeCaps();
    EXPECT_EQ(2048u, pDevice->getDeviceInfo().maxParameterSize);

    mockIgcFtrWa.maxOCLParamSize = 1u;
    pDevice->initializeCaps();
    EXPECT_EQ(1u, pDevice->getDeviceInfo().maxParameterSize);
}

TEST_F(DeviceGetCapsTest, givenIgcSpirvYamlWhenInitializingSpirvQueriesThenSharedDeviceInfoIsPopulated) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableSpirvQueriesFromIgc.set(1);
    auto pCompilerInterface = new MockCompilerInterface;
    pCompilerInterface->spirvExtensionsYAMLOverride = std::string(spirvExtensionsYamlIgcSample);
    pDevice->getExecutionEnvironment()->rootDeviceEnvironments[pDevice->getRootDeviceIndex()]->compilerInterface.reset(pCompilerInterface);

    pDevice->initializeSpirvQueries();
    EXPECT_EQ(1u, pCompilerInterface->getSpirvExtensionsYAMLCalled);

    const auto &deviceInfo = pDevice->getDeviceInfo();
    EXPECT_EQ(spirvExtensionsYamlIgcSampleExtensionCount, deviceInfo.spirvExtensions.size());
    EXPECT_EQ(spirvExtensionsYamlIgcSampleCapabilityCount + pDevice->getSpirvBaseCapabilities().size() - 1, deviceInfo.spirvCapabilities.size());
    EXPECT_TRUE(std::any_of(deviceInfo.spirvExtensions.begin(), deviceInfo.spirvExtensions.end(),
                            [](const std::string &e) { return e == "SPV_KHR_shader_clock"; }));

    // Repeated calls reuse the cached result without appending duplicates.
    pDevice->initializeSpirvQueries();
    EXPECT_EQ(spirvExtensionsYamlIgcSampleExtensionCount, pDevice->getDeviceInfo().spirvExtensions.size());
}

TEST_F(DeviceGetCapsTest, givenEmptyIgcSpirvYamlWhenInitializingSpirvQueriesThenBaseCapabilitiesAreReported) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableSpirvQueriesFromIgc.set(1);
    auto pCompilerInterface = new MockCompilerInterface;
    pCompilerInterface->spirvExtensionsYAMLOverride = std::string("");
    pDevice->getExecutionEnvironment()->rootDeviceEnvironments[pDevice->getRootDeviceIndex()]->compilerInterface.reset(pCompilerInterface);

    pDevice->initializeSpirvQueries();
    EXPECT_EQ(1u, pCompilerInterface->getSpirvExtensionsYAMLCalled);
    EXPECT_TRUE(pDevice->getDeviceInfo().spirvExtensions.empty());
    EXPECT_EQ(pDevice->getSpirvBaseCapabilities(), pDevice->getDeviceInfo().spirvCapabilities);
}

TEST_F(DeviceGetCapsTest, givenDefaultDebugFlagWhenInitializingSpirvQueriesThenIgcPathIsEnabledByDefault) {
    EXPECT_EQ(1, debugManager.flags.EnableSpirvQueriesFromIgc.get());

    auto pCompilerInterface = new MockCompilerInterface;
    pCompilerInterface->spirvExtensionsYAMLOverride = std::string(spirvExtensionsYamlIgcSample);
    pDevice->getExecutionEnvironment()->rootDeviceEnvironments[pDevice->getRootDeviceIndex()]->compilerInterface.reset(pCompilerInterface);

    pDevice->initializeSpirvQueries();
    EXPECT_EQ(1u, pCompilerInterface->getSpirvExtensionsYAMLCalled);
    EXPECT_EQ(spirvExtensionsYamlIgcSampleExtensionCount, pDevice->getDeviceInfo().spirvExtensions.size());
    // Linkage is reported by both the base and the IGC sample.
    EXPECT_EQ(spirvExtensionsYamlIgcSampleCapabilityCount + pDevice->getSpirvBaseCapabilities().size() - 1, pDevice->getDeviceInfo().spirvCapabilities.size());
}

TEST_F(DeviceGetCapsTest, givenDebugFlagDisabledWhenInitializingSpirvQueriesThenIgcPathIsSkipped) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableSpirvQueriesFromIgc.set(0);
    auto pCompilerInterface = new MockCompilerInterface;
    pCompilerInterface->spirvExtensionsYAMLOverride = std::string(spirvExtensionsYamlIgcSample);
    pDevice->getExecutionEnvironment()->rootDeviceEnvironments[pDevice->getRootDeviceIndex()]->compilerInterface.reset(pCompilerInterface);

    pDevice->initializeSpirvQueries();
    EXPECT_EQ(0u, pCompilerInterface->getSpirvExtensionsYAMLCalled);
    EXPECT_TRUE(pDevice->getDeviceInfo().spirvExtensions.empty());
    EXPECT_EQ(pDevice->getSpirvBaseCapabilities(), pDevice->getDeviceInfo().spirvCapabilities);
}

TEST_F(DeviceGetCapsTest, givenDeviceFeaturesWhenGettingSpirvBaseCapabilitiesThenCoreCapabilitiesAreGatedAndOrdered) {
    pDevice->deviceInfo.imageSupport = false;
    pDevice->deviceInfo.ilVersion = "SPIR-V_1.5 ";
    std::vector<uint32_t> expected = {spv::CapabilityAddresses, spv::CapabilityFloat16Buffer,
                                      spv::CapabilityInt16, spv::CapabilityInt8, spv::CapabilityKernel,
                                      spv::CapabilityLinkage, spv::CapabilityVector16, spv::CapabilityInt64};
    EXPECT_EQ(expected, pDevice->getSpirvBaseCapabilities());

    pDevice->deviceInfo.imageSupport = true;
    expected.insert(expected.end(), {spv::CapabilityImage1D, spv::CapabilityImageBasic, spv::CapabilityImageBuffer,
                                     spv::CapabilityLiteralSampler, spv::CapabilitySampled1D, spv::CapabilitySampledBuffer});
    EXPECT_EQ(expected, pDevice->getSpirvBaseCapabilities());

    pDevice->deviceInfo.ilVersion = "SPIR-V_1.6 SPIR-V_1.5 ";
    expected.push_back(spv::CapabilityUniformDecoration);
    EXPECT_EQ(expected, pDevice->getSpirvBaseCapabilities());
}

TEST_F(DeviceGetCapsTest, givenRepeatedIgcEntriesWhenInitializingSpirvQueriesThenCapabilitiesAndExtensionsAreUnique) {
    auto compiler = std::make_unique<MockCompilerInterface>();
    compiler->spirvExtensionsYAMLOverride = R"(---
- name: SPV_TEST_first
  supported_capabilities:
    - id: 4
      name: Addresses
    - id: 6220
      name: SubgroupBufferPrefetchINTEL
- name: SPV_TEST_first
  supported_capabilities:
    - id: 6220
      name: SubgroupBufferPrefetchINTEL
- name: SPV_TEST_second
  supported_capabilities:
    - id: 6220
      name: SubgroupBufferPrefetchINTEL
)";
    pDevice->getRootDeviceEnvironmentRef().compilerInterface = std::move(compiler);
    pDevice->initializeSpirvQueries();
    const auto &info = pDevice->getDeviceInfo();
    EXPECT_EQ((std::vector<std::string>{"SPV_TEST_first", "SPV_TEST_second"}), info.spirvExtensions);
    EXPECT_EQ(1, std::count(info.spirvCapabilities.begin(), info.spirvCapabilities.end(), spv::CapabilityAddresses));
    EXPECT_EQ(1, std::count(info.spirvCapabilities.begin(), info.spirvCapabilities.end(), 6220u));
}

TEST_F(DeviceGetCapsTest, givenInvalidIgcYamlWhenInitializingSpirvQueriesRepeatedlyThenBaseCapabilitiesAreCached) {
    auto compiler = std::make_unique<MockCompilerInterface>();
    auto *compilerPtr = compiler.get();
    compiler->spirvExtensionsYAMLOverride = "name: [unterminated";
    pDevice->getRootDeviceEnvironmentRef().compilerInterface = std::move(compiler);
    pDevice->initializeSpirvQueries();
    pDevice->initializeSpirvQueries();
    EXPECT_EQ(1u, compilerPtr->getSpirvExtensionsYAMLCalled);
    EXPECT_EQ(pDevice->getSpirvBaseCapabilities(), pDevice->getDeviceInfo().spirvCapabilities);
    EXPECT_TRUE(pDevice->getDeviceInfo().spirvExtensions.empty());
}

struct MockDeviceWithCompilerInterface : public MockDevice {
    using MockDevice::MockDevice;

    CompilerInterface *getCompilerInterface() const override {
        return compilerInterfaceReturnValue;
    }

    CompilerInterface *compilerInterfaceReturnValue = nullptr;
};

TEST_F(DeviceGetCapsTest, givenNoCompilerWhenInitializingSpirvQueriesThenBaseCapabilitiesAreReported) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ForcePreemptionMode.set(static_cast<int32_t>(PreemptionMode::Disabled));
    auto device = std::unique_ptr<MockDeviceWithCompilerInterface>(MockDevice::createWithNewExecutionEnvironment<MockDeviceWithCompilerInterface>(defaultHwInfo.get()));
    device->initializeSpirvQueries();
    EXPECT_EQ(device->getSpirvBaseCapabilities(), device->getDeviceInfo().spirvCapabilities);
    EXPECT_TRUE(device->getDeviceInfo().spirvExtensions.empty());
}

TEST_F(DeviceGetCapsTest,
       givenImplicitScalingWhenInitializeCapsIsCalledThenMaxMemAllocSizeIsSetCorrectly) {
    DebugManagerStateRestore dbgRestorer;

    debugManager.flags.CreateMultipleSubDevices.set(4);
    pDevice->deviceBitfield = 15;

    debugManager.flags.EnableWalkerPartition.set(1);
    pDevice->initializeCaps();
    EXPECT_EQ(pDevice->getDeviceInfo().maxMemAllocSize, pDevice->getDeviceInfo().globalMemSize);

    debugManager.flags.EnableWalkerPartition.set(0);
    pDevice->initializeCaps();
    EXPECT_LE(pDevice->getDeviceInfo().maxMemAllocSize, pDevice->getDeviceInfo().globalMemSize);
}

TEST_F(DeviceGetCapsTest,
       givenImplicitScalingTrueWhenInitializeCapsIsCalledThenMaxMemAllocSizeIsSetCorrectly) {
    DebugManagerStateRestore dbgRestorer;

    debugManager.flags.CreateMultipleSubDevices.set(4);
    pDevice->deviceBitfield = 15;

    debugManager.flags.EnableImplicitScaling.set(1);
    debugManager.flags.EnableWalkerPartition.set(1);
    pDevice->initializeCaps();
    EXPECT_EQ(pDevice->getDeviceInfo().maxMemAllocSize, pDevice->getDeviceInfo().globalMemSize);
}

TEST_F(DeviceGetCapsTest,
       givenImplicitScalingFalseWhenInitializeCapsIsCalledThenMaxMemAllocSizeIsSetCorrectly) {
    DebugManagerStateRestore dbgRestorer;

    debugManager.flags.CreateMultipleSubDevices.set(4);
    pDevice->deviceBitfield = 15;

    debugManager.flags.EnableImplicitScaling.set(0);
    debugManager.flags.EnableWalkerPartition.set(1);
    pDevice->initializeCaps();
    EXPECT_LE(pDevice->getDeviceInfo().maxMemAllocSize, pDevice->getDeviceInfo().globalMemSize);
}

TEST_F(DeviceGetCapsTest, givenSemaphore64FlagWhenInitializeCapsIsCalledThensemaphore64bCmdSupportIsSetCorrectly) {
    DebugManagerStateRestore dbgRestorer;

    {
        debugManager.flags.Enable64BitSemaphore.set(1);
        pDevice->initializeCaps();
        EXPECT_TRUE(pDevice->getDeviceInfo().semaphore64bCmdSupport);
    }
    {
        debugManager.flags.Enable64BitSemaphore.set(0);
        pDevice->initializeCaps();
        EXPECT_FALSE(pDevice->getDeviceInfo().semaphore64bCmdSupport);
    }
}

TEST_F(DeviceGetCapsTest, givenDontForcePreemptionModeDebugVariableWhenCreateDeviceThenSetDefaultHwPreemptionMode) {
    DebugManagerStateRestore dbgRestorer;
    {
        debugManager.flags.ForcePreemptionMode.set(-1);
        auto device = std::unique_ptr<Device>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(defaultHwInfo.get()));
        EXPECT_TRUE(device->getHardwareInfo().capabilityTable.defaultPreemptionMode ==
                    device->getPreemptionMode());
    }
}

TEST_F(DeviceGetCapsTest, givenDebugFlagSetWhenCreatingDeviceInfoThenOverrideProfilingTimerResolution) {
    DebugManagerStateRestore dbgRestorer;

    debugManager.flags.OverrideProfilingTimerResolution.set(123);

    auto device = std::unique_ptr<Device>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(defaultHwInfo.get()));

    EXPECT_EQ(double(123), device->getDeviceInfo().profilingTimerResolution);
    EXPECT_EQ(123u, device->getDeviceInfo().outProfilingTimerResolution);
}

TEST_F(DeviceGetCapsTest, givenForcePreemptionModeDebugVariableWhenCreateDeviceThenSetForcedMode) {
    DebugManagerStateRestore dbgRestorer;
    {
        PreemptionMode forceMode = PreemptionMode::MidThread;
        if (defaultHwInfo->capabilityTable.defaultPreemptionMode == forceMode) {
            // force non-default mode
            forceMode = PreemptionMode::ThreadGroup;
        }
        debugManager.flags.ForcePreemptionMode.set((int32_t)forceMode);
        auto device = std::unique_ptr<Device>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(defaultHwInfo.get()));

        EXPECT_TRUE(forceMode == device->getPreemptionMode());
    }
}

HWTEST_F(DeviceGetCapsTest, givenDeviceWithMidThreadPreemptionWhenDeviceIsCreatedThenSipKernelIsNotCreated) {
    RAIIGfxCoreHelperFactory<MockGfxCoreHelperHw<FamilyType>> gfxCoreHelperBackup{*pDevice->executionEnvironment->rootDeviceEnvironments[0]};
    VariableBackup<bool> mockSipBackup(&MockSipData::useMockSip, false);
    DebugManagerStateRestore dbgRestorer;
    {
        auto builtIns = new MockBuiltins();
        MockSipData::called = false;

        debugManager.flags.ForcePreemptionMode.set((int32_t)PreemptionMode::MidThread);

        auto executionEnvironment = new ExecutionEnvironment();
        executionEnvironment->prepareRootDeviceEnvironments(1);
        MockRootDeviceEnvironment::resetBuiltins(executionEnvironment->rootDeviceEnvironments[0u].get(), builtIns);
        auto device = std::unique_ptr<Device>(MockDevice::createWithExecutionEnvironment<MockDevice>(defaultHwInfo.get(), executionEnvironment, 0u));
        ASSERT_EQ(builtIns, device->getBuiltIns());
        EXPECT_FALSE(MockSipData::called);
    }
}

TEST_F(DeviceGetCapsTest, whenDriverModelHasLimitationForMaxMemoryAllocationSizeThenTakeItIntoAccount) {
    DebugManagerStateRestore dbgRestorer;
    size_t maxAllocSizeTestValue = 512;
    auto device = std::unique_ptr<MockDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(defaultHwInfo.get()));
    device->executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(new NEO::OSInterface());
    auto driverModel = std::make_unique<MockDriverModel>();
    driverModel->maxAllocSize = maxAllocSizeTestValue;
    device->executionEnvironment->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::move(driverModel));
    device->initializeCaps();
    const auto &caps = device->getDeviceInfo();
    EXPECT_EQ(maxAllocSizeTestValue, caps.maxMemAllocSize);
}

TEST(DeviceGetCapsSimpleTest, WhenCapsAreCreatedThenDeviceReportsSpirvAsSupportedIl) {
    auto device = std::unique_ptr<Device>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(defaultHwInfo.get()));
    const auto &caps = device->getDeviceInfo();
    EXPECT_STREQ("SPIR-V_1.5 SPIR-V_1.4 SPIR-V_1.3 SPIR-V_1.2 SPIR-V_1.1 SPIR-V_1.0 ", caps.ilVersion);
}

TEST(DeviceGetCapsSimpleTest, givenDebugFlagToSetWorkgroupSizeWhenDeviceIsCreatedThenItUsesThatWorkgroupSize) {
    DebugManagerStateRestore dbgRestorer;
    debugManager.flags.OverrideMaxWorkgroupSize.set(16u);

    HardwareInfo myHwInfo = *defaultHwInfo;
    GT_SYSTEM_INFO &mySysInfo = myHwInfo.gtSystemInfo;

    mySysInfo.EUCount = 24;
    mySysInfo.SubSliceCount = 3;
    mySysInfo.ThreadCount = 24 * 7;
    auto device = std::unique_ptr<Device>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(&myHwInfo));

    EXPECT_EQ(16u, device->getDeviceInfo().maxWorkGroupSize);
}

TEST_F(DeviceGetCapsTest, givenFlagEnabled64kbPagesWhenCallConstructorMemoryManagerThenReturnCorrectValue) {
    DebugManagerStateRestore dbgRestore;
    VariableBackup<bool> osEnabled64kbPagesBackup(&OSInterface::osEnabled64kbPages);
    class MockMemoryManager : public MemoryManager {
      public:
        MockMemoryManager(ExecutionEnvironment &executionEnvironment) : MemoryManager(executionEnvironment) {}
        void addAllocationToHostPtrManager(GraphicsAllocation *memory) override {};
        void removeAllocationFromHostPtrManager(GraphicsAllocation *memory) override {};
        GraphicsAllocation *createGraphicsAllocationFromMultipleSharedHandles(const std::vector<osHandle> &handles, AllocationProperties &properties, bool requireSpecificBitness, bool isHostIpcAllocation, bool reuseSharedAllocation, void *mapPointer) override { return nullptr; }
        GraphicsAllocation *createGraphicsAllocationFromSharedHandle(const OsHandleData &osHandleData, const AllocationProperties &properties, bool requireSpecificBitness, bool isHostIpcAllocation, bool reuseSharedAllocation, void *mapPointer) override { return nullptr; };
        AllocationStatus populateOsHandles(OsHandleStorage &handleStorage, uint32_t rootDeviceIndex) override { return AllocationStatus::Success; };
        void cleanOsHandles(OsHandleStorage &handleStorage, uint32_t rootDeviceIndex) override {};
        void freeGraphicsMemoryImpl(GraphicsAllocation *gfxAllocation) override {};
        void freeGraphicsMemoryImpl(GraphicsAllocation *gfxAllocation, bool isImportedAllocation) override {};
        uint64_t getSystemSharedMemory(uint32_t rootDeviceIndex) override {
            return 0;
        };
        uint64_t getLocalMemorySize(uint32_t rootDeviceIndex, uint32_t deviceBitfield) override { return 0; };
        uint64_t getCurrentUsedLocalMemorySize(uint32_t rootDeviceIndex, uint32_t deviceBitfield) override { return 0; };
        uint64_t getCurrentUsedSystemSharedMemorySize(uint32_t rootDeviceIndex) override { return 0; };
        double getPercentOfGlobalMemoryAvailable(uint32_t rootDeviceIndex) override { return 0; }
        AddressRange reserveGpuAddress(const uint64_t requiredStartAddress, size_t size, const RootDeviceIndicesContainer &rootDeviceIndices, uint32_t *reservedOnRootDeviceIndex) override {
            return {};
        }
        AddressRange reserveGpuAddressOnHeap(const uint64_t requiredStartAddress, size_t size, const RootDeviceIndicesContainer &rootDeviceIndices, uint32_t *reservedOnRootDeviceIndex, HeapIndex heap, size_t alignment) override {
            return {};
        }
        size_t selectAlignmentAndHeap(size_t size, HeapIndex *heap) override {
            return selectAlignmentAndHeap(0ull, size, heap);
        }
        size_t selectAlignmentAndHeap(const uint64_t requiredStartAddress, size_t size, HeapIndex *heap) override {

            // Always default to HEAP STANDARD and page size 64KB
            *heap = HeapIndex::heapStandard;
            size_t pageSizeAlignment = MemoryConstants::pageSize64k;

            // If the user provides a start address, we try to find the heap and page size alignment based on that address.
            if (requiredStartAddress != 0ull) {
                auto rootDeviceIndex = 0u;
                auto gfxPartition = getGfxPartition(rootDeviceIndex);
                if (gfxPartition->getHeapIndexAndPageSizeBasedOnAddress(requiredStartAddress, *heap, pageSizeAlignment)) {
                    return pageSizeAlignment;
                }
            }
            return pageSizeAlignment;
        }
        void freeGpuAddress(AddressRange addressRange, uint32_t rootDeviceIndex) override {};
        AddressRange reserveCpuAddress(const uint64_t requiredStartAddress, size_t size) override { return {}; }
        void freeCpuAddress(AddressRange addressRange) override {};
        GraphicsAllocation *createGraphicsAllocation(OsHandleStorage &handleStorage, const AllocationData &allocationData) override { return nullptr; };
        GraphicsAllocation *allocateGraphicsMemoryForNonSvmHostPtr(const AllocationData &allocationData) override { return nullptr; };
        GraphicsAllocation *allocateGraphicsMemoryWithAlignment(const AllocationData &allocationData) override { return nullptr; };
        GraphicsAllocation *allocateUSMHostGraphicsMemory(const AllocationData &allocationData) override { return nullptr; };
        GraphicsAllocation *allocateGraphicsMemory64kb(const AllocationData &allocationData) override { return nullptr; };
        GraphicsAllocation *allocate32BitGraphicsMemoryImpl(const AllocationData &allocationData) override { return nullptr; };
        GraphicsAllocation *allocateGraphicsMemoryInDevicePool(const AllocationData &allocationData, AllocationStatus &status) override { return nullptr; };
        GraphicsAllocation *allocateGraphicsMemoryWithGpuVa(const AllocationData &allocationData) override { return nullptr; };
        GraphicsAllocation *allocatePhysicalDeviceMemory(const AllocationData &allocationData, AllocationStatus &status) override { return nullptr; };
        GraphicsAllocation *allocatePhysicalLocalDeviceMemory(const AllocationData &allocationData, AllocationStatus &status) override { return nullptr; };
        GraphicsAllocation *allocatePhysicalHostMemory(const AllocationData &allocationData, AllocationStatus &status) override { return nullptr; };
        bool unMapPhysicalDeviceMemoryFromVirtualMemory(MultiGraphicsAllocation &multiGraphicsAllocation, GraphicsAllocation *physicalAllocation, uint64_t gpuRange, size_t bufferSize, OsContext *osContext) override { return false; };
        bool unMapPhysicalHostMemoryFromVirtualMemory(MultiGraphicsAllocation &multiGraphicsAllocation, GraphicsAllocation *physicalAllocation, uint64_t gpuRange, size_t bufferSize, bool isSvmReservation) override { return false; };
        bool mapPhysicalDeviceMemoryToVirtualMemory(MultiGraphicsAllocation &multiGraphicsAllocation, GraphicsAllocation *physicalAllocation, uint64_t gpuRange, size_t bufferSize, const MemoryFlags *memoryflags, size_t offset) override { return false; };
        bool mapPhysicalHostMemoryToVirtualMemory(RootDeviceIndicesContainer &rootDeviceIndices, MultiGraphicsAllocation &multiGraphicsAllocation, GraphicsAllocation *physicalAllocation, uint64_t gpuRange, size_t bufferSize, size_t offset, bool isSvmReservation) override { return false; };

        GraphicsAllocation *allocateGraphicsMemoryForImageImpl(const AllocationData &allocationData, std::unique_ptr<Gmm> gmm) override { return nullptr; };
        GraphicsAllocation *allocateMemoryByKMD(const AllocationData &allocationData) override { return nullptr; };
        void *lockResourceImpl(GraphicsAllocation &graphicsAllocation) override { return nullptr; };
        void unlockResourceImpl(GraphicsAllocation &graphicsAllocation) override {};
    };

    MockExecutionEnvironment executionEnvironment;
    executionEnvironment.prepareRootDeviceEnvironments(1);
    std::unique_ptr<MemoryManager> memoryManager;

    debugManager.flags.Enable64kbpages.set(-1);

    OSInterface::osEnabled64kbPages = false;
    memoryManager.reset(new MockMemoryManager(executionEnvironment));
    EXPECT_FALSE(memoryManager->peek64kbPagesEnabled(0u));

    OSInterface::osEnabled64kbPages = true;
    memoryManager.reset(new MockMemoryManager(executionEnvironment));
    EXPECT_TRUE(memoryManager->peek64kbPagesEnabled(0u));

    debugManager.flags.Enable64kbpages.set(0); // force false
    memoryManager.reset(new MockMemoryManager(executionEnvironment));
    EXPECT_FALSE(memoryManager->peek64kbPagesEnabled(0u));

    debugManager.flags.Enable64kbpages.set(1); // force true
    memoryManager.reset(new MockMemoryManager(executionEnvironment));
    EXPECT_TRUE(memoryManager->peek64kbPagesEnabled(0u));
}

using DeviceTests = ::testing::Test;

TEST_F(DeviceTests, givenDispatchGlobalsAllocationFailsOnSecondSubDeviceThenRtDispatchGlobalsInfoIsNull) {
    class FailMockMemoryManager : public MockMemoryManager {
      public:
        FailMockMemoryManager(NEO::ExecutionEnvironment &executionEnvironment) : MockMemoryManager(false, false, executionEnvironment) {}

        GraphicsAllocation *allocateGraphicsMemoryWithProperties(const AllocationProperties &properties) override {
            allocateGraphicsMemoryWithPropertiesCount++;
            if (allocateGraphicsMemoryWithPropertiesCount > 2) {
                return nullptr;
            } else {
                return MockMemoryManager::allocateGraphicsMemoryWithProperties(properties);
            }
        }
    };

    DebugManagerStateRestore restorer;
    debugManager.flags.EnableWalkerPartition.set(-1);
    debugManager.flags.CreateMultipleSubDevices.set(2u);

    UltDeviceFactory deviceFactory{1, 2};
    ExecutionEnvironment &executionEnvironment = *deviceFactory.rootDevices[0]->executionEnvironment;
    executionEnvironment.memoryManager = std::make_unique<FailMockMemoryManager>(executionEnvironment);

    deviceFactory.rootDevices[0]->initializeRayTracing(5);
    auto rtDispatchGlobalsInfo = deviceFactory.rootDevices[0]->getRTDispatchGlobals(5);

    EXPECT_EQ(nullptr, rtDispatchGlobalsInfo);
}

TEST_F(DeviceTests, givenMtPreemptionEnabledWhenCreatingRootCsrThenCreatePreemptionAllocation) {
    DebugManagerStateRestore restorer;

    debugManager.flags.CreateMultipleSubDevices.set(2);
    debugManager.flags.ForcePreemptionMode.set(4);

    UltDeviceFactory deviceFactory{1, 2};

    EXPECT_TRUE(deviceFactory.rootDevices[0]->getDefaultEngine().osContext->isRootDevice());
    EXPECT_NE(nullptr, deviceFactory.rootDevices[0]->getDefaultEngine().commandStreamReceiver->getPreemptionAllocation());
}

TEST_F(DeviceTests, givenPreemptionModeWhenOverridePreemptionModeThenProperlySet) {
    auto newPreemptionMode = PreemptionMode::ThreadGroup;
    auto device = std::unique_ptr<MockDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(defaultHwInfo.get()));
    device->overridePreemptionMode(newPreemptionMode);
    EXPECT_EQ(newPreemptionMode, device->getPreemptionMode());

    newPreemptionMode = PreemptionMode::Disabled;
    device->overridePreemptionMode(newPreemptionMode);
    EXPECT_EQ(newPreemptionMode, device->getPreemptionMode());
}

TEST_F(DeviceTests, givenNullAubcenterThenAdjustCcsCountDoesNotThrow) {
    auto hwInfo = *defaultHwInfo;
    VariableBackup<UltHwConfig> backup(&ultHwConfig);
    ultHwConfig.useMockedPrepareDeviceEnvironmentsFunc = false;
    DebugManagerStateRestore restorer;
    debugManager.flags.ZEX_NUMBER_OF_CCS.set("4");

    MockExecutionEnvironment executionEnvironment(&hwInfo, false, 1u);
    executionEnvironment.incRefInternal();
    EXPECT_NO_THROW(executionEnvironment.adjustCcsCount());
}

HWCMDTEST_F(IGFX_XE_HP_CORE, DeviceTests, givenZexNumberOfCssEnvVariableDefinedForNonPvcWhenDeviceIsCreatedThenCreateDevicesWithProperCcsCount) {
    VariableBackup<UltHwConfig> backup(&ultHwConfig);
    ultHwConfig.useMockedPrepareDeviceEnvironmentsFunc = false;
    DebugManagerStateRestore restorer;

    debugManager.flags.ZEX_NUMBER_OF_CCS.set("1");
    debugManager.flags.SetCommandStreamReceiver.set(1);

    auto hwInfo = *defaultHwInfo;

    MockExecutionEnvironment executionEnvironment(&hwInfo, false, 1);
    executionEnvironment.incRefInternal();
    UltDeviceFactory deviceFactory{1, 0, executionEnvironment};

    {
        auto hardwareInfo = executionEnvironment.rootDeviceEnvironments[0]->getMutableHardwareInfo();
        hardwareInfo->gtSystemInfo.CCSInfo.NumberOfCCSEnabled = defaultHwInfo->gtSystemInfo.CCSInfo.NumberOfCCSEnabled;

        executionEnvironment.adjustCcsCount();
        EXPECT_EQ(std::min(1u, defaultHwInfo->gtSystemInfo.CCSInfo.NumberOfCCSEnabled), hardwareInfo->gtSystemInfo.CCSInfo.NumberOfCCSEnabled);
    }
}

HWCMDTEST_F(IGFX_XE_HP_CORE, DeviceTests, givenDeviceIsCreatedWithEmptyZexNumberOfCssEnvVariableAndHwInfoCcsCountIsModifiedWhenAdjustCcsCountForSpecificDeviceIsInvokedThenVerifyCcsCountIsAdjustedToOne) {
    VariableBackup<UltHwConfig> backup(&ultHwConfig);
    ultHwConfig.useMockedPrepareDeviceEnvironmentsFunc = false;
    DebugManagerStateRestore restorer;
    debugManager.flags.SetCommandStreamReceiver.set(1);
    debugManager.flags.ZEX_NUMBER_OF_CCS.set("");
    debugManager.flags.SetCommandStreamReceiver.set(1);

    auto hwInfo = *defaultHwInfo;

    MockExecutionEnvironment executionEnvironment(&hwInfo);
    executionEnvironment.incRefInternal();

    UltDeviceFactory deviceFactory{1, 0, executionEnvironment};

    auto device = deviceFactory.rootDevices[0];

    auto computeEngineGroupIndex = device->getEngineGroupIndexFromEngineGroupType(EngineGroupType::compute);
    auto computeEngineGroup = device->getRegularEngineGroups()[computeEngineGroupIndex];
    EXPECT_EQ(1u, computeEngineGroup.engines.size());

    auto hardwareInfo = executionEnvironment.rootDeviceEnvironments[0]->getMutableHardwareInfo();
    hardwareInfo->gtSystemInfo.CCSInfo.NumberOfCCSEnabled = defaultHwInfo->gtSystemInfo.CCSInfo.NumberOfCCSEnabled;

    executionEnvironment.adjustCcsCount();
    EXPECT_EQ(1u, hardwareInfo->gtSystemInfo.CCSInfo.NumberOfCCSEnabled);
}

HWTEST2_F(DeviceTests, givenZexNumberOfCssEnvVariableDefinedWhenDeviceIsCreatedThenCreateDevicesWithProperCcsCount, IsXeHpcCore) {

    VariableBackup<UltHwConfig> backup(&ultHwConfig);
    ultHwConfig.useMockedPrepareDeviceEnvironmentsFunc = false;
    DebugManagerStateRestore restorer;

    debugManager.flags.ZEX_NUMBER_OF_CCS.set("0:4,1:1,2:2,3:1");
    debugManager.flags.SetCommandStreamReceiver.set(1);

    auto hwInfo = *defaultHwInfo;

    MockExecutionEnvironment executionEnvironment(&hwInfo, false, 4);
    executionEnvironment.incRefInternal();
    UltDeviceFactory deviceFactory{4, 0, executionEnvironment};

    {
        auto device = deviceFactory.rootDevices[0];

        auto computeEngineGroupIndex = device->getEngineGroupIndexFromEngineGroupType(EngineGroupType::compute);
        auto computeEngineGroup = device->getRegularEngineGroups()[computeEngineGroupIndex];
        auto expectedNumberOfCcs = std::min(4u, defaultHwInfo->gtSystemInfo.CCSInfo.NumberOfCCSEnabled);
        EXPECT_EQ(expectedNumberOfCcs, computeEngineGroup.engines.size());
    }
    {
        auto device = deviceFactory.rootDevices[1];

        auto computeEngineGroupIndex = device->getEngineGroupIndexFromEngineGroupType(EngineGroupType::compute);
        auto computeEngineGroup = device->getRegularEngineGroups()[computeEngineGroupIndex];
        EXPECT_EQ(1u, computeEngineGroup.engines.size());
    }
    {
        auto device = deviceFactory.rootDevices[2];

        auto computeEngineGroupIndex = device->getEngineGroupIndexFromEngineGroupType(EngineGroupType::compute);
        auto computeEngineGroup = device->getRegularEngineGroups()[computeEngineGroupIndex];
        auto expectedNumberOfCcs = std::min(2u, defaultHwInfo->gtSystemInfo.CCSInfo.NumberOfCCSEnabled);
        EXPECT_EQ(expectedNumberOfCcs, computeEngineGroup.engines.size());
    }
    {
        auto device = deviceFactory.rootDevices[3];

        auto computeEngineGroupIndex = device->getEngineGroupIndexFromEngineGroupType(EngineGroupType::compute);
        auto computeEngineGroup = device->getRegularEngineGroups()[computeEngineGroupIndex];
        EXPECT_EQ(1u, computeEngineGroup.engines.size());
    }
}

HWTEST2_F(DeviceTests, givenDeviceIsCreatedWithMalformedZexNumberOfCssEnvVariableDefinedAndHwInfoCcsCountIsSetToDefaultWhenAdjustCcsCountForSpecificRootDeviceIsInvokedThenVerifyHwInfoCcsCountIsSet, IsXeHpcCore) {

    VariableBackup<UltHwConfig> backup(&ultHwConfig);
    ultHwConfig.useMockedPrepareDeviceEnvironmentsFunc = false;
    DebugManagerStateRestore restorer;

    debugManager.flags.ZEX_NUMBER_OF_CCS.set("0:");
    debugManager.flags.SetCommandStreamReceiver.set(1);

    auto hwInfo = *defaultHwInfo;

    MockExecutionEnvironment executionEnvironment(&hwInfo, false, 1);
    executionEnvironment.incRefInternal();

    UltDeviceFactory deviceFactory{1, 0, executionEnvironment};
    {
        auto hardwareInfo = executionEnvironment.rootDeviceEnvironments[0]->getMutableHardwareInfo();
        hardwareInfo->gtSystemInfo.CCSInfo.NumberOfCCSEnabled = defaultHwInfo->gtSystemInfo.CCSInfo.NumberOfCCSEnabled;

        executionEnvironment.adjustCcsCount(0);
        EXPECT_EQ(1u, hardwareInfo->gtSystemInfo.CCSInfo.NumberOfCCSEnabled);
    }
}

HWCMDTEST_F(IGFX_XE_HP_CORE, DeviceTests, givenDeviceIsCreatedWithZexNumberOfCssEnvVariableDefinedForXeHpAndHwInfoCcsCountIsSetToDefaultWhenAdjustCcsCountForSpecificRootDeviceIsInvokedThenVerifyHwInfoCcsCountIsRestoredForAllDevices) {

    VariableBackup<UltHwConfig> backup(&ultHwConfig);
    ultHwConfig.useMockedPrepareDeviceEnvironmentsFunc = false;
    DebugManagerStateRestore restorer;

    debugManager.flags.ZEX_NUMBER_OF_CCS.set("2");
    debugManager.flags.SetCommandStreamReceiver.set(1);

    auto hwInfo = *defaultHwInfo;

    MockExecutionEnvironment executionEnvironment(&hwInfo, false, 2);
    executionEnvironment.incRefInternal();

    UltDeviceFactory deviceFactory{2, 0, executionEnvironment};
    {
        auto hardwareInfo = executionEnvironment.rootDeviceEnvironments[0]->getMutableHardwareInfo();
        hardwareInfo->gtSystemInfo.CCSInfo.NumberOfCCSEnabled = defaultHwInfo->gtSystemInfo.CCSInfo.NumberOfCCSEnabled;

        executionEnvironment.adjustCcsCount(0);
        EXPECT_EQ(std::min(2u, defaultHwInfo->gtSystemInfo.CCSInfo.NumberOfCCSEnabled), hardwareInfo->gtSystemInfo.CCSInfo.NumberOfCCSEnabled);
    }

    {
        auto hardwareInfo = executionEnvironment.rootDeviceEnvironments[1]->getMutableHardwareInfo();
        hardwareInfo->gtSystemInfo.CCSInfo.NumberOfCCSEnabled = defaultHwInfo->gtSystemInfo.CCSInfo.NumberOfCCSEnabled;

        executionEnvironment.adjustCcsCount(1);
        EXPECT_EQ(std::min(2u, defaultHwInfo->gtSystemInfo.CCSInfo.NumberOfCCSEnabled), hardwareInfo->gtSystemInfo.CCSInfo.NumberOfCCSEnabled);
    }
}

HWTEST2_F(DeviceTests, givenDeviceIsCreatedWithZexNumberOfCssEnvVariableDefinedAndHwInfoCcsCountIsSetToDefaultWhenAdjustCcsCountForSpecificRootDeviceIsInvokedThenVerifyHwInfoCcsCountIsRestored, IsXeHpcCore) {

    VariableBackup<UltHwConfig> backup(&ultHwConfig);
    ultHwConfig.useMockedPrepareDeviceEnvironmentsFunc = false;
    DebugManagerStateRestore restorer;

    debugManager.flags.ZEX_NUMBER_OF_CCS.set("0:1,1:2");
    debugManager.flags.SetCommandStreamReceiver.set(1);

    auto hwInfo = *defaultHwInfo;

    MockExecutionEnvironment executionEnvironment(&hwInfo, false, 2);
    executionEnvironment.incRefInternal();

    UltDeviceFactory deviceFactory{2, 0, executionEnvironment};
    {
        auto hardwareInfo = executionEnvironment.rootDeviceEnvironments[0]->getMutableHardwareInfo();
        hardwareInfo->gtSystemInfo.CCSInfo.NumberOfCCSEnabled = defaultHwInfo->gtSystemInfo.CCSInfo.NumberOfCCSEnabled;

        executionEnvironment.adjustCcsCount(0);
        EXPECT_EQ(1u, hardwareInfo->gtSystemInfo.CCSInfo.NumberOfCCSEnabled);
    }

    {
        auto hardwareInfo = executionEnvironment.rootDeviceEnvironments[1]->getMutableHardwareInfo();
        hardwareInfo->gtSystemInfo.CCSInfo.NumberOfCCSEnabled = defaultHwInfo->gtSystemInfo.CCSInfo.NumberOfCCSEnabled;

        executionEnvironment.adjustCcsCount(1);
        EXPECT_EQ(std::min(2u, defaultHwInfo->gtSystemInfo.CCSInfo.NumberOfCCSEnabled), hardwareInfo->gtSystemInfo.CCSInfo.NumberOfCCSEnabled);
    }
}

HWTEST2_F(DeviceTests, givenDeviceIsCreatedWithAmbiguousZexNumberOfCssEnvVariableAndHwInfoCcsCountIsModifiedWhenAdjustCcsCountForSpecificDeviceIsInvokedThenVerifyCcsCountIsAdjustedToOne, IsXeHpcCore) {
    VariableBackup<UltHwConfig> backup(&ultHwConfig);
    ultHwConfig.useMockedPrepareDeviceEnvironmentsFunc = false;
    DebugManagerStateRestore restorer;
    debugManager.flags.SetCommandStreamReceiver.set(1);

    for (const auto &numberOfCcsString : {"default", ""}) {
        debugManager.flags.ZEX_NUMBER_OF_CCS.set(numberOfCcsString);

        auto hwInfo = *defaultHwInfo;

        MockExecutionEnvironment executionEnvironment(&hwInfo);
        executionEnvironment.incRefInternal();

        UltDeviceFactory deviceFactory{1, 0, executionEnvironment};

        auto device = deviceFactory.rootDevices[0];

        auto computeEngineGroupIndex = device->getEngineGroupIndexFromEngineGroupType(EngineGroupType::compute);
        auto computeEngineGroup = device->getRegularEngineGroups()[computeEngineGroupIndex];
        EXPECT_EQ(1u, computeEngineGroup.engines.size());

        auto hardwareInfo = executionEnvironment.rootDeviceEnvironments[0]->getMutableHardwareInfo();
        hardwareInfo->gtSystemInfo.CCSInfo.NumberOfCCSEnabled = defaultHwInfo->gtSystemInfo.CCSInfo.NumberOfCCSEnabled;

        executionEnvironment.adjustCcsCount(0);
        EXPECT_EQ(1u, hardwareInfo->gtSystemInfo.CCSInfo.NumberOfCCSEnabled);
    }
}

HWTEST2_F(DeviceTests, givenZexNumberOfCssAndZeAffinityMaskSetWhenDeviceIsCreatedThenProperNumberOfCcsIsExposed, IsXeHpcCore) {

    VariableBackup<UltHwConfig> backup(&ultHwConfig);
    ultHwConfig.useMockedPrepareDeviceEnvironmentsFunc = false;
    DebugManagerStateRestore restorer;

    debugManager.flags.CreateMultipleRootDevices.set(2);
    debugManager.flags.ZE_AFFINITY_MASK.set("1");
    debugManager.flags.ZEX_NUMBER_OF_CCS.set("0:1,1:2");
    debugManager.flags.SetCommandStreamReceiver.set(1);

    auto hwInfo = *defaultHwInfo;

    MockExecutionEnvironment executionEnvironment(&hwInfo, false, 2);
    executionEnvironment.incRefInternal();

    auto devices = DeviceFactory::createDevices(executionEnvironment);

    {
        auto device = devices[0].get();

        EXPECT_EQ(0u, device->getRootDeviceIndex());
        auto computeEngineGroupIndex = device->getEngineGroupIndexFromEngineGroupType(EngineGroupType::compute);
        auto computeEngineGroup = device->getRegularEngineGroups()[computeEngineGroupIndex];
        EXPECT_EQ(1u, computeEngineGroup.engines.size());
    }
}

HWCMDTEST_F(IGFX_XE_HP_CORE, DeviceTests, givenZeAffinityMaskSetAndTilesAsDevicesModelThenProperSubDeviceHierarchyMapisSet) {
    VariableBackup<UltHwConfig> backup(&ultHwConfig);
    ultHwConfig.useMockedPrepareDeviceEnvironmentsFunc = false;
    DebugManagerStateRestore restorer;
    debugManager.flags.ZE_FLAT_DEVICE_HIERARCHY.set("FLAT");

    uint32_t numRootDevices = 4;
    uint32_t numSubDevices = 4;

    debugManager.flags.CreateMultipleRootDevices.set(numRootDevices);
    debugManager.flags.CreateMultipleSubDevices.set(numSubDevices);

    uint32_t expectedRootDevices = 4;
    debugManager.flags.ZE_AFFINITY_MASK.set("0,3,4,1.1,9,15,25");

    debugManager.flags.SetCommandStreamReceiver.set(1);
    debugManager.flags.ContextGroupSize.set(0);
    debugManager.flags.ForcePreemptionMode.set(1);

    auto hwInfo = *defaultHwInfo;

    MockExecutionEnvironment executionEnvironment(&hwInfo, false, numRootDevices);
    executionEnvironment.incRefInternal();

    auto devices = DeviceFactory::createDevices(executionEnvironment);
    EXPECT_EQ(devices.size(), expectedRootDevices);
    std::vector<uint32_t> expectedRootDeviceIndices = {0, 0, 1, 2};
    std::vector<uint32_t> expectedSubDeviceIndices = {0, 3, 0, 1};
    for (uint32_t i = 0u; i < devices.size(); i++) {
        std::tuple<uint32_t, uint32_t, uint32_t> subDeviceMap;
        EXPECT_TRUE(executionEnvironment.getSubDeviceHierarchy(i, &subDeviceMap));
        auto hwRootDeviceIndex = std::get<0>(subDeviceMap);
        auto hwSubDeviceIndex = std::get<1>(subDeviceMap);
        auto hwSubDevicesCount = std::get<2>(subDeviceMap);
        EXPECT_EQ(hwRootDeviceIndex, expectedRootDeviceIndices[i]);
        EXPECT_EQ(hwSubDeviceIndex, expectedSubDeviceIndices[i]);
        EXPECT_EQ(hwSubDevicesCount, numSubDevices);
    }
}

HWCMDTEST_F(IGFX_XE_HP_CORE, DeviceTests, givenZeAffinityMaskSetAndTilesAsDevicesModelThenProperSubDeviceIDisReturned) {

    DebugManagerStateRestore restorer;

    uint32_t numRootDevices = 4;
    uint32_t numSubDevices = 4;
    debugManager.flags.CreateMultipleRootDevices.set(numRootDevices);
    debugManager.flags.CreateMultipleSubDevices.set(numSubDevices);

    debugManager.flags.ZE_FLAT_DEVICE_HIERARCHY.set("FLAT");
    debugManager.flags.ZE_AFFINITY_MASK.set("0,1,2,3,"
                                            "5,7,"
                                            "11,"
                                            "12,13,14,15");

    std::vector<uint32_t> expectedRootDeviceIds = {0, 1, 2, 3};
    std::vector<uint32_t> expectedRootDeviceSubDeviceIds = {0, 1, 3, 0};
    std::vector<std::vector<uint32_t>> expectedSubDeviceIdsForAllDevices = {{0, 1, 2, 3}, {1, 3}, {}, {0, 1, 2, 3}};
    std::vector<uint32_t> expectedNumSubDevice = {4, 2, 0, 4};

    debugManager.flags.SetCommandStreamReceiver.set(1);
    debugManager.flags.ContextGroupSize.set(0);
    debugManager.flags.ForcePreemptionMode.set(1);

    VariableBackup<UltHwConfig> backup(&ultHwConfig);
    ultHwConfig.useMockedPrepareDeviceEnvironmentsFunc = false;

    auto hwInfo = *defaultHwInfo;

    MockExecutionEnvironment executionEnvironment(&hwInfo, false, numRootDevices);
    executionEnvironment.incRefInternal();

    uint32_t expectedRootDevices = numRootDevices;
    auto devices = DeviceFactory::createDevices(executionEnvironment);
    EXPECT_EQ(devices.size(), expectedRootDevices);

    for (uint32_t i = 0; i < devices.size(); i++) {
        auto device = devices[i].get();

        auto rootDeviceId = device->getRootDeviceIndex();
        EXPECT_EQ(expectedRootDeviceIds[i], rootDeviceId);

        auto rootSubDeviceId = SubDevice::getSubDeviceId(*device);
        EXPECT_EQ(expectedRootDeviceSubDeviceIds[i], rootSubDeviceId);

        auto rootNumSubDevices = device->getNumSubDevices();
        EXPECT_EQ(expectedNumSubDevice[i], rootNumSubDevices);

        uint32_t j = 0;
        for (auto &subDevice : device->getSubDevices()) {
            if (subDevice == nullptr) {
                continue;
            }

            auto subDeviceIndex = expectedSubDeviceIdsForAllDevices[i][j];
            EXPECT_EQ(subDeviceIndex, SubDevice::getSubDeviceId(*subDevice));
            j++;
        }
    }
}

HWCMDTEST_F(IGFX_XE_HP_CORE, DeviceTests, givenZeAffinityMaskSetAndTilesAsDevicesModelThenProperSubDeviceIDsAreReturned) {

    DebugManagerStateRestore restorer;

    uint32_t numRootDevices = 4;
    uint32_t numSubDevices = 4;
    debugManager.flags.CreateMultipleRootDevices.set(numRootDevices);
    debugManager.flags.CreateMultipleSubDevices.set(numSubDevices);

    debugManager.flags.ZE_FLAT_DEVICE_HIERARCHY.set("FLAT");
    debugManager.flags.ZE_AFFINITY_MASK.set("0,1,2,3,"
                                            "5,7,"
                                            "11,"
                                            "12,13,14,15");

    std::vector<uint32_t> expectedRootDeviceIds = {0, 1, 2, 3};
    std::vector<uint32_t> expectedRootDeviceSubDeviceIds = {0, 1, 3, 0};
    std::vector<std::vector<uint32_t>> expectedSubDeviceIdsForAllDevices = {{0, 1, 2, 3}, {1, 3}, {3}, {0, 1, 2, 3}};
    std::vector<uint32_t> expectedNumSubDevice = {4, 2, 0, 4};

    debugManager.flags.SetCommandStreamReceiver.set(1);
    debugManager.flags.ContextGroupSize.set(0);
    debugManager.flags.ForcePreemptionMode.set(1);

    VariableBackup<UltHwConfig> backup(&ultHwConfig);
    ultHwConfig.useMockedPrepareDeviceEnvironmentsFunc = false;

    auto hwInfo = *defaultHwInfo;

    MockExecutionEnvironment executionEnvironment(&hwInfo, false, numRootDevices);
    executionEnvironment.incRefInternal();

    uint32_t expectedRootDevices = numRootDevices;
    auto devices = DeviceFactory::createDevices(executionEnvironment);
    EXPECT_EQ(devices.size(), expectedRootDevices);

    for (uint32_t i = 0; i < devices.size(); i++) {
        auto device = devices[i].get();

        auto rootDeviceId = device->getRootDeviceIndex();
        EXPECT_EQ(expectedRootDeviceIds[i], rootDeviceId);

        auto rootSubDeviceId = SubDevice::getSubDeviceId(*device);
        EXPECT_EQ(expectedRootDeviceSubDeviceIds[i], rootSubDeviceId);

        auto rootNumSubDevices = device->getNumSubDevices();
        EXPECT_EQ(expectedNumSubDevice[i], rootNumSubDevices);

        auto subDeviceIds = SubDevice::getSubDeviceIdsFromDevice(*device);
        EXPECT_EQ(expectedSubDeviceIdsForAllDevices[i].size(), subDeviceIds.size());
        for (uint32_t j = 0; j < subDeviceIds.size(); j++) {
            EXPECT_EQ(expectedSubDeviceIdsForAllDevices[i][j], subDeviceIds[j]);
        }
    }
}

HWCMDTEST_F(IGFX_XE_HP_CORE, DeviceTests, givenZeAffinityMaskSetThenProperSubDeviceIDisReturned) {

    DebugManagerStateRestore restorer;

    uint32_t numRootDevices = 4;
    uint32_t numSubDevices = 4;
    debugManager.flags.CreateMultipleRootDevices.set(numRootDevices);
    debugManager.flags.CreateMultipleSubDevices.set(numSubDevices);

    debugManager.flags.ZE_FLAT_DEVICE_HIERARCHY.set("COMPOSITE");
    debugManager.flags.ZE_AFFINITY_MASK.set("0.0,0.1,0.2,0.3,"
                                            "1.1,1.3,"
                                            "2.3,"
                                            "3.0,3.1,3.2,3.3");

    std::vector<uint32_t> expectedRootDeviceIds = {0, 1, 2, 3};
    std::vector<uint32_t> expectedRootDeviceSubDeviceIds = {0, 1, 3, 0};
    std::vector<std::vector<uint32_t>> expectedSubDeviceIdsForAllDevices = {{0, 1, 2, 3}, {1, 3}, {}, {0, 1, 2, 3}};
    std::vector<uint32_t> expectedNumSubDevice = {4, 2, 0, 4};

    debugManager.flags.SetCommandStreamReceiver.set(1);
    debugManager.flags.ContextGroupSize.set(0);
    debugManager.flags.ForcePreemptionMode.set(1);

    VariableBackup<UltHwConfig> backup(&ultHwConfig);
    ultHwConfig.useMockedPrepareDeviceEnvironmentsFunc = false;

    auto hwInfo = *defaultHwInfo;

    MockExecutionEnvironment executionEnvironment(&hwInfo, false, numRootDevices);
    executionEnvironment.incRefInternal();

    uint32_t expectedRootDevices = numRootDevices;
    auto devices = DeviceFactory::createDevices(executionEnvironment);
    EXPECT_EQ(devices.size(), expectedRootDevices);

    for (uint32_t i = 0; i < devices.size(); i++) {
        auto device = devices[i].get();

        auto rootDeviceId = device->getRootDeviceIndex();
        EXPECT_EQ(expectedRootDeviceIds[i], rootDeviceId);

        auto rootSubDeviceId = SubDevice::getSubDeviceId(*device);
        EXPECT_EQ(expectedRootDeviceSubDeviceIds[i], rootSubDeviceId);

        auto rootNumSubDevices = device->getNumSubDevices();
        EXPECT_EQ(expectedNumSubDevice[i], rootNumSubDevices);

        uint32_t j = 0;
        for (auto &subDevice : device->getSubDevices()) {
            if (subDevice == nullptr) {
                continue;
            }

            auto subDeviceIndex = expectedSubDeviceIdsForAllDevices[i][j];
            EXPECT_EQ(subDeviceIndex, SubDevice::getSubDeviceId(*subDevice));
            j++;
        }
    }
}

HWCMDTEST_F(IGFX_XE_HP_CORE, DeviceTests, givenZeAffinityMaskSetThenProperSubDeviceIDsAreReturned) {

    DebugManagerStateRestore restorer;

    uint32_t numRootDevices = 4;
    uint32_t numSubDevices = 4;
    debugManager.flags.CreateMultipleRootDevices.set(numRootDevices);
    debugManager.flags.CreateMultipleSubDevices.set(numSubDevices);

    debugManager.flags.ZE_FLAT_DEVICE_HIERARCHY.set("COMPOSITE");
    debugManager.flags.ZE_AFFINITY_MASK.set("0.0,0.1,0.2,0.3,"
                                            "1.1,1.3,"
                                            "2.3,"
                                            "3.0,3.1,3.2,3.3");

    std::vector<uint32_t> expectedRootDeviceIds = {0, 1, 2, 3};
    std::vector<uint32_t> expectedRootDeviceSubDeviceIds = {0, 1, 3, 0};
    std::vector<std::vector<uint32_t>> expectedSubDeviceIdsForAllDevices = {{0, 1, 2, 3}, {1, 3}, {3}, {0, 1, 2, 3}};
    std::vector<uint32_t> expectedNumSubDevice = {4, 2, 0, 4};

    debugManager.flags.SetCommandStreamReceiver.set(1);
    debugManager.flags.ContextGroupSize.set(0);
    debugManager.flags.ForcePreemptionMode.set(1);

    VariableBackup<UltHwConfig> backup(&ultHwConfig);
    ultHwConfig.useMockedPrepareDeviceEnvironmentsFunc = false;

    auto hwInfo = *defaultHwInfo;

    MockExecutionEnvironment executionEnvironment(&hwInfo, false, numRootDevices);
    executionEnvironment.incRefInternal();

    uint32_t expectedRootDevices = numRootDevices;
    auto devices = DeviceFactory::createDevices(executionEnvironment);
    EXPECT_EQ(devices.size(), expectedRootDevices);

    for (uint32_t i = 0; i < devices.size(); i++) {
        auto device = devices[i].get();

        auto rootDeviceId = device->getRootDeviceIndex();
        EXPECT_EQ(expectedRootDeviceIds[i], rootDeviceId);

        auto rootSubDeviceId = SubDevice::getSubDeviceId(*device);
        EXPECT_EQ(expectedRootDeviceSubDeviceIds[i], rootSubDeviceId);

        auto rootNumSubDevices = device->getNumSubDevices();
        EXPECT_EQ(expectedNumSubDevice[i], rootNumSubDevices);

        auto subDeviceIds = SubDevice::getSubDeviceIdsFromDevice(*device);
        EXPECT_EQ(expectedSubDeviceIdsForAllDevices[i].size(), subDeviceIds.size());
        for (uint32_t j = 0; j < subDeviceIds.size(); j++) {
            EXPECT_EQ(expectedSubDeviceIdsForAllDevices[i][j], subDeviceIds[j]);
        }
    }
}

TEST_F(DeviceTests, givenZeAffinityMaskSetThenProperSubDeviceHierarchyMapIsSet) {
    VariableBackup<UltHwConfig> backup(&ultHwConfig);
    ultHwConfig.useMockedPrepareDeviceEnvironmentsFunc = false;
    DebugManagerStateRestore restorer;
    debugManager.flags.ZE_FLAT_DEVICE_HIERARCHY.set("COMPOSITE");

    uint32_t numRootDevices = 4;
    uint32_t numSubDevices = 4;

    debugManager.flags.CreateMultipleRootDevices.set(numRootDevices);
    debugManager.flags.CreateMultipleSubDevices.set(numSubDevices);

    uint32_t expectedRootDevices = 4;
    debugManager.flags.ZE_AFFINITY_MASK.set("0.2,1.2,2.3,3.3,15,25");

    debugManager.flags.SetCommandStreamReceiver.set(1);
    debugManager.flags.ContextGroupSize.set(0);
    debugManager.flags.ForcePreemptionMode.set(1);

    auto hwInfo = *defaultHwInfo;

    MockExecutionEnvironment executionEnvironment(&hwInfo, false, numRootDevices);
    executionEnvironment.incRefInternal();

    auto devices = DeviceFactory::createDevices(executionEnvironment);
    EXPECT_EQ(devices.size(), expectedRootDevices);
    std::vector<uint32_t> expectedRootDeviceIndices = {0, 1, 2, 3};
    std::vector<uint32_t> expectedSubDeviceIndices = {2, 2, 3, 3};
    for (uint32_t i = 0u; i < devices.size(); i++) {
        std::tuple<uint32_t, uint32_t, uint32_t> subDeviceMap;
        EXPECT_TRUE(executionEnvironment.getSubDeviceHierarchy(i, &subDeviceMap));
        auto hwRootDeviceIndex = std::get<0>(subDeviceMap);
        auto hwSubDeviceIndex = std::get<1>(subDeviceMap);
        auto hwSubDevicesCount = std::get<2>(subDeviceMap);
        EXPECT_EQ(hwRootDeviceIndex, expectedRootDeviceIndices[i]);
        EXPECT_EQ(hwSubDeviceIndex, expectedSubDeviceIndices[i]);
        EXPECT_EQ(hwSubDevicesCount, numSubDevices);
    }
}

TEST_F(DeviceTests, givenZeAffinityMaskSetWithoutTilesThenProperSubDeviceHierarchyMapisUnset) {
    VariableBackup<UltHwConfig> backup(&ultHwConfig);
    ultHwConfig.useMockedPrepareDeviceEnvironmentsFunc = false;
    DebugManagerStateRestore restorer;
    debugManager.flags.ZE_FLAT_DEVICE_HIERARCHY.set("COMPOSITE");

    uint32_t numRootDevices = 2;
    uint32_t numSubDevices = 2;

    debugManager.flags.CreateMultipleRootDevices.set(numRootDevices);
    debugManager.flags.CreateMultipleSubDevices.set(numSubDevices);

    uint32_t expectedRootDevices = 2;
    debugManager.flags.ZE_AFFINITY_MASK.set("0,1,15,25");

    debugManager.flags.SetCommandStreamReceiver.set(1);
    debugManager.flags.ContextGroupSize.set(0);
    debugManager.flags.ForcePreemptionMode.set(1);

    auto hwInfo = *defaultHwInfo;

    MockExecutionEnvironment executionEnvironment(&hwInfo, false, numRootDevices);
    executionEnvironment.incRefInternal();

    auto devices = DeviceFactory::createDevices(executionEnvironment);
    EXPECT_EQ(devices.size(), expectedRootDevices);
    for (uint32_t i = 0u; i < devices.size(); i++) {
        std::tuple<uint32_t, uint32_t, uint32_t> subDeviceMap;
        EXPECT_FALSE(executionEnvironment.getSubDeviceHierarchy(i, &subDeviceMap));
    }
}

TEST_F(DeviceTests, givenZeAffinityMaskSetWhenAllocateRTDispatchGlobalsIsCalledThenRTDispatchGlobalsIsAllocated) {
    VariableBackup<UltHwConfig> backup(&ultHwConfig);
    ultHwConfig.useMockedPrepareDeviceEnvironmentsFunc = false;
    DebugManagerStateRestore restorer;
    debugManager.flags.ZE_FLAT_DEVICE_HIERARCHY.set("COMPOSITE");

    uint32_t numRootDevices = 4;
    uint32_t numSubDevices = 4;

    debugManager.flags.CreateMultipleRootDevices.set(numRootDevices);
    debugManager.flags.CreateMultipleSubDevices.set(numSubDevices);

    uint32_t expectedRootDevices = 4;
    debugManager.flags.ZE_AFFINITY_MASK.set("0.2,1.2,2.3,3.3");

    auto hwInfo = *defaultHwInfo;

    MockExecutionEnvironment executionEnvironment(&hwInfo, false, numRootDevices);
    executionEnvironment.incRefInternal();

    auto devices = DeviceFactory::createDevices(executionEnvironment);
    EXPECT_EQ(devices.size(), expectedRootDevices);
    for (uint32_t i = 0u; i < devices.size(); i++) {
        devices[0]->initializeRayTracing(5);
        EXPECT_NE(nullptr, devices[0]->getRTDispatchGlobals(3));
    }
}

TEST_F(DeviceTests, givenDifferentHierarchiesWithoutSubDevicesThenNumSubDevicesIsZero) {
    VariableBackup<UltHwConfig> backup(&ultHwConfig);
    ultHwConfig.useMockedPrepareDeviceEnvironmentsFunc = false;
    DebugManagerStateRestore restorer;

    uint32_t numRootDevices = 4;

    debugManager.flags.CreateMultipleRootDevices.set(numRootDevices);

    auto hwInfo = *defaultHwInfo;

    std::string hierarchies[] = {"COMPOSITE", "FLAT", "COMBINED"};
    for (std::string hierarchy : hierarchies) {
        debugManager.flags.ZE_FLAT_DEVICE_HIERARCHY.set(hierarchy);

        MockExecutionEnvironment executionEnvironment(&hwInfo, false, numRootDevices);
        executionEnvironment.incRefInternal();

        auto devices = DeviceFactory::createDevices(executionEnvironment);
        EXPECT_EQ(devices.size(), numRootDevices);

        for (uint32_t i = 0u; i < devices.size(); i++) {
            EXPECT_EQ(devices[i]->getNumSubDevices(), 0u);
        }
    }
}

TEST_F(DeviceTests, givenZeAffinityMaskSetWithDifferentHierarchiesThenNumSubDevicesIsCorrect) {
    VariableBackup<UltHwConfig> backup(&ultHwConfig);
    ultHwConfig.useMockedPrepareDeviceEnvironmentsFunc = false;
    DebugManagerStateRestore restorer;

    uint32_t numRootDevices = 4;
    uint32_t numSubDevices = 2;
    uint32_t expectedNumSubDevices;

    debugManager.flags.CreateMultipleRootDevices.set(numRootDevices);
    debugManager.flags.CreateMultipleSubDevices.set(numSubDevices);
    debugManager.flags.ZE_AFFINITY_MASK.set("0,2");

    auto hwInfo = *defaultHwInfo;

    std::string hierarchies[] = {"COMPOSITE", "FLAT", "COMBINED"};
    for (std::string hierarchy : hierarchies) {
        debugManager.flags.ZE_FLAT_DEVICE_HIERARCHY.set(hierarchy);

        MockExecutionEnvironment executionEnvironment(&hwInfo, false, numRootDevices);
        executionEnvironment.incRefInternal();

        auto devices = DeviceFactory::createDevices(executionEnvironment);
        EXPECT_EQ(devices.size(), 2u);

        if (hierarchy == "COMPOSITE") {
            expectedNumSubDevices = 2u;
        } else if (hierarchy == "FLAT") {
            expectedNumSubDevices = 0u;
        } else if (hierarchy == "COMBINED") {
            expectedNumSubDevices = 1u;
        }

        for (uint32_t i = 0u; i < devices.size(); i++) {
            EXPECT_EQ(devices[i]->getNumSubDevices(), expectedNumSubDevices);
        }
    }
}

HWTEST2_F(DeviceTests, givenZexNumberOfCssEnvVariableIsLargerThanNumberOfAvailableCcsCountWhenDeviceIsCreatedThenCreateDevicesWithAvailableCcsCount, IsXeHpcCore) {
    VariableBackup<UltHwConfig> backup(&ultHwConfig);
    ultHwConfig.useMockedPrepareDeviceEnvironmentsFunc = false;
    DebugManagerStateRestore restorer;

    debugManager.flags.ZEX_NUMBER_OF_CCS.set("0:13");
    debugManager.flags.SetCommandStreamReceiver.set(1);

    auto hwInfo = *defaultHwInfo;

    MockExecutionEnvironment executionEnvironment(&hwInfo);
    executionEnvironment.incRefInternal();

    UltDeviceFactory deviceFactory{1, 0, executionEnvironment};

    auto device = deviceFactory.rootDevices[0];

    auto computeEngineGroupIndex = device->getEngineGroupIndexFromEngineGroupType(EngineGroupType::compute);
    auto computeEngineGroup = device->getRegularEngineGroups()[computeEngineGroupIndex];
    EXPECT_EQ(defaultHwInfo->gtSystemInfo.CCSInfo.NumberOfCCSEnabled, computeEngineGroup.engines.size());
}

HWCMDTEST_F(IGFX_XE_HP_CORE, DeviceTests, givenDebuggableOsContextWhenDeviceCreatesEnginesThenDeviceIsInitializedWithFirstSubmission) {
    VariableBackup<UltHwConfig> backup(&ultHwConfig);
    ultHwConfig.useFirstSubmissionInitDevice = true;

    auto hwInfo = *defaultHwInfo;
    hardwareInfoSetup[hwInfo.platform.eProductFamily](&hwInfo, true);

    MockExecutionEnvironment executionEnvironment(&hwInfo);
    executionEnvironment.memoryManager.reset(new MockMemoryManagerWithDebuggableOsContext(executionEnvironment));
    executionEnvironment.incRefInternal();

    UltDeviceFactory deviceFactory{1, 0, executionEnvironment};

    auto device = deviceFactory.rootDevices[0];
    auto csr = device->allEngines[device->defaultEngineIndex].commandStreamReceiver;
    EXPECT_EQ(1u, csr->peekLatestSentTaskCount());
}

HWCMDTEST_F(IGFX_XE_HP_CORE, DeviceTests, whenDeviceCreatesEnginesThenDeviceIsInitializedWithFirstSubmission) {
    VariableBackup<UltHwConfig> backup(&ultHwConfig);
    ultHwConfig.useFirstSubmissionInitDevice = true;

    auto hwInfo = *defaultHwInfo;
    hardwareInfoSetup[hwInfo.platform.eProductFamily](&hwInfo, true);

    MockExecutionEnvironment executionEnvironment(&hwInfo);
    executionEnvironment.incRefInternal();

    UltDeviceFactory deviceFactory{1, 0, executionEnvironment};

    auto device = deviceFactory.rootDevices[0];
    auto csr = device->allEngines[device->defaultEngineIndex].commandStreamReceiver;

    if (device->isInitDeviceWithFirstSubmissionSupported(csr->getType())) {
        EXPECT_EQ(1u, csr->peekLatestSentTaskCount());
    }
}

HWCMDTEST_F(IGFX_XE_HP_CORE, DeviceTests, givenSysmanNoContextModeWhenDeviceCreatesEnginesThenDeviceIsNotInitializedWithFirstSubmission) {
    VariableBackup<UltHwConfig> backup(&ultHwConfig);
    ultHwConfig.useFirstSubmissionInitDevice = true;

    DebugManagerStateRestore restorer;
    debugManager.flags.NEO_L0_SYSMAN_NO_CONTEXT_MODE.set(true);

    auto hwInfo = *defaultHwInfo;
    hardwareInfoSetup[hwInfo.platform.eProductFamily](&hwInfo, true);

    MockExecutionEnvironment executionEnvironment(&hwInfo);
    executionEnvironment.incRefInternal();

    UltDeviceFactory deviceFactory{1, 0, executionEnvironment};

    auto device = deviceFactory.rootDevices[0];
    auto csr = device->allEngines[device->defaultEngineIndex].commandStreamReceiver;
    auto ultCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(csr);

    EXPECT_EQ(0u, ultCsr->initializeDeviceWithFirstSubmissionCalled);
    EXPECT_EQ(0u, csr->peekLatestSentTaskCount());
}

HWCMDTEST_F(IGFX_XE_HP_CORE, DeviceTests, givenSysmanNoContextModeWhenDeviceCreatesEnginesWithDeferFlagThenDeviceIsNotInitializedWithFirstSubmission) {
    VariableBackup<UltHwConfig> backup(&ultHwConfig);
    ultHwConfig.useFirstSubmissionInitDevice = true;
    DebugManagerStateRestore restorer;
    debugManager.flags.DeferStateInitSubmissionToFirstRegularUsage.set(-1);
    debugManager.flags.NEO_L0_SYSMAN_NO_CONTEXT_MODE.set(true);

    auto hwInfo = *defaultHwInfo;
    hardwareInfoSetup[hwInfo.platform.eProductFamily](&hwInfo, true);

    MockExecutionEnvironment executionEnvironment(&hwInfo);
    executionEnvironment.incRefInternal();

    UltDeviceFactory deviceFactory{1, 0, executionEnvironment};

    auto device = deviceFactory.rootDevices[0];

    for (auto &engine : device->allEngines) {
        auto ultCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(engine.commandStreamReceiver);
        EXPECT_EQ(0u, ultCsr->initializeDeviceWithFirstSubmissionCalled);
    }
}

TEST(FailDeviceTest, GivenFailedDeviceWhenCreatingDeviceThenNullIsReturned) {
    auto hwInfo = defaultHwInfo.get();
    DebugManagerStateRestore dbgRestore;
    debugManager.flags.ForcePreemptionMode.set(static_cast<int32_t>(NEO::PreemptionMode::Disabled));
    auto pDevice = MockDevice::createWithNewExecutionEnvironment<FailDevice>(hwInfo);

    EXPECT_EQ(nullptr, pDevice);
}

TEST(FailDeviceTest, GivenMidThreadPreemptionAndFailedDeviceWhenCreatingDeviceThenNullIsReturned) {
    VariableBackup<bool> backupSipInitType(&MockSipData::useMockSip, true);
    VariableBackup<bool> mockSipCalled(&NEO::MockSipData::called, false);
    DebugManagerStateRestore dbgRestore;
    debugManager.flags.ForcePreemptionMode.set(static_cast<int32_t>(PreemptionMode::MidThread));
    auto pDevice = MockDevice::createWithNewExecutionEnvironment<FailDeviceAfterOne>(defaultHwInfo.get());

    EXPECT_EQ(nullptr, pDevice);
}

TEST(FailDeviceTest, GivenMidThreadPreemptionAndZeroPreemptionSurfaceSizeWhenCreatingDeviceThenNullIsReturnedAndErrorIsPrinted) {
    HardwareInfo hwInfo = *defaultHwInfo;
    hwInfo.capabilityTable.requiredPreemptionSurfaceSize = 0;

    for (const int32_t allocationOnDemand : {0, 1}) {
        StreamCapture capture;
        capture.captureStderr();
        DebugManagerStateRestore dbgRestore;
        debugManager.flags.ForcePreemptionMode.set(static_cast<int32_t>(PreemptionMode::MidThread));
        debugManager.flags.MidThreadPreemptionAllocationOnDemand.set(allocationOnDemand);
        debugManager.flags.PrintDebugMessages.set(1);

        auto device = std::unique_ptr<MockDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(&hwInfo));
        auto output = capture.getCapturedStderr();

        EXPECT_EQ(std::string("Mid-thread preemption cannot be initialized, preemption surface size is 0.\n"), output);
        EXPECT_EQ(nullptr, device);
    }
}

TEST(FailDeviceTest, GivenMultiTileDeviceInSingleDeviceModeAndMidThreadPreemptionAndZeroPreemptionSurfaceSizeWhenCreatingDeviceThenNullIsReturnedAndErrorIsPrinted) {
    HardwareInfo hwInfo = *defaultHwInfo;
    hwInfo.featureTable.flags.ftrCCSNode = true;
    hwInfo.capabilityTable.defaultEngineType = aub_stream::ENGINE_CCS;
    hwInfo.gtSystemInfo.CCSInfo.NumberOfCCSEnabled = 1;
    hwInfo.capabilityTable.requiredPreemptionSurfaceSize = 0;

    StreamCapture capture;
    capture.captureStderr();
    DebugManagerStateRestore dbgRestore;
    debugManager.flags.CreateMultipleSubDevices.set(2);
    debugManager.flags.ForcePreemptionMode.set(static_cast<int32_t>(PreemptionMode::MidThread));
    debugManager.flags.PrintDebugMessages.set(1);
    auto executionEnvironment = MockDevice::prepareExecutionEnvironment(&hwInfo, 0u);
    executionEnvironment->rootDeviceEnvironments[0]->setExposeSingleDeviceMode(true);

    auto device = std::unique_ptr<MockDevice>(MockDevice::createWithExecutionEnvironment<MockDevice>(&hwInfo, executionEnvironment, 0u));
    auto output = capture.getCapturedStderr();

    EXPECT_EQ(std::string("Mid-thread preemption cannot be initialized, preemption surface size is 0.\n"), output);
    EXPECT_EQ(nullptr, device);
}

TEST_F(DeviceTests, givenDeviceMidThreadPreemptionWhenDebuggerDisabledThenStateSipRequired) {
    auto device = std::unique_ptr<MockDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(defaultHwInfo.get()));

    device->setPreemptionMode(NEO::PreemptionMode::MidThread);
    EXPECT_TRUE(device->isStateSipRequired());
}

TEST_F(DeviceTests, givenDeviceThreadGroupPreemptionWhenDebuggerEnabledThenStateSipRequired) {
    auto device = std::unique_ptr<MockDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(defaultHwInfo.get()));
    device->setPreemptionMode(NEO::PreemptionMode::ThreadGroup);
    device->getExecutionEnvironment()->rootDeviceEnvironments[0]->initDebuggerL0(device.get());
    EXPECT_TRUE(device->isStateSipRequired());
}

TEST_F(DeviceTests, givenDeviceThreadGroupPreemptionWhenDebuggerDisabledThenStateSipNotRequired) {
    auto device = std::unique_ptr<MockDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(defaultHwInfo.get()));
    device->setPreemptionMode(NEO::PreemptionMode::ThreadGroup);
    EXPECT_FALSE(device->isStateSipRequired());
}

HWTEST_F(DeviceTests, givenSipSourceWhenCheckingStateSipAndCompilerInterfaceRequirementsThenCompilerInterfaceIsRequiredOnlyForBuiltinsSip) {
    DebugManagerStateRestore restorer;
    auto device = std::unique_ptr<MockDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(defaultHwInfo.get()));
    RAIIGfxCoreHelperFactory<MockGfxCoreHelperHw<FamilyType>> gfxCoreHelperBackup{*device->executionEnvironment->rootDeviceEnvironments[0]};
    auto debugger = reinterpret_cast<Debugger *>(0x1234);

    const std::array<std::tuple<bool, const char *, bool>, 3> sipSources = {{
        {false, "unk", true},
        {true, "unk", false},
        {false, "sip.bin", false},
    }};
    const std::array<std::tuple<PreemptionMode, Debugger *, bool>, 4> testParameters = {{
        {PreemptionMode::Disabled, nullptr, false},
        {PreemptionMode::MidThread, nullptr, true},
        {PreemptionMode::Disabled, debugger, true},
        {PreemptionMode::MidThread, debugger, true},
    }};
    for (const auto &[sipExternalLibRequired, sipBinaryFile, builtinsSip] : sipSources) {
        gfxCoreHelperBackup.mockGfxCoreHelper->sipExternalLibRequired = sipExternalLibRequired;
        debugManager.flags.LoadBinarySipFromFile.set(sipBinaryFile);

        for (const auto &[preemptionMode, deviceDebugger, stateSipRequired] : testParameters) {
            device->setPreemptionMode(preemptionMode);
            device->setDebugger(deviceDebugger);

            EXPECT_EQ(stateSipRequired, device->isStateSipRequired());
            EXPECT_EQ(stateSipRequired && builtinsSip, device->isCompilerInterfaceRequired());
        }
    }
    device->setDebugger(nullptr);
}

HWTEST_F(DeviceTests, givenBuiltinsSipWithoutCompilerInterfaceWhenCreatingDeviceThenDeviceIsCreatedOnlyWhenStateSipIsNotRequired) {
    const std::array<std::tuple<PreemptionMode, NEO::DebuggingMode, bool>, 3> testParameters = {{
        {PreemptionMode::MidThread, NEO::DebuggingMode::disabled, false},
        {PreemptionMode::ThreadGroup, NEO::DebuggingMode::online, false},
        {PreemptionMode::ThreadGroup, NEO::DebuggingMode::disabled, true},
    }};
    for (const auto &[preemptionMode, debuggingMode, deviceCreated] : testParameters) {
        auto executionEnvironment = MockDevice::prepareExecutionEnvironment(defaultHwInfo.get(), 0u);
        executionEnvironment->setDebuggingMode(debuggingMode);
        executionEnvironment->incRefInternal();
        {
            RAIIGfxCoreHelperFactory<MockGfxCoreHelperHw<FamilyType>> gfxCoreHelperBackup{*executionEnvironment->rootDeviceEnvironments[0]};
            StreamCapture capture;
            capture.captureStderr();
            DebugManagerStateRestore restorer;
            debugManager.flags.ForcePreemptionMode.set(static_cast<int32_t>(preemptionMode));
            debugManager.flags.PrintDebugMessages.set(1);

            auto device = std::unique_ptr<MockDeviceWithCompilerInterface>(MockDevice::createWithExecutionEnvironment<MockDeviceWithCompilerInterface>(defaultHwInfo.get(), executionEnvironment, 0u));
            auto output = capture.getCapturedStderr();

            EXPECT_EQ(deviceCreated, device != nullptr);
            EXPECT_EQ(deviceCreated, output.find("Compiler interface is required, but not available.\n") == std::string::npos);
            EXPECT_NE(deviceCreated, executionEnvironment->isDependencyUnavailableError());
            EXPECT_EQ(nullptr, executionEnvironment->rootDeviceEnvironments[0]->debugger);
        }
        executionEnvironment->decRefInternal();
    }
}

HWTEST2_F(DeviceTests, GivenXeHpAndLaterThenDefaultPreemptionModeIsThreadGroup, IsXeCore) {
    EXPECT_EQ(PreemptionMode::ThreadGroup, defaultHwInfo->capabilityTable.defaultPreemptionMode);
}

HWCMDTEST_F(IGFX_XE_HP_CORE, DeviceTest, GivenXeHpAndLaterThenProfilingTimerResolutionIs83) {
    const auto &caps = pDevice->getDeviceInfo();
    EXPECT_EQ(83u, caps.outProfilingTimerResolution);
}

HWCMDTEST_F(IGFX_XE_HP_CORE, DeviceTests, GivenXeHpAndLaterThenKmdNotifyIsDisabled) {
    EXPECT_FALSE(defaultHwInfo->capabilityTable.kmdNotifyProperties.enableKmdNotify);
    EXPECT_EQ(0, defaultHwInfo->capabilityTable.kmdNotifyProperties.delayKmdNotifyMicroseconds);
    EXPECT_FALSE(defaultHwInfo->capabilityTable.kmdNotifyProperties.enableQuickKmdSleep);
    EXPECT_EQ(0, defaultHwInfo->capabilityTable.kmdNotifyProperties.delayQuickKmdSleepMicroseconds);
    EXPECT_FALSE(defaultHwInfo->capabilityTable.kmdNotifyProperties.enableQuickKmdSleepForSporadicWaits);
    EXPECT_EQ(0, defaultHwInfo->capabilityTable.kmdNotifyProperties.delayQuickKmdSleepForSporadicWaitsMicroseconds);
    EXPECT_FALSE(defaultHwInfo->capabilityTable.kmdNotifyProperties.enableQuickKmdSleepForDirectSubmission);
    EXPECT_EQ(0, defaultHwInfo->capabilityTable.kmdNotifyProperties.delayQuickKmdSleepForDirectSubmissionMicroseconds);
}

HWCMDTEST_F(IGFX_XE_HP_CORE, DeviceTests, GivenXeHpAndLaterThenCompressionFeatureFlagIsFalse) {
    EXPECT_FALSE(defaultHwInfo->capabilityTable.ftrRenderCompressedBuffers);
    EXPECT_FALSE(defaultHwInfo->capabilityTable.ftrRenderCompressedImages);
}

HWCMDTEST_F(IGFX_XE_HP_CORE, DeviceTest, givenHwInfoWhenRequestedComputeUnitsUsedForScratchThenReturnValidValue) {
    const auto &hwInfo = pDevice->getHardwareInfo();
    auto &gfxCoreHelper = pDevice->getRootDeviceEnvironment().getHelper<GfxCoreHelper>();
    auto &productHelper = pDevice->getProductHelper();

    const uint32_t multiplyFactor = productHelper.getThreadEuRatioForScratch(hwInfo) / 8u;
    const uint32_t numThreadsPerEu = hwInfo.gtSystemInfo.NumThreadsPerEu * multiplyFactor;

    uint32_t expectedValue = productHelper.computeMaxNeededSubSliceSpace(hwInfo) * hwInfo.gtSystemInfo.MaxEuPerSubSlice * numThreadsPerEu;

    EXPECT_EQ(expectedValue, gfxCoreHelper.getComputeUnitsUsedForScratch(pDevice->getRootDeviceEnvironment()));
    EXPECT_EQ(expectedValue, pDevice->getDeviceInfo().computeUnitsUsedForScratch);
}

HWCMDTEST_F(IGFX_XE_HP_CORE, DeviceTests, givenDebugFlagSetWhenAskingForComputeUnitsForScratchThenReturnNewValue) {
    DebugManagerStateRestore restore;
    uint32_t expectedValue = defaultHwInfo->gtSystemInfo.ThreadCount + 11;
    debugManager.flags.OverrideNumComputeUnitsForScratch.set(static_cast<int32_t>(expectedValue));

    auto device = std::unique_ptr<MockDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(defaultHwInfo.get()));
    auto &gfxCoreHelper = device->getRootDeviceEnvironment().getHelper<GfxCoreHelper>();

    EXPECT_EQ(expectedValue, gfxCoreHelper.getComputeUnitsUsedForScratch(device->getRootDeviceEnvironment()));
    EXPECT_EQ(expectedValue, device->getDeviceInfo().computeUnitsUsedForScratch);
}

HWTEST2_F(DeviceTests, givenHwInfoWhenSlmSizeIsRequiredThenReturnCorrectValue, IsXeHpgCore) {
    EXPECT_EQ(64u, defaultHwInfo->capabilityTable.maxProgrammableSlmSize);
}

TEST_F(DeviceTests, whenCheckingPreferredPlatformNameThenNullIsReturned) {
    EXPECT_EQ(nullptr, defaultHwInfo->capabilityTable.preferredPlatformName);
}

TEST(Device, givenDifferentEngineTypesWhenIsSecondaryContextEngineTypeCalledThenTrueReturnedForCcsOrBcs) {
    auto device = std::unique_ptr<Device>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(defaultHwInfo.get()));

    for (uint32_t i = 0; i < static_cast<uint32_t>(aub_stream::EngineType::NUM_ENGINES); i++) {
        auto type = static_cast<aub_stream::EngineType>(i);

        if (EngineHelpers::isBcs(type) || EngineHelpers::isCcs(type)) {
            EXPECT_TRUE(device->isSecondaryContextEngineType(type));
        } else {
            EXPECT_FALSE(device->isSecondaryContextEngineType(type));
        }
    }
}

TEST(Device, whenAllocateDebugSurfaceIsCalledThenEachSubDeviceContainsCorrectDebugSurface) {

    DebugManagerStateRestore dbgRestorer;
    debugManager.flags.CreateMultipleSubDevices.set(4);
    auto device = std::unique_ptr<MockDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(defaultHwInfo.get()));

    size_t size = 8u;
    device->allocateDebugSurface(size);
    auto *debugSurface = device->getDebugSurface();

    for (auto *subDevice : device->getSubDevices()) {
        EXPECT_EQ(debugSurface, subDevice->getDebugSurface());
    }
}

HWCMDTEST_F(IGFX_XE_HP_CORE, DeviceTests, givenCCSEngineAndContextGroupSizeEnabledWhenCreatingEngineThenItsContextHasContextGroupFlagSet) {
    DebugManagerStateRestore dbgRestorer;
    const uint32_t contextGroupSize = 8;
    debugManager.flags.ContextGroupSize.set(contextGroupSize);

    HardwareInfo hwInfo = *defaultHwInfo;
    hwInfo.caps.rcsExposureDisabled = true;
    hwInfo.featureTable.flags.ftrCCSNode = true;
    hwInfo.featureTable.ftrBcsInfo = 0;
    hwInfo.capabilityTable.defaultEngineType = aub_stream::ENGINE_CCS;
    hwInfo.gtSystemInfo.CCSInfo.NumberOfCCSEnabled = 1;

    MockExecutionEnvironment executionEnvironment(&hwInfo, false, 1);
    executionEnvironment.incRefInternal();

    UltDeviceFactory deviceFactory{1, 0, executionEnvironment};

    auto defaultEngine = deviceFactory.rootDevices[0]->getDefaultEngine();
    EXPECT_NE(nullptr, &defaultEngine);

    EXPECT_EQ(aub_stream::EngineType::ENGINE_CCS, defaultEngine.getEngineType());
    EXPECT_EQ(EngineUsage::regular, defaultEngine.getEngineUsage());

    EXPECT_TRUE(defaultEngine.osContext->isPartOfContextGroup());
}

HWTEST_F(DeviceTests, givenCCSEnginesAndContextGroupSizeEnabledWhenDeviceIsCreatedThenSecondaryEnginesAreCreated) {
    DebugManagerStateRestore dbgRestorer;
    debugManager.flags.ExperimentalUseSecondaryContextForInternalEngine.set(0);
    const uint32_t contextGroupSize = 8;
    debugManager.flags.ContextGroupSize.set(contextGroupSize);

    HardwareInfo hwInfo = *defaultHwInfo;
    hwInfo.featureTable.flags.ftrCCSNode = true;
    hwInfo.featureTable.ftrBcsInfo = 0;
    hwInfo.capabilityTable.defaultEngineType = aub_stream::ENGINE_CCS;

    uint32_t numOfCCS[] = {1, 2, 4};
    for (size_t i = 0; i < arrayCount(numOfCCS); i++) {

        hwInfo.gtSystemInfo.CCSInfo.NumberOfCCSEnabled = numOfCCS[i];

        auto device = std::unique_ptr<MockDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(&hwInfo));
        auto &engineGroups = device->getRegularEngineGroups();

        auto engineGroupType = EngineGroupType::compute;
        size_t computeEnginesCount = 0;
        for (const auto &engine : engineGroups) {
            if (engine.engineGroupType == engineGroupType) {
                computeEnginesCount = engine.engines.size();
            }
        }

        if (computeEnginesCount == 0) {
            GTEST_SKIP();
        }

        ASSERT_EQ(computeEnginesCount, device->secondaryEngines.size());
        ASSERT_EQ(contextGroupSize, device->secondaryEngines[aub_stream::EngineType::ENGINE_CCS].engines.size());

        auto defaultEngine = device->getDefaultEngine();
        EXPECT_EQ(defaultEngine.commandStreamReceiver, device->secondaryEngines[aub_stream::EngineType::ENGINE_CCS].engines[0].commandStreamReceiver);

        const uint32_t regularContextCount = std::min(contextGroupSize / 2, 4u);

        for (uint32_t ccsIndex = 0; ccsIndex < computeEnginesCount; ccsIndex++) {
            auto &secondaryEngines = device->secondaryEngines[EngineHelpers::mapCcsIndexToEngineType(ccsIndex)];

            EXPECT_TRUE(secondaryEngines.engines[0].osContext->isPartOfContextGroup());
            EXPECT_EQ(nullptr, secondaryEngines.engines[0].osContext->getPrimaryContext());

            for (size_t i = 1; i < device->secondaryEngines[aub_stream::EngineType::ENGINE_CCS].engines.size(); i++) {
                EXPECT_EQ(secondaryEngines.engines[0].osContext, secondaryEngines.engines[i].osContext->getPrimaryContext());
                EXPECT_TRUE(secondaryEngines.engines[i].osContext->isPartOfContextGroup());
            }

            EXPECT_EQ(0u, secondaryEngines.regularCounter.load());
            EXPECT_EQ(0u, secondaryEngines.highPriorityCounter.load());

            EXPECT_EQ(regularContextCount, secondaryEngines.regularEnginesTotal);
            EXPECT_EQ(contextGroupSize - regularContextCount, secondaryEngines.highPriorityEnginesTotal);

            for (size_t contextId = 0; contextId < regularContextCount + 1; contextId++) {
                auto engine = device->getSecondaryEngineCsr({EngineHelpers::mapCcsIndexToEngineType(ccsIndex), EngineUsage::regular}, std::nullopt);
                ASSERT_NE(nullptr, engine);

                EXPECT_EQ(contextId + 1, secondaryEngines.regularCounter.load());
                if (contextId == regularContextCount) {
                    auto lowestTaskCountInPool = engine->commandStreamReceiver->peekTaskCount();
                    for (auto poolIndex : secondaryEngines.npIndices) {
                        lowestTaskCountInPool = std::min(lowestTaskCountInPool, secondaryEngines.engines[poolIndex].commandStreamReceiver->peekTaskCount());
                    }
                    EXPECT_EQ(lowestTaskCountInPool, engine->commandStreamReceiver->peekTaskCount());
                    EXPECT_EQ(0u, engine->commandStreamReceiver->getOutstandingWorkCount());
                }
            }

            auto hpCount = contextGroupSize - regularContextCount;
            for (size_t contextId = 0; contextId < hpCount + 1; contextId++) {
                auto engine = device->getSecondaryEngineCsr({EngineHelpers::mapCcsIndexToEngineType(ccsIndex), EngineUsage::highPriority}, std::nullopt);
                ASSERT_NE(nullptr, engine);

                EXPECT_EQ(contextId + 1, secondaryEngines.highPriorityCounter.load());
                if (contextId == hpCount) {
                    EXPECT_EQ(&secondaryEngines.engines[regularContextCount], engine);
                }
            }
        }

        auto internalEngine = device->getInternalEngine();
        EXPECT_NE(internalEngine.commandStreamReceiver, device->getSecondaryEngineCsr({aub_stream::EngineType::ENGINE_CCS, EngineUsage::internal}, std::nullopt)->commandStreamReceiver);
    }
}

HWTEST_F(DeviceTests, givenExposeSingleDeviceAndContextGroupSizeEnabledWhenRootDeviceIsCreatedThenBcsEnginesAreCreatedInSubDevices) {
    if (defaultHwInfo->capabilityTable.defaultEngineType != aub_stream::EngineType::ENGINE_CCS) {
        GTEST_SKIP();
    }
    VariableBackup<bool> mockDeviceFlagBackup(&MockDevice::createSingleDevice, false);

    DebugManagerStateRestore dbgRestorer;
    const uint32_t contextGroupSize = 8;
    debugManager.flags.ContextGroupSize.set(contextGroupSize);
    debugManager.flags.CreateMultipleSubDevices.set(2);

    HardwareInfo hwInfo = *defaultHwInfo;
    hwInfo.featureTable.flags.ftrCCSNode = true;
    hwInfo.featureTable.ftrBcsInfo = 0b111;
    hwInfo.capabilityTable.defaultEngineType = aub_stream::ENGINE_CCS;
    hwInfo.gtSystemInfo.CCSInfo.NumberOfCCSEnabled = 1;
    hwInfo.capabilityTable.blitterOperationsSupported = true;

    auto executionEnvironment = MockDevice::prepareExecutionEnvironment(&hwInfo, 0);
    executionEnvironment->rootDeviceEnvironments[0]->setExposeSingleDeviceMode(true);

    auto device = std::unique_ptr<MockDevice>(MockDevice::createWithExecutionEnvironment<MockDevice>(&hwInfo, executionEnvironment, 0));

    {
        auto mockSubDevice = static_cast<MockSubDevice *>(device->subdevices[0]);

        ASSERT_EQ(0u, device->secondaryEngines[aub_stream::EngineType::ENGINE_BCS].engines.size());

        auto copyEngineCount = mockSubDevice->tryGetRegularEngineGroup(EngineGroupType::copy)->engines.size();
        ASSERT_NE(0u, copyEngineCount);

        auto &secondaryEngines = mockSubDevice->secondaryEngines[mockSubDevice->tryGetRegularEngineGroup(EngineGroupType::copy)->engines[0].getEngineType()];

        EXPECT_TRUE(secondaryEngines.engines[0].osContext->isPartOfContextGroup());
        EXPECT_EQ(nullptr, secondaryEngines.engines[0].osContext->getPrimaryContext());

        for (size_t i = 1; i < secondaryEngines.engines.size(); i++) {
            EXPECT_EQ(secondaryEngines.engines[0].osContext, secondaryEngines.engines[i].osContext->getPrimaryContext());
            EXPECT_TRUE(secondaryEngines.engines[i].osContext->isPartOfContextGroup());
            EXPECT_FALSE(secondaryEngines.engines[i].osContext->isRootDevice());
            EXPECT_EQ(1u, secondaryEngines.engines[i].osContext->getDeviceBitfield().count());
            EXPECT_TRUE(secondaryEngines.engines[i].osContext->getDeviceBitfield().test(0));
        }
    }

    {
        auto mockSubDevice2 = static_cast<MockSubDevice *>(device->subdevices[1]);

        ASSERT_EQ(0u, device->secondaryEngines[aub_stream::EngineType::ENGINE_BCS].engines.size());

        auto copyEngineCount = mockSubDevice2->tryGetRegularEngineGroup(EngineGroupType::copy)->engines.size();
        ASSERT_NE(0u, copyEngineCount);

        auto &secondaryEngines = mockSubDevice2->secondaryEngines[mockSubDevice2->tryGetRegularEngineGroup(EngineGroupType::copy)->engines[0].getEngineType()];

        EXPECT_TRUE(secondaryEngines.engines[0].osContext->isPartOfContextGroup());
        EXPECT_EQ(nullptr, secondaryEngines.engines[0].osContext->getPrimaryContext());

        for (size_t i = 1; i < secondaryEngines.engines.size(); i++) {
            EXPECT_EQ(secondaryEngines.engines[0].osContext, secondaryEngines.engines[i].osContext->getPrimaryContext());
            EXPECT_TRUE(secondaryEngines.engines[i].osContext->isPartOfContextGroup());
            EXPECT_FALSE(secondaryEngines.engines[i].osContext->isRootDevice());
            EXPECT_EQ(1u, secondaryEngines.engines[i].osContext->getDeviceBitfield().count());
            EXPECT_TRUE(secondaryEngines.engines[i].osContext->getDeviceBitfield().test(1));
        }
    }
}

HWTEST_F(DeviceTests, givenExposeSingleDeviceWhenGettingInternalEngineThenRootDeviceEngineIsReturned) {
    if (defaultHwInfo->capabilityTable.defaultEngineType != aub_stream::EngineType::ENGINE_CCS) {
        GTEST_SKIP();
    }
    VariableBackup<bool> mockDeviceFlagBackup(&MockDevice::createSingleDevice, false);

    DebugManagerStateRestore dbgRestorer;
    debugManager.flags.ExperimentalUseSecondaryContextForInternalEngine.set(0);
    debugManager.flags.CreateMultipleSubDevices.set(2);

    HardwareInfo hwInfo = *defaultHwInfo;
    hwInfo.featureTable.flags.ftrCCSNode = true;
    hwInfo.featureTable.ftrBcsInfo = 0b111;
    hwInfo.capabilityTable.defaultEngineType = aub_stream::ENGINE_CCS;
    hwInfo.gtSystemInfo.CCSInfo.NumberOfCCSEnabled = 1;
    hwInfo.capabilityTable.blitterOperationsSupported = true;

    auto executionEnvironment = MockDevice::prepareExecutionEnvironment(&hwInfo, 0);
    executionEnvironment->rootDeviceEnvironments[0]->setExposeSingleDeviceMode(true);

    auto device = std::unique_ptr<MockDevice>(MockDevice::createWithExecutionEnvironment<MockDevice>(&hwInfo, executionEnvironment, 0));

    auto internalEngine = device->getInternalEngine();
    EXPECT_EQ(EngineUsage::internal, internalEngine.getEngineUsage());
    EXPECT_EQ(2u, internalEngine.osContext->getDeviceBitfield().count());
}

struct InternalEngineFromSecondaryContextTests : public ::testing::Test {
    void SetUp() override {
        if (defaultHwInfo->capabilityTable.defaultEngineType != aub_stream::EngineType::ENGINE_CCS) {
            GTEST_SKIP();
        }
        debugManager.flags.ContextGroupSize.set(contextGroupSize);

        hwInfo = *defaultHwInfo;
        hwInfo.featureTable.flags.ftrCCSNode = true;
        hwInfo.capabilityTable.defaultEngineType = aub_stream::ENGINE_CCS;
        hwInfo.gtSystemInfo.CCSInfo.NumberOfCCSEnabled = 1;
        hwInfo.capabilityTable.blitterOperationsSupported = true;
    }

    std::unique_ptr<MockDevice> createDevice() {
        return std::unique_ptr<MockDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(&hwInfo));
    }

    aub_stream::EngineType getCopyEngineTypeWithSecondaryContexts(MockDevice &device) {
        auto copyEngineGroup = device.tryGetRegularEngineGroup(EngineGroupType::copy);
        if (copyEngineGroup == nullptr || copyEngineGroup->engines.empty()) {
            return aub_stream::EngineType::NUM_ENGINES;
        }
        auto copyEngineType = copyEngineGroup->engines[0].getEngineType();
        if (!device.secondaryEngines.contains(copyEngineType)) {
            return aub_stream::EngineType::NUM_ENGINES;
        }
        return copyEngineType;
    }

    static constexpr uint32_t contextGroupSize = 8;
    static constexpr uint32_t reservedInternalEngineIndex = 1;
    DebugManagerStateRestore dbgRestorer;
    HardwareInfo hwInfo{};
};

HWTEST_F(InternalEngineFromSecondaryContextTests, givenUseSecondaryContextForInternalEngineDisabledWhenGettingInternalEngineThenDedicatedInternalEngineIsReturned) {
    debugManager.flags.ExperimentalUseSecondaryContextForInternalEngine.set(0);
    auto device = createDevice();

    auto &secondaryEngines = device->secondaryEngines[aub_stream::EngineType::ENGINE_CCS];
    EXPECT_EQ(0u, secondaryEngines.internalEngineIndex);
    EXPECT_EQ(1u, secondaryEngines.assignedContextsCounter.load());

    auto &internalEngine = device->getInternalEngine();
    EXPECT_EQ(EngineUsage::internal, internalEngine.getEngineUsage());
    EXPECT_FALSE(internalEngine.osContext->isPartOfContextGroup());
}

HWTEST_F(InternalEngineFromSecondaryContextTests, givenUseSecondaryContextForInternalEngineDefaultWhenGettingInternalEngineThenReservedSecondaryContextIsReturned) {
    auto device = createDevice();

    auto &secondaryEngines = device->secondaryEngines[aub_stream::EngineType::ENGINE_CCS];
    ASSERT_EQ(reservedInternalEngineIndex, secondaryEngines.internalEngineIndex);

    auto &internalEngine = device->getInternalEngine();
    EXPECT_EQ(secondaryEngines.engines[reservedInternalEngineIndex].commandStreamReceiver, internalEngine.commandStreamReceiver);
    EXPECT_TRUE(internalEngine.osContext->isPartOfContextGroup());
}

HWTEST_F(InternalEngineFromSecondaryContextTests, givenUseSecondaryContextForInternalEngineEnabledWhenGettingInternalEngineThenReservedSecondaryContextIsReturned) {
    debugManager.flags.ExperimentalUseSecondaryContextForInternalEngine.set(1);
    auto device = createDevice();

    auto &secondaryEngines = device->secondaryEngines[aub_stream::EngineType::ENGINE_CCS];
    ASSERT_EQ(reservedInternalEngineIndex, secondaryEngines.internalEngineIndex);
    auto &reservedEngine = secondaryEngines.engines[reservedInternalEngineIndex];
    EXPECT_FALSE(reservedEngine.commandStreamReceiver->isInitialized());

    auto &internalEngine = device->getInternalEngine();
    EXPECT_EQ(reservedEngine.commandStreamReceiver, internalEngine.commandStreamReceiver);
    EXPECT_EQ(EngineUsage::regular, internalEngine.getEngineUsage());
    EXPECT_TRUE(internalEngine.osContext->isPartOfContextGroup());
    EXPECT_TRUE(internalEngine.commandStreamReceiver->isInitialized());
}

HWTEST_F(InternalEngineFromSecondaryContextTests, givenUseSecondaryContextForInternalEngineEnabledWhenAssigningSecondaryContextsToQueuesThenReservedContextIsNotAssigned) {
    debugManager.flags.ExperimentalUseSecondaryContextForInternalEngine.set(1);
    auto device = createDevice();

    auto &secondaryEngines = device->secondaryEngines[aub_stream::EngineType::ENGINE_CCS];
    ASSERT_EQ(reservedInternalEngineIndex, secondaryEngines.internalEngineIndex);
    auto reservedCsr = secondaryEngines.engines[reservedInternalEngineIndex].commandStreamReceiver;

    for (uint32_t i = 0; i < 2 * contextGroupSize; i++) {
        auto regularEngine = device->getSecondaryEngineCsr({aub_stream::EngineType::ENGINE_CCS, EngineUsage::regular}, std::nullopt);
        ASSERT_NE(nullptr, regularEngine);
        EXPECT_NE(reservedCsr, regularEngine->commandStreamReceiver);

        auto highPriorityEngine = device->getSecondaryEngineCsr({aub_stream::EngineType::ENGINE_CCS, EngineUsage::highPriority}, std::nullopt);
        if (highPriorityEngine) {
            EXPECT_NE(reservedCsr, highPriorityEngine->commandStreamReceiver);
        }
    }
}

HWTEST_F(InternalEngineFromSecondaryContextTests, givenUseSecondaryContextForInternalEngineEnabledAndSingleRegularContextInGroupWhenGettingInternalEngineThenPrimaryContextIsReturned) {
    debugManager.flags.ExperimentalUseSecondaryContextForInternalEngine.set(1);
    debugManager.flags.OverrideNumHighPriorityContexts.set(contextGroupSize - 1);
    auto device = createDevice();

    auto &secondaryEngines = device->secondaryEngines[aub_stream::EngineType::ENGINE_CCS];
    EXPECT_EQ(0u, secondaryEngines.internalEngineIndex);

    auto &internalEngine = device->getInternalEngine();
    EXPECT_EQ(secondaryEngines.engines[0].commandStreamReceiver, internalEngine.commandStreamReceiver);
    EXPECT_EQ(device->getDefaultEngine().commandStreamReceiver, internalEngine.commandStreamReceiver);
}

HWTEST_F(InternalEngineFromSecondaryContextTests, givenUseSecondaryContextForInternalEngineEnabledAndTwoRegularContextsInGroupWhenRegularContextWithDifferentPriorityIsRequestedThenPrimaryContextIsReturned) {
    debugManager.flags.ExperimentalUseSecondaryContextForInternalEngine.set(1);
    debugManager.flags.OverrideNumHighPriorityContexts.set(contextGroupSize - 2);
    auto device = createDevice();

    auto &secondaryEngines = device->secondaryEngines[aub_stream::EngineType::ENGINE_CCS];
    ASSERT_EQ(2u, secondaryEngines.regularEnginesTotal);
    ASSERT_EQ(reservedInternalEngineIndex, secondaryEngines.internalEngineIndex);

    auto primaryOsContext = secondaryEngines.engines[0].osContext;
    ASSERT_FALSE(primaryOsContext->isPriorityChangeSupported());
    primaryOsContext->overrideHwPriority(HwQueuePriority{1});

    auto regularEngine = device->getSecondaryEngineCsr({aub_stream::EngineType::ENGINE_CCS, EngineUsage::regular}, HwQueuePriority{2});
    ASSERT_NE(nullptr, regularEngine);
    EXPECT_EQ(secondaryEngines.engines[0].commandStreamReceiver, regularEngine->commandStreamReceiver);
}

HWTEST_F(InternalEngineFromSecondaryContextTests, givenUseSecondaryContextForInternalEngineEnabledWhenGettingInternalCopyEngineThenReservedSecondaryContextIsReturnedAndRegularDirectSubmissionIsNotStopped) {
    VariableBackup<UltHwConfig> backup(&ultHwConfig);
    ultHwConfig.csrBaseCallBlitterDirectSubmissionAvailable = false;
    debugManager.flags.ExperimentalUseSecondaryContextForInternalEngine.set(1);
    hwInfo.featureTable.ftrBcsInfo = 1;
    auto device = createDevice();

    auto copyEngineType = getCopyEngineTypeWithSecondaryContexts(*device);
    if (copyEngineType == aub_stream::EngineType::NUM_ENGINES) {
        GTEST_SKIP();
    }
    debugManager.flags.ForceBCSForInternalCopyEngine.set(static_cast<int32_t>(EngineHelpers::getBcsIndex(copyEngineType)));

    auto &secondaryEngines = device->secondaryEngines[copyEngineType];
    ASSERT_EQ(reservedInternalEngineIndex, secondaryEngines.internalEngineIndex);

    auto internalCopyEngine = device->getInternalCopyEngine();
    ASSERT_NE(nullptr, internalCopyEngine);
    EXPECT_EQ(secondaryEngines.engines[reservedInternalEngineIndex].commandStreamReceiver, internalCopyEngine->commandStreamReceiver);
    EXPECT_EQ(EngineUsage::regular, internalCopyEngine->getEngineUsage());

    auto regularUltCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(secondaryEngines.engines[0].commandStreamReceiver);
    regularUltCsr->callBaseStopDirectSubmission = false;
    regularUltCsr->blitterDirectSubmissionAvailable = true;
    device->stopDirectSubmissionForCopyEngine();
    EXPECT_FALSE(regularUltCsr->stopDirectSubmissionCalled);
}

HWTEST2_F(InternalEngineFromSecondaryContextTests, givenUseSecondaryContextForInternalEngineEnabledWhenGettingInternalLinkCopyEngineThenReservedSecondaryContextIsReturnedOnlyWhenInternalEngineIsPreferred, IsAtLeastXeCore) {
    debugManager.flags.ExperimentalUseSecondaryContextForInternalEngine.set(1);
    auto device = createDevice();

    auto copyEngineType = getCopyEngineTypeWithSecondaryContexts(*device);
    if (copyEngineType == aub_stream::EngineType::NUM_ENGINES) {
        GTEST_SKIP();
    }
    debugManager.flags.ForceBcsEngineIndex.set(static_cast<int32_t>(EngineHelpers::getBcsIndex(copyEngineType)));
    auto &secondaryEngines = device->secondaryEngines[copyEngineType];

    debugManager.flags.PreferInternalBcsEngine.set(1);
    auto internalLinkCopyEngine = device->getInternalLinkCopyEngine();
    ASSERT_NE(nullptr, internalLinkCopyEngine);
    EXPECT_EQ(secondaryEngines.engines[reservedInternalEngineIndex].commandStreamReceiver, internalLinkCopyEngine->commandStreamReceiver);

    debugManager.flags.PreferInternalBcsEngine.set(0);
    internalLinkCopyEngine = device->getInternalLinkCopyEngine();
    ASSERT_NE(nullptr, internalLinkCopyEngine);
    EXPECT_EQ(secondaryEngines.engines[0].commandStreamReceiver, internalLinkCopyEngine->commandStreamReceiver);
}

HWTEST2_F(InternalEngineFromSecondaryContextTests, givenUseSecondaryContextForInternalEngineEnabledWhenGettingGpgpuEngineInstancesThenNoInternalEnginesAreListedForContextGroupEngines, IsAtLeastXe3pCore) {
    debugManager.flags.ExperimentalUseSecondaryContextForInternalEngine.set(1);
    auto device = createDevice();
    ASSERT_TRUE(device->getGfxCoreHelper().areSecondaryContextsSupported());

    auto gpgpuEngines = device->getGfxCoreHelper().getGpgpuEngineInstances(device->getRootDeviceEnvironment());
    for (auto &engineTypeUsage : gpgpuEngines) {
        if (EngineHelpers::isCcs(engineTypeUsage.first) || EngineHelpers::isBcs(engineTypeUsage.first)) {
            EXPECT_NE(EngineUsage::internal, engineTypeUsage.second);
        }
    }

    EXPECT_EQ(nullptr, device->tryGetEngine(aub_stream::EngineType::ENGINE_CCS, EngineUsage::internal));
    auto &internalEngine = device->getInternalEngine();
    EXPECT_EQ(device->secondaryEngines[aub_stream::EngineType::ENGINE_CCS].engines[reservedInternalEngineIndex].commandStreamReceiver, internalEngine.commandStreamReceiver);
}

HWTEST2_F(InternalEngineFromSecondaryContextTests, givenUseSecondaryContextForInternalEngineEnabledAndEngineTypeExcludedFromContextGroupsWhenGettingGpgpuEngineInstancesThenInternalEngineIsListedForThatType, IsAtLeastXe3pCore) {
    debugManager.flags.ExperimentalUseSecondaryContextForInternalEngine.set(1);
    debugManager.flags.SecondaryContextEngineTypeMask.set(~(1 << static_cast<int32_t>(aub_stream::EngineType::ENGINE_CCS)));
    auto device = createDevice();

    EXPECT_FALSE(device->secondaryEngines.contains(aub_stream::EngineType::ENGINE_CCS));
    auto dedicatedInternalEngine = device->tryGetEngine(aub_stream::EngineType::ENGINE_CCS, EngineUsage::internal);
    ASSERT_NE(nullptr, dedicatedInternalEngine);
    EXPECT_EQ(dedicatedInternalEngine, &device->getInternalEngine());
}

HWTEST2_F(InternalEngineFromSecondaryContextTests, givenUseSecondaryContextForInternalEngineEnabledAndNoContextGroupForEngineTypeWhenGettingInternalEnginesThenRegularEngineIsReturned, IsAtLeastXe3pCore) {
    debugManager.flags.ExperimentalUseSecondaryContextForInternalEngine.set(1);
    debugManager.flags.PreferInternalBcsEngine.set(1);
    auto device = createDevice();

    device->secondaryEngines.erase(aub_stream::EngineType::ENGINE_CCS);
    EXPECT_EQ(device->tryGetEngine(aub_stream::EngineType::ENGINE_CCS, EngineUsage::regular), &device->getInternalEngine());

    auto copyEngineType = getCopyEngineTypeWithSecondaryContexts(*device);
    if (copyEngineType == aub_stream::EngineType::NUM_ENGINES) {
        return;
    }
    debugManager.flags.ForceBcsEngineIndex.set(static_cast<int32_t>(EngineHelpers::getBcsIndex(copyEngineType)));
    device->secondaryEngines.erase(copyEngineType);
    ASSERT_EQ(nullptr, device->tryGetEngine(copyEngineType, EngineUsage::internal));
    EXPECT_EQ(device->tryGetEngine(copyEngineType, EngineUsage::regular), device->getInternalLinkCopyEngine());
}

struct FailingSecondaryEngineInitializationMockDevice : public MockDevice {
    using MockDevice::MockDevice;

    bool initializeSecondaryEngine(const EngineControl &) override {
        initializeSecondaryEngineCalled++;
        return false;
    }

    uint32_t initializeSecondaryEngineCalled = 0;
};

HWTEST_F(InternalEngineFromSecondaryContextTests, givenUseSecondaryContextForInternalEngineEnabledAndReservedContextInitializationFailureWhenGettingInternalEngineThenPrimaryContextOfGroupIsReturned) {
    debugManager.flags.ExperimentalUseSecondaryContextForInternalEngine.set(1);

    auto device = std::unique_ptr<FailingSecondaryEngineInitializationMockDevice>(MockDevice::createWithNewExecutionEnvironment<FailingSecondaryEngineInitializationMockDevice>(&hwInfo));
    ASSERT_NE(nullptr, device);
    auto &secondaryEngines = device->secondaryEngines[aub_stream::EngineType::ENGINE_CCS];
    ASSERT_EQ(reservedInternalEngineIndex, secondaryEngines.internalEngineIndex);

    auto &internalEngine = device->getInternalEngine();
    EXPECT_EQ(1u, device->initializeSecondaryEngineCalled);
    EXPECT_EQ(secondaryEngines.engines[0].commandStreamReceiver, internalEngine.commandStreamReceiver);
}

HWTEST_F(InternalEngineFromSecondaryContextTests, givenUseSecondaryContextForInternalEngineDisabledAndSecondaryContextInitializationFailureWhenDeviceIsCreatedThenDeviceIsCreated) {
    debugManager.flags.ExperimentalUseSecondaryContextForInternalEngine.set(0);
    auto device = std::unique_ptr<FailingSecondaryEngineInitializationMockDevice>(MockDevice::createWithNewExecutionEnvironment<FailingSecondaryEngineInitializationMockDevice>(&hwInfo));
    ASSERT_NE(nullptr, device);
    EXPECT_EQ(0u, device->initializeSecondaryEngineCalled);
    EXPECT_NE(nullptr, device->tryGetEngine(aub_stream::EngineType::ENGINE_CCS, EngineUsage::internal));
}

HWTEST_F(InternalEngineFromSecondaryContextTests, givenUseSecondaryContextForInternalEngineEnabledAndExposeSingleDeviceModeWhenDeviceIsCreatedThenReservedSecondaryContextIsNotInitialized) {
    VariableBackup<bool> mockDeviceFlagBackup(&MockDevice::createSingleDevice, false);
    debugManager.flags.ExperimentalUseSecondaryContextForInternalEngine.set(1);
    debugManager.flags.CreateMultipleSubDevices.set(2);

    auto executionEnvironment = MockDevice::prepareExecutionEnvironment(&hwInfo, 0);
    executionEnvironment->rootDeviceEnvironments[0]->setExposeSingleDeviceMode(true);
    auto device = std::unique_ptr<FailingSecondaryEngineInitializationMockDevice>(MockDevice::createWithExecutionEnvironment<FailingSecondaryEngineInitializationMockDevice>(&hwInfo, executionEnvironment, 0));
    ASSERT_NE(nullptr, device);
    EXPECT_EQ(0u, device->initializeSecondaryEngineCalled);

    auto &secondaryEngines = device->secondaryEngines[aub_stream::EngineType::ENGINE_CCS];
    ASSERT_EQ(reservedInternalEngineIndex, secondaryEngines.internalEngineIndex);
    EXPECT_FALSE(secondaryEngines.engines[reservedInternalEngineIndex].osContext->isInitialized());
    EXPECT_TRUE(secondaryEngines.engines[0].osContext->isInitialized());
}

HWTEST_F(InternalEngineFromSecondaryContextTests, givenUseSecondaryContextForInternalEngineEnabledAndContextGroupDisabledWhenDeviceIsCreatedThenDedicatedInternalEngineIsCreatedAndReturned) {
    debugManager.flags.ExperimentalUseSecondaryContextForInternalEngine.set(1);
    debugManager.flags.ContextGroupSize.set(0);
    auto device = createDevice();

    EXPECT_TRUE(device->secondaryEngines.empty());
    auto &internalEngine = device->getInternalEngine();
    EXPECT_EQ(EngineUsage::internal, internalEngine.getEngineUsage());
    EXPECT_EQ(device->tryGetEngine(aub_stream::EngineType::ENGINE_CCS, EngineUsage::internal), &internalEngine);
}

HWTEST_F(InternalEngineFromSecondaryContextTests, givenUseSecondaryContextForInternalEngineDisabledWhenDeviceIsCreatedThenDedicatedInternalEngineIsCreatedForContextGroupEngine) {
    debugManager.flags.ExperimentalUseSecondaryContextForInternalEngine.set(0);
    auto device = createDevice();

    ASSERT_TRUE(device->secondaryEngines.contains(aub_stream::EngineType::ENGINE_CCS));
    EXPECT_NE(nullptr, device->tryGetEngine(aub_stream::EngineType::ENGINE_CCS, EngineUsage::internal));
}

struct InternalEngineFromSecondaryContextMultiProcessTests : public InternalEngineFromSecondaryContextTests {
    void createExecutionEnvironmentWithOsInterface() {
        executionEnvironment = new MockExecutionEnvironment(&hwInfo, false, 1);
        executionEnvironment->incRefInternal();
        osInterface = new MockOsInterface();
        osInterface->setDriverModel(std::make_unique<MockDriverModel>());
        executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(osInterface);
    }

    std::unique_ptr<MockDevice> createDeviceWithOsInterface() {
        return std::unique_ptr<MockDevice>(MockDevice::createWithExecutionEnvironment<MockDevice>(&hwInfo, executionEnvironment, 0));
    }

    std::unique_ptr<MockDevice> createDeviceForProcessCount(uint32_t processCount) {
        debugManager.flags.ContextGroupSize.set(fullContextGroupSize);
        createExecutionEnvironmentWithOsInterface();
        osInterface->numberOfProcesses = processCount;
        return createDeviceWithOsInterface();
    }

    void TearDown() override {
        if (executionEnvironment) {
            executionEnvironment->decRefInternal();
        }
        InternalEngineFromSecondaryContextTests::TearDown();
    }

    static constexpr uint32_t fullContextGroupSize = 64;
    MockExecutionEnvironment *executionEnvironment = nullptr;
    MockOsInterface *osInterface = nullptr;
};

HWTEST_F(InternalEngineFromSecondaryContextMultiProcessTests, givenUseSecondaryContextForInternalEngineEnabledAndMaxProcessCountWhenDeviceIsCreatedThenSecondaryContextIsReservedForInternalEngine) {
    debugManager.flags.ExperimentalUseSecondaryContextForInternalEngine.set(1);
    auto device = createDeviceForProcessCount(EngineHelpers::maxProcessCountForInternalEngineFromContextGroup);
    ASSERT_NE(nullptr, device);

    auto &secondaryEngines = device->secondaryEngines[aub_stream::EngineType::ENGINE_CCS];
    ASSERT_EQ(fullContextGroupSize / EngineHelpers::maxProcessCountForInternalEngineFromContextGroup, secondaryEngines.engines.size());
    ASSERT_EQ(reservedInternalEngineIndex, secondaryEngines.internalEngineIndex);
    EXPECT_EQ(secondaryEngines.engines[reservedInternalEngineIndex].commandStreamReceiver, device->getInternalEngine().commandStreamReceiver);

    auto reservedCsr = secondaryEngines.engines[reservedInternalEngineIndex].commandStreamReceiver;
    for (uint32_t i = 0; i < 4; i++) {
        auto regularEngine = device->getSecondaryEngineCsr({aub_stream::EngineType::ENGINE_CCS, EngineUsage::regular}, std::nullopt);
        ASSERT_NE(nullptr, regularEngine);
        EXPECT_NE(reservedCsr, regularEngine->commandStreamReceiver);
        auto highPriorityEngine = device->getSecondaryEngineCsr({aub_stream::EngineType::ENGINE_CCS, EngineUsage::highPriority}, std::nullopt);
        ASSERT_NE(nullptr, highPriorityEngine);
        EXPECT_NE(reservedCsr, highPriorityEngine->commandStreamReceiver);
    }
}

HWTEST_F(InternalEngineFromSecondaryContextMultiProcessTests, givenUseSecondaryContextForInternalEngineEnabledAndProcessCountAboveMaxWhenDeviceIsCreatedThenDedicatedInternalEngineIsUsed) {
    debugManager.flags.ExperimentalUseSecondaryContextForInternalEngine.set(1);
    auto device = createDeviceForProcessCount(EngineHelpers::maxProcessCountForInternalEngineFromContextGroup + 1);
    ASSERT_NE(nullptr, device);

    EXPECT_FALSE(EngineHelpers::isInternalEngineFromContextGroupEnabled(device->getRootDeviceEnvironment()));
    EXPECT_EQ(0u, device->secondaryEngines[aub_stream::EngineType::ENGINE_CCS].internalEngineIndex);
    auto dedicatedInternalEngine = device->tryGetEngine(aub_stream::EngineType::ENGINE_CCS, EngineUsage::internal);
    ASSERT_NE(nullptr, dedicatedInternalEngine);
    EXPECT_EQ(dedicatedInternalEngine, &device->getInternalEngine());
}

HWTEST_F(InternalEngineFromSecondaryContextTests, givenUseSecondaryContextForInternalEngineEnabledAndExposeSingleDeviceModeWhenInternalEngineIsUsedThenReservedSecondaryContextIsInitializedAndUsed) {
    VariableBackup<bool> mockDeviceFlagBackup(&MockDevice::createSingleDevice, false);
    debugManager.flags.ExperimentalUseSecondaryContextForInternalEngine.set(1);
    debugManager.flags.CreateMultipleSubDevices.set(2);
    hwInfo.featureTable.ftrBcsInfo = 0b111;

    auto executionEnvironment = MockDevice::prepareExecutionEnvironment(&hwInfo, 0);
    executionEnvironment->rootDeviceEnvironments[0]->setExposeSingleDeviceMode(true);
    auto device = std::unique_ptr<MockDevice>(MockDevice::createWithExecutionEnvironment<MockDevice>(&hwInfo, executionEnvironment, 0));
    ASSERT_NE(nullptr, device);

    EXPECT_TRUE(EngineHelpers::isInternalEngineFromContextGroupEnabled(device->getRootDeviceEnvironment()));
    auto &rootSecondaryEngines = device->secondaryEngines[aub_stream::EngineType::ENGINE_CCS];
    ASSERT_EQ(reservedInternalEngineIndex, rootSecondaryEngines.internalEngineIndex);
    auto &reservedRootEngine = rootSecondaryEngines.engines[reservedInternalEngineIndex];
    EXPECT_TRUE(reservedRootEngine.osContext->isReservedForInternalEngine());
    EXPECT_FALSE(reservedRootEngine.osContext->isInitialized());

    auto memoryManager = device->getMemoryManager();
    for (auto subDevice : device->getSubDevices()) {
        auto subDeviceBitfield = subDevice->getDeviceBitfield();
        auto defaultEngineContext = memoryManager->getDefaultEngineContext(device->getRootDeviceIndex(), subDeviceBitfield);
        EXPECT_EQ(subDeviceBitfield, defaultEngineContext->getDeviceBitfield());
        EXPECT_FALSE(defaultEngineContext->isReservedForInternalEngine());
        EXPECT_TRUE(defaultEngineContext->isInitialized());
    }

    auto &internalEngine = device->getInternalEngine();
    EXPECT_EQ(reservedRootEngine.commandStreamReceiver, internalEngine.commandStreamReceiver);
    EXPECT_TRUE(reservedRootEngine.osContext->isInitialized());
    EXPECT_EQ(2u, internalEngine.osContext->getDeviceBitfield().count());
}

HWTEST_F(InternalEngineFromSecondaryContextTests, givenUseSecondaryContextForInternalEngineEnabledAndExposeSingleDeviceModeAndLevelZeroWhenReservedSecondaryContextIsInitializedOnFirstUseThenPrimaryContextIsAlreadyInitialized) {
    VariableBackup<ApiSpecificConfig::ApiType> apiTypeBackup(&NEO::apiTypeForUlts, ApiSpecificConfig::L0);
    VariableBackup<bool> mockDeviceFlagBackup(&MockDevice::createSingleDevice, false);
    debugManager.flags.ExperimentalUseSecondaryContextForInternalEngine.set(1);
    debugManager.flags.CreateMultipleSubDevices.set(2);
    hwInfo.featureTable.ftrBcsInfo = 0b111;

    auto executionEnvironment = MockDevice::prepareExecutionEnvironment(&hwInfo, 0);
    executionEnvironment->rootDeviceEnvironments[0]->setExposeSingleDeviceMode(true);
    auto device = std::unique_ptr<MockDevice>(MockDevice::createWithExecutionEnvironment<MockDevice>(&hwInfo, executionEnvironment, 0));
    ASSERT_NE(nullptr, device);

    uint32_t initializedReservedContexts = 0;
    for (auto subDevice : device->getSubDevices()) {
        auto mockSubDevice = static_cast<MockSubDevice *>(subDevice);
        for (auto &[engineType, secondaryEnginesForType] : mockSubDevice->secondaryEngines) {
            mockSubDevice->tryGetInternalSecondaryEngine(engineType);
        }
        for (auto &[engineType, secondaryEnginesForType] : mockSubDevice->secondaryEngines) {
            if (secondaryEnginesForType.internalEngineIndex == 0 ||
                !secondaryEnginesForType.engines[secondaryEnginesForType.internalEngineIndex].osContext->isInitialized()) {
                continue;
            }
            initializedReservedContexts++;
            EXPECT_TRUE(secondaryEnginesForType.engines[0].osContext->isInitialized());
        }
    }
    if (initializedReservedContexts == 0) {
        GTEST_SKIP();
    }
}

HWTEST_F(InternalEngineFromSecondaryContextTests, givenUseSecondaryContextForInternalEngineEnabledWhenDeviceIsCreatedThenReservedSecondaryContextIsMarkedAndNotInitialized) {
    debugManager.flags.ExperimentalUseSecondaryContextForInternalEngine.set(1);
    auto device = createDevice();

    auto &secondaryEngines = device->secondaryEngines[aub_stream::EngineType::ENGINE_CCS];
    ASSERT_EQ(reservedInternalEngineIndex, secondaryEngines.internalEngineIndex);
    for (uint32_t i = 0; i < secondaryEngines.engines.size(); i++) {
        EXPECT_EQ(i == reservedInternalEngineIndex, secondaryEngines.engines[i].osContext->isReservedForInternalEngine());
    }
    EXPECT_FALSE(secondaryEngines.engines[reservedInternalEngineIndex].osContext->isInitialized());
}

using LowPriorityContextGroupTests = InternalEngineFromSecondaryContextMultiProcessTests;

HWTEST_F(LowPriorityContextGroupTests, givenContextGroupSupportedWhenDeviceIsCreatedThenLowPriorityEngineIsPrimaryOfSeparateLowPriorityContextGroup) {
    debugManager.flags.ExperimentalUseSecondaryContextForInternalEngine.set(1);
    auto device = createDevice();

    auto lowPriorityEngine = device->tryGetEngine(aub_stream::EngineType::ENGINE_CCS, EngineUsage::lowPriority);
    if (lowPriorityEngine == nullptr || !device->getProductHelper().isLowPriorityContextGroupSupported()) {
        GTEST_SKIP();
    }
    EXPECT_TRUE(lowPriorityEngine->osContext->isPartOfContextGroup());
    EXPECT_TRUE(lowPriorityEngine->osContext->getIsPrimaryEngine());
    EXPECT_EQ(nullptr, lowPriorityEngine->osContext->getPrimaryContext());

    auto lowPrioritySecondaryEnginesIt = device->lowPrioritySecondaryEngines.find(aub_stream::EngineType::ENGINE_CCS);
    ASSERT_NE(device->lowPrioritySecondaryEngines.end(), lowPrioritySecondaryEnginesIt);
    auto &lowPrioritySecondaryEngines = lowPrioritySecondaryEnginesIt->second;
    ASSERT_EQ(contextGroupSize, lowPrioritySecondaryEngines.engines.size());
    EXPECT_EQ(contextGroupSize, lowPrioritySecondaryEngines.regularEnginesTotal);
    EXPECT_EQ(0u, lowPrioritySecondaryEngines.highPriorityEnginesTotal);
    EXPECT_EQ(0u, lowPrioritySecondaryEngines.internalEngineIndex);
    EXPECT_EQ(lowPriorityEngine->commandStreamReceiver, lowPrioritySecondaryEngines.engines[0].commandStreamReceiver);

    for (uint32_t i = 1; i < lowPrioritySecondaryEngines.engines.size(); i++) {
        auto &secondaryOsContext = *lowPrioritySecondaryEngines.engines[i].osContext;
        EXPECT_TRUE(secondaryOsContext.isLowPriority());
        EXPECT_TRUE(secondaryOsContext.isPartOfContextGroup());
        EXPECT_FALSE(secondaryOsContext.isReservedForInternalEngine());
        EXPECT_EQ(lowPriorityEngine->osContext, secondaryOsContext.getPrimaryContext());
    }

    auto &regularSecondaryEngines = device->secondaryEngines[aub_stream::EngineType::ENGINE_CCS];
    for (auto &regularEngine : regularSecondaryEngines.engines) {
        EXPECT_FALSE(regularEngine.osContext->isLowPriority());
    }
}

HWTEST_F(LowPriorityContextGroupTests, givenLowPriorityContextGroupWhenGettingLowPrioritySecondaryEnginesThenEnginesFromLowPriorityGroupAreReturned) {
    auto device = createDevice();

    auto lowPriorityEngine = device->tryGetEngine(aub_stream::EngineType::ENGINE_CCS, EngineUsage::lowPriority);
    if (lowPriorityEngine == nullptr || !device->getProductHelper().isLowPriorityContextGroupSupported()) {
        GTEST_SKIP();
    }
    auto &lowPrioritySecondaryEngines = device->lowPrioritySecondaryEngines[aub_stream::EngineType::ENGINE_CCS];

    std::set<CommandStreamReceiver *> assignedCsrs;
    for (uint32_t i = 0; i < contextGroupSize; i++) {
        auto engine = device->getSecondaryEngineCsr({aub_stream::EngineType::ENGINE_CCS, EngineUsage::lowPriority}, std::nullopt);
        ASSERT_NE(nullptr, engine);
        EXPECT_EQ(&lowPrioritySecondaryEngines.engines[i], engine);
        EXPECT_TRUE(engine->osContext->isLowPriority());
        assignedCsrs.insert(engine->commandStreamReceiver);
    }
    EXPECT_EQ(contextGroupSize, assignedCsrs.size());

    auto sharedEngine = device->getSecondaryEngineCsr({aub_stream::EngineType::ENGINE_CCS, EngineUsage::lowPriority}, std::nullopt);
    ASSERT_NE(nullptr, sharedEngine);
    EXPECT_TRUE(sharedEngine->osContext->isLowPriority());
    EXPECT_NE(assignedCsrs.end(), assignedCsrs.find(sharedEngine->commandStreamReceiver));
}

HWTEST_F(LowPriorityContextGroupTests, givenNoLowPriorityContextGroupForEngineTypeWhenGettingLowPrioritySecondaryEngineThenNullptrIsReturned) {
    auto device = createDevice();

    EXPECT_FALSE(device->lowPrioritySecondaryEngines.contains(aub_stream::EngineType::ENGINE_CCS3));
    EXPECT_EQ(nullptr, device->getSecondaryEngineCsr({aub_stream::EngineType::ENGINE_CCS3, EngineUsage::lowPriority}, std::nullopt));
}

HWTEST_F(LowPriorityContextGroupTests, givenContextGroupNotSupportedWhenDeviceIsCreatedThenLowPriorityEngineIsNotPartOfContextGroup) {
    debugManager.flags.ContextGroupSize.set(0);
    auto device = createDevice();

    auto lowPriorityEngine = device->tryGetEngine(aub_stream::EngineType::ENGINE_CCS, EngineUsage::lowPriority);
    if (lowPriorityEngine == nullptr) {
        GTEST_SKIP();
    }
    EXPECT_FALSE(lowPriorityEngine->osContext->isPartOfContextGroup());
    EXPECT_FALSE(lowPriorityEngine->osContext->getIsPrimaryEngine());
    EXPECT_TRUE(device->lowPrioritySecondaryEngines.empty());
}

HWTEST_F(LowPriorityContextGroupTests, givenComputeEngineExcludedFromSecondaryContextsWhenDeviceIsCreatedThenLowPriorityComputeEngineIsNotPartOfContextGroup) {
    debugManager.flags.SecondaryContextEngineTypeMask.set(~(1 << static_cast<int32_t>(aub_stream::EngineType::ENGINE_CCS)));
    auto device = createDevice();

    auto lowPriorityEngine = device->tryGetEngine(aub_stream::EngineType::ENGINE_CCS, EngineUsage::lowPriority);
    if (lowPriorityEngine == nullptr) {
        GTEST_SKIP();
    }
    EXPECT_FALSE(lowPriorityEngine->osContext->isPartOfContextGroup());
    EXPECT_FALSE(device->lowPrioritySecondaryEngines.contains(aub_stream::EngineType::ENGINE_CCS));
}

HWTEST_F(LowPriorityContextGroupTests, givenMultipleProcessesWhenDeviceIsCreatedThenLowPriorityContextGroupSizeIsReduced) {
    constexpr uint32_t processCount = 4;
    auto device = createDeviceForProcessCount(processCount);
    ASSERT_NE(nullptr, device);

    auto lowPriorityEngine = device->tryGetEngine(aub_stream::EngineType::ENGINE_CCS, EngineUsage::lowPriority);
    if (lowPriorityEngine == nullptr || !device->getProductHelper().isLowPriorityContextGroupSupported()) {
        GTEST_SKIP();
    }
    auto &lowPrioritySecondaryEngines = device->lowPrioritySecondaryEngines[aub_stream::EngineType::ENGINE_CCS];
    EXPECT_EQ(fullContextGroupSize / processCount, lowPrioritySecondaryEngines.engines.size());
    EXPECT_EQ(fullContextGroupSize / processCount, lowPrioritySecondaryEngines.regularEnginesTotal);
}

HWTEST_F(LowPriorityContextGroupTests, givenMultipleSubDevicesWhenRootDeviceIsCreatedThenRootLowPriorityEngineIsPrimaryOfLowPriorityContextGroup) {
    VariableBackup<bool> mockDeviceFlagBackup(&MockDevice::createSingleDevice, false);
    debugManager.flags.CreateMultipleSubDevices.set(2);

    auto device = std::unique_ptr<MockDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(&hwInfo, 0));
    ASSERT_NE(nullptr, device);
    if (!device->getProductHelper().isLowPriorityContextGroupSupported()) {
        GTEST_SKIP();
    }

    auto lowPriorityEngine = device->tryGetEngine(aub_stream::EngineType::ENGINE_CCS, EngineUsage::lowPriority);
    ASSERT_NE(nullptr, lowPriorityEngine);
    EXPECT_TRUE(lowPriorityEngine->osContext->isRootDevice());
    EXPECT_TRUE(lowPriorityEngine->osContext->isPartOfContextGroup());

    auto lowPrioritySecondaryEnginesIt = device->lowPrioritySecondaryEngines.find(aub_stream::EngineType::ENGINE_CCS);
    ASSERT_NE(device->lowPrioritySecondaryEngines.end(), lowPrioritySecondaryEnginesIt);
    auto &lowPrioritySecondaryEngines = lowPrioritySecondaryEnginesIt->second;
    ASSERT_EQ(contextGroupSize, lowPrioritySecondaryEngines.engines.size());
    EXPECT_EQ(lowPriorityEngine->commandStreamReceiver, lowPrioritySecondaryEngines.engines[0].commandStreamReceiver);
    for (uint32_t i = 1; i < lowPrioritySecondaryEngines.engines.size(); i++) {
        EXPECT_TRUE(lowPrioritySecondaryEngines.engines[i].osContext->isLowPriority());
        EXPECT_TRUE(lowPrioritySecondaryEngines.engines[i].osContext->isRootDevice());
    }
}

HWTEST_F(LowPriorityContextGroupTests, givenMultipleSubDevicesAndContextGroupNotSupportedWhenRootDeviceIsCreatedThenRootLowPriorityEngineIsNotCreated) {
    VariableBackup<bool> mockDeviceFlagBackup(&MockDevice::createSingleDevice, false);
    debugManager.flags.CreateMultipleSubDevices.set(2);
    debugManager.flags.ContextGroupSize.set(0);

    auto device = std::unique_ptr<MockDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(&hwInfo, 0));
    ASSERT_NE(nullptr, device);

    EXPECT_EQ(nullptr, device->tryGetEngine(aub_stream::EngineType::ENGINE_CCS, EngineUsage::lowPriority));
    EXPECT_TRUE(device->lowPrioritySecondaryEngines.empty());
}

HWTEST_F(LowPriorityContextGroupTests, givenMultipleSubDevicesAndImplicitScalingEnabledWhenRootDeviceIsCreatedThenRootLowPriorityEngineIsNotCreated) {
    VariableBackup<bool> mockDeviceFlagBackup(&MockDevice::createSingleDevice, false);
    debugManager.flags.CreateMultipleSubDevices.set(2);
    debugManager.flags.EnableImplicitScaling.set(1);

    auto device = std::unique_ptr<MockDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(&hwInfo, 0));
    ASSERT_NE(nullptr, device);

    EXPECT_EQ(nullptr, device->tryGetEngine(aub_stream::EngineType::ENGINE_CCS, EngineUsage::lowPriority));
    EXPECT_TRUE(device->lowPrioritySecondaryEngines.empty());
}

HWTEST_F(LowPriorityContextGroupTests, givenOsInterfaceNotSupportingLowPriorityContextGroupWhenDeviceIsCreatedThenLowPriorityEngineIsNotPartOfContextGroup) {
    createExecutionEnvironmentWithOsInterface();
    osInterface->lowPriorityContextGroupSupported = false;
    auto device = createDeviceWithOsInterface();
    ASSERT_NE(nullptr, device);

    auto lowPriorityEngine = device->tryGetEngine(aub_stream::EngineType::ENGINE_CCS, EngineUsage::lowPriority);
    if (lowPriorityEngine == nullptr) {
        GTEST_SKIP();
    }
    EXPECT_FALSE(lowPriorityEngine->osContext->isPartOfContextGroup());
    EXPECT_FALSE(lowPriorityEngine->osContext->getIsPrimaryEngine());
    EXPECT_TRUE(device->lowPrioritySecondaryEngines.empty());
    EXPECT_FALSE(device->secondaryEngines.empty());
}

HWTEST2_PRODUCT_F(LowPriorityContextGroupTests, givenProductHelperNotSupportingLowPriorityContextGroupWhenDeviceIsCreatedThenLowPriorityEngineIsNotPartOfContextGroup, MatchAny) {
    struct ProductHelperWithoutLowPriorityContextGroup : ProductHelperHw<productFamily> {
        bool isLowPriorityContextGroupSupported() const override {
            return false;
        }
    };

    executionEnvironment = new MockExecutionEnvironment(&hwInfo, false, 1);
    executionEnvironment->incRefInternal();
    RAIIProductHelperFactory<ProductHelperWithoutLowPriorityContextGroup> raiiProductHelper(*executionEnvironment->rootDeviceEnvironments[0]);
    auto device = std::unique_ptr<MockDevice>(MockDevice::createWithExecutionEnvironment<MockDevice>(&hwInfo, executionEnvironment, 0));
    ASSERT_NE(nullptr, device);

    auto lowPriorityEngine = device->tryGetEngine(aub_stream::EngineType::ENGINE_CCS, EngineUsage::lowPriority);
    if (lowPriorityEngine == nullptr) {
        GTEST_SKIP();
    }
    EXPECT_FALSE(lowPriorityEngine->osContext->isPartOfContextGroup());
    EXPECT_FALSE(lowPriorityEngine->osContext->getIsPrimaryEngine());
    EXPECT_TRUE(device->lowPrioritySecondaryEngines.empty());
    EXPECT_FALSE(device->secondaryEngines.empty());
}

struct LowPriorityContextGroupMaxOsContextCountTests : public LowPriorityContextGroupTests {
    uint32_t calculateMaxOsContextCount() {
        executionEnvironment->calculateMaxOsContextCount();
        return MemoryManager::maxOsContextCount;
    }

    uint32_t getLowPriorityEnginesCount() const {
        auto &rootDeviceEnvironment = *executionEnvironment->rootDeviceEnvironments[0];
        auto &engineInstances = rootDeviceEnvironment.getHelper<GfxCoreHelper>().getGpgpuEngineInstances(rootDeviceEnvironment);
        return static_cast<uint32_t>(std::count_if(engineInstances.begin(), engineInstances.end(), [](const auto &engine) { return engine.second == EngineUsage::lowPriority; }));
    }

    bool isLowPriorityContextGroupCounted() const {
        return getLowPriorityEnginesCount() > 0 && executionEnvironment->rootDeviceEnvironments[0]->isLowPriorityContextGroupSupported();
    }
};

HWTEST_F(LowPriorityContextGroupMaxOsContextCountTests, givenOsInterfaceNotSupportingLowPriorityContextGroupWhenCalculatingMaxOsContextCountThenEachLowPriorityEngineIsCountedAsSingleContext) {
    createExecutionEnvironmentWithOsInterface();
    if (!isLowPriorityContextGroupCounted()) {
        GTEST_SKIP();
    }
    const auto maxOsContextCountWithLowPriorityContextGroups = calculateMaxOsContextCount();

    osInterface->lowPriorityContextGroupSupported = false;
    EXPECT_FALSE(executionEnvironment->rootDeviceEnvironments[0]->isLowPriorityContextGroupSupported());
    EXPECT_EQ(maxOsContextCountWithLowPriorityContextGroups - getLowPriorityEnginesCount() * (contextGroupSize - 1), calculateMaxOsContextCount());
}

HWTEST2_PRODUCT_F(LowPriorityContextGroupMaxOsContextCountTests, givenProductHelperNotSupportingLowPriorityContextGroupWhenCalculatingMaxOsContextCountThenEachLowPriorityEngineIsCountedAsSingleContext, MatchAny) {
    struct ProductHelperWithoutLowPriorityContextGroup : ProductHelperHw<productFamily> {
        bool isLowPriorityContextGroupSupported() const override {
            return false;
        }
    };

    createExecutionEnvironmentWithOsInterface();
    if (!isLowPriorityContextGroupCounted()) {
        GTEST_SKIP();
    }
    const auto maxOsContextCountWithLowPriorityContextGroups = calculateMaxOsContextCount();
    const auto lowPriorityEnginesCount = getLowPriorityEnginesCount();

    RAIIProductHelperFactory<ProductHelperWithoutLowPriorityContextGroup> raiiProductHelper(*executionEnvironment->rootDeviceEnvironments[0]);
    EXPECT_FALSE(executionEnvironment->rootDeviceEnvironments[0]->isLowPriorityContextGroupSupported());
    EXPECT_EQ(maxOsContextCountWithLowPriorityContextGroups - lowPriorityEnginesCount * (contextGroupSize - 1), calculateMaxOsContextCount());
}

HWTEST_F(LowPriorityContextGroupMaxOsContextCountTests, givenContextGroupNotSupportedWhenCheckingLowPriorityContextGroupSupportThenFalseIsReturned) {
    debugManager.flags.ContextGroupSize.set(0);
    createExecutionEnvironmentWithOsInterface();

    EXPECT_FALSE(executionEnvironment->rootDeviceEnvironments[0]->isLowPriorityContextGroupSupported());
}

HWTEST_F(LowPriorityContextGroupMaxOsContextCountTests, givenMultipleSubDevicesAndOsInterfaceNotSupportingLowPriorityContextGroupWhenCalculatingMaxOsContextCountThenRootLowPriorityContextGroupIsNotCounted) {
    debugManager.flags.CreateMultipleSubDevices.set(2);
    debugManager.flags.EnableImplicitScaling.set(0);
    createExecutionEnvironmentWithOsInterface();
    if (!isLowPriorityContextGroupCounted()) {
        GTEST_SKIP();
    }
    const auto maxOsContextCountWithLowPriorityContextGroups = calculateMaxOsContextCount();

    osInterface->lowPriorityContextGroupSupported = false;
    constexpr uint32_t subDevicesCount = 2;
    const auto lowPrioritySubDeviceContextsCount = subDevicesCount * getLowPriorityEnginesCount() * (contextGroupSize - 1);
    EXPECT_EQ(maxOsContextCountWithLowPriorityContextGroups - lowPrioritySubDeviceContextsCount - contextGroupSize, calculateMaxOsContextCount());
}

HWTEST_F(LowPriorityContextGroupMaxOsContextCountTests, givenMultipleSubDevicesAndImplicitScalingEnabledWhenCalculatingMaxOsContextCountThenRootLowPriorityContextGroupIsNotCounted) {
    debugManager.flags.CreateMultipleSubDevices.set(2);
    debugManager.flags.EnableImplicitScaling.set(0);
    createExecutionEnvironmentWithOsInterface();
    if (!isLowPriorityContextGroupCounted()) {
        GTEST_SKIP();
    }
    const auto maxOsContextCountWithRootLowPriorityContextGroup = calculateMaxOsContextCount();

    debugManager.flags.EnableImplicitScaling.set(1);
    EXPECT_EQ(maxOsContextCountWithRootLowPriorityContextGroup - contextGroupSize, calculateMaxOsContextCount());
}

HWTEST_F(LowPriorityContextGroupMaxOsContextCountTests, givenTwoStandaloneLowPriorityEnginesAndFullContextGroupSizeWhenCalculatingMaxOsContextCountThenEachLowPriorityEngineIsCountedAsSingleContext) {
    struct GfxCoreHelperWithTwoLowPriorityEngines : GfxCoreHelperHw<FamilyType> {
        const EngineInstancesContainer getGpgpuEngineInstances(const RootDeviceEnvironment &rootDeviceEnvironment) const override {
            return {{aub_stream::ENGINE_CCS, EngineUsage::regular},
                    {aub_stream::ENGINE_CCS, EngineUsage::lowPriority},
                    {aub_stream::ENGINE_BCS, EngineUsage::regular},
                    {aub_stream::ENGINE_BCS, EngineUsage::lowPriority}};
        }
    };

    debugManager.flags.ContextGroupSize.set(fullContextGroupSize);
    createExecutionEnvironmentWithOsInterface();
    osInterface->lowPriorityContextGroupSupported = false;
    RAIIGfxCoreHelperFactory<GfxCoreHelperWithTwoLowPriorityEngines> raiiGfxCoreHelper(*executionEnvironment->rootDeviceEnvironments[0]);

    constexpr uint32_t regularContextGroupsCount = 2;
    constexpr uint32_t standaloneLowPriorityEnginesCount = 2;
    EXPECT_EQ(regularContextGroupsCount * fullContextGroupSize + standaloneLowPriorityEnginesCount, calculateMaxOsContextCount());
}

HWTEST_F(LowPriorityContextGroupMaxOsContextCountTests, givenImplicitScalingEnabledAndAffinityMaskWithSingleSubDeviceWhenCalculatingMaxOsContextCountThenRootLowPriorityContextGroupIsCounted) {
    debugManager.flags.CreateMultipleSubDevices.set(2);
    debugManager.flags.EnableImplicitScaling.set(1);
    createExecutionEnvironmentWithOsInterface();
    if (!isLowPriorityContextGroupCounted()) {
        GTEST_SKIP();
    }
    const auto maxOsContextCountWithoutRootLowPriorityContextGroup = calculateMaxOsContextCount();

    executionEnvironment->rootDeviceEnvironments[0]->deviceAffinityMask = DeviceBitfield{1u};
    EXPECT_EQ(maxOsContextCountWithoutRootLowPriorityContextGroup + contextGroupSize, calculateMaxOsContextCount());
}

HWTEST_F(LowPriorityContextGroupMaxOsContextCountTests, givenMultipleSubDevicesWhenDeviceIsCreatedThenRegisteredOsContextsFitInMaxOsContextCount) {
    VariableBackup<bool> mockDeviceFlagBackup(&MockDevice::createSingleDevice, false);
    debugManager.flags.CreateMultipleSubDevices.set(2);

    for (auto enableImplicitScaling : {0, 1}) {
        for (auto lowPriorityContextGroupSupported : {true, false}) {
            debugManager.flags.EnableImplicitScaling.set(enableImplicitScaling);
            createExecutionEnvironmentWithOsInterface();
            osInterface->lowPriorityContextGroupSupported = lowPriorityContextGroupSupported;
            auto device = createDeviceWithOsInterface();
            ASSERT_NE(nullptr, device);

            EXPECT_LE(device->getMemoryManager()->getRegisteredEngines(0).size(), MemoryManager::maxOsContextCount);

            device.reset();
            executionEnvironment->decRefInternal();
            executionEnvironment = nullptr;
        }
    }
}

HWTEST_F(LowPriorityContextGroupTests, givenLowPriorityContextGroupWhenDeviceIsCreatedThenFirstSubmissionIsDeferredOnlyForLowPriorityPrimary) {
    auto device = createDevice();

    auto lowPriorityEngine = device->tryGetEngine(aub_stream::EngineType::ENGINE_CCS, EngineUsage::lowPriority);
    if (lowPriorityEngine == nullptr || !lowPriorityEngine->osContext->isPartOfContextGroup()) {
        GTEST_SKIP();
    }
    auto regularEngine = device->tryGetEngine(aub_stream::EngineType::ENGINE_CCS, EngineUsage::regular);
    ASSERT_NE(nullptr, regularEngine);

    auto lowPriorityCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(lowPriorityEngine->commandStreamReceiver);
    auto regularCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(regularEngine->commandStreamReceiver);
    EXPECT_TRUE(lowPriorityCsr->isStateInitSubmissionDeferred());
    EXPECT_FALSE(regularCsr->isStateInitSubmissionDeferred());
    EXPECT_EQ(0u, lowPriorityCsr->initializeDeviceWithFirstSubmissionCalled);
    EXPECT_EQ(0u, lowPriorityCsr->peekTaskCount());
    EXPECT_NE(0u, regularCsr->initializeDeviceWithFirstSubmissionCalled);
}

template <typename GfxFamily>
struct FirstSubmissionOrderRecordingCsr : public UltCommandStreamReceiver<GfxFamily> {
    using UltCommandStreamReceiver<GfxFamily>::UltCommandStreamReceiver;

    SubmissionStatus initializeDeviceWithFirstSubmission(Device &device) override {
        if (firstSubmissionOrder == 0) {
            firstSubmissionOrder = ++firstSubmissionsCount;
        }
        return UltCommandStreamReceiver<GfxFamily>::initializeDeviceWithFirstSubmission(device);
    }

    uint32_t firstSubmissionOrder = 0;
    static inline uint32_t firstSubmissionsCount = 0;
};

HWTEST_F(LowPriorityContextGroupTests, givenDeferStateInitSubmissionDisabledWhenDeviceIsCreatedThenLowPriorityPrimaryIsInitializedBeforeRegularEngine) {
    debugManager.flags.DeferStateInitSubmissionToFirstRegularUsage.set(0);
    using RecordingCsr = FirstSubmissionOrderRecordingCsr<FamilyType>;
    VariableBackup<uint32_t> firstSubmissionsCountBackup(&RecordingCsr::firstSubmissionsCount, 0u);
    EnvironmentWithCsrWrapper environment;
    environment.setCsrType<RecordingCsr>();

    auto device = createDevice();

    auto lowPriorityEngine = device->tryGetEngine(aub_stream::EngineType::ENGINE_CCS, EngineUsage::lowPriority);
    if (lowPriorityEngine == nullptr || !lowPriorityEngine->osContext->isPartOfContextGroup()) {
        GTEST_SKIP();
    }
    auto regularEngine = device->tryGetEngine(aub_stream::EngineType::ENGINE_CCS, EngineUsage::regular);
    ASSERT_NE(nullptr, regularEngine);

    auto lowPriorityCsr = static_cast<RecordingCsr *>(lowPriorityEngine->commandStreamReceiver);
    auto regularCsr = static_cast<RecordingCsr *>(regularEngine->commandStreamReceiver);
    EXPECT_FALSE(lowPriorityCsr->isStateInitSubmissionDeferred());
    EXPECT_NE(0u, lowPriorityCsr->firstSubmissionOrder);
    EXPECT_NE(0u, regularCsr->firstSubmissionOrder);
    EXPECT_LT(lowPriorityCsr->firstSubmissionOrder, regularCsr->firstSubmissionOrder);
}

HWTEST_F(LowPriorityContextGroupTests, givenLowPrioritySecondaryContextsWhenEnsuringPrimaryCsrInitializedThenPrimaryIsSubmittedOnceAndEachSecondaryWaitsForItOnce) {
    auto device = createDevice();

    auto lowPriorityEngine = device->tryGetEngine(aub_stream::EngineType::ENGINE_CCS, EngineUsage::lowPriority);
    if (lowPriorityEngine == nullptr || !lowPriorityEngine->osContext->isPartOfContextGroup()) {
        GTEST_SKIP();
    }
    auto &lowPrioritySecondaryEngines = device->lowPrioritySecondaryEngines[aub_stream::EngineType::ENGINE_CCS];
    ASSERT_LE(3u, lowPrioritySecondaryEngines.engines.size());

    auto primaryCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(lowPrioritySecondaryEngines.engines[0].commandStreamReceiver);
    *primaryCsr->getTagAddress() = 0;
    auto secondaryCsr1 = static_cast<UltCommandStreamReceiver<FamilyType> *>(lowPrioritySecondaryEngines.engines[1].commandStreamReceiver);
    auto secondaryCsr2 = static_cast<UltCommandStreamReceiver<FamilyType> *>(lowPrioritySecondaryEngines.engines[2].commandStreamReceiver);
    ASSERT_TRUE(device->initializeSecondaryEngine(lowPrioritySecondaryEngines.engines[1]));
    ASSERT_TRUE(device->initializeSecondaryEngine(lowPrioritySecondaryEngines.engines[2]));
    EXPECT_TRUE(secondaryCsr1->isStateInitSubmissionDeferred());

    EXPECT_EQ(SubmissionStatus::success, secondaryCsr1->ensureStateInitSubmitted());
    EXPECT_EQ(1u, primaryCsr->initializeDeviceWithFirstSubmissionCalled);
    const auto stateInitTaskCount = primaryCsr->peekTaskCount();
    EXPECT_NE(0u, stateInitTaskCount);
    EXPECT_EQ(1u, secondaryCsr1->flushPrimaryCsrStateInitWaitCalled);
    EXPECT_EQ(stateInitTaskCount, secondaryCsr1->flushPrimaryCsrStateInitWaitTaskCount);
    EXPECT_EQ(primaryCsr->getActivePartitions(), secondaryCsr1->flushPrimaryCsrStateInitWaitPartitionCount);

    EXPECT_EQ(SubmissionStatus::success, secondaryCsr2->ensureStateInitSubmitted());
    EXPECT_EQ(1u, primaryCsr->initializeDeviceWithFirstSubmissionCalled);
    EXPECT_EQ(1u, secondaryCsr2->flushPrimaryCsrStateInitWaitCalled);
    EXPECT_EQ(stateInitTaskCount, secondaryCsr2->flushPrimaryCsrStateInitWaitTaskCount);

    auto primaryLocks = primaryCsr->recursiveLockCounter.load();
    EXPECT_EQ(SubmissionStatus::success, secondaryCsr1->ensureStateInitSubmitted());
    EXPECT_EQ(SubmissionStatus::success, primaryCsr->ensureStateInitSubmitted());
    EXPECT_EQ(primaryLocks, primaryCsr->recursiveLockCounter.load());
    EXPECT_EQ(1u, secondaryCsr1->flushPrimaryCsrStateInitWaitCalled);
    EXPECT_EQ(0u, primaryCsr->flushPrimaryCsrStateInitWaitCalled);
    EXPECT_EQ(1u, secondaryCsr1->initializeDeviceWithFirstSubmissionCalled);
    EXPECT_EQ(1u, secondaryCsr2->initializeDeviceWithFirstSubmissionCalled);
}

HWTEST_F(LowPriorityContextGroupTests, givenPrimaryStateInitCompletedAndLaterWorkPendingWhenSecondaryIsInitializedThenNoWaitIsSubmitted) {
    auto device = createDevice();

    auto lowPriorityEngine = device->tryGetEngine(aub_stream::EngineType::ENGINE_CCS, EngineUsage::lowPriority);
    if (lowPriorityEngine == nullptr || !lowPriorityEngine->osContext->isPartOfContextGroup()) {
        GTEST_SKIP();
    }
    auto &lowPrioritySecondaryEngines = device->lowPrioritySecondaryEngines[aub_stream::EngineType::ENGINE_CCS];
    ASSERT_LE(3u, lowPrioritySecondaryEngines.engines.size());
    auto primaryCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(lowPrioritySecondaryEngines.engines[0].commandStreamReceiver);
    *primaryCsr->getTagAddress() = 0;
    auto secondaryCsr1 = static_cast<UltCommandStreamReceiver<FamilyType> *>(lowPrioritySecondaryEngines.engines[1].commandStreamReceiver);
    auto secondaryCsr2 = static_cast<UltCommandStreamReceiver<FamilyType> *>(lowPrioritySecondaryEngines.engines[2].commandStreamReceiver);
    ASSERT_TRUE(device->initializeSecondaryEngine(lowPrioritySecondaryEngines.engines[1]));
    ASSERT_TRUE(device->initializeSecondaryEngine(lowPrioritySecondaryEngines.engines[2]));

    EXPECT_EQ(SubmissionStatus::success, secondaryCsr1->ensureStateInitSubmitted());
    EXPECT_EQ(1u, secondaryCsr1->flushPrimaryCsrStateInitWaitCalled);

    *primaryCsr->getTagAddress() = primaryCsr->peekTaskCount();
    primaryCsr->taskCount++;
    EXPECT_EQ(SubmissionStatus::success, secondaryCsr2->ensureStateInitSubmitted());
    EXPECT_EQ(1u, primaryCsr->initializeDeviceWithFirstSubmissionCalled);
    EXPECT_EQ(1u, secondaryCsr2->initializeDeviceWithFirstSubmissionCalled);
    EXPECT_EQ(0u, secondaryCsr2->flushPrimaryCsrStateInitWaitCalled);
}

HWTEST_F(LowPriorityContextGroupTests, givenAggregatedProcessesWhenPrimaryInitIsPendingThenSecondaryWaitsBeforeItsOwnPrologue) {
    using MI_SEMAPHORE_WAIT = typename FamilyType::MI_SEMAPHORE_WAIT;
    auto device = createDeviceForProcessCount(2);
    if (!device->getCompilerProductHelper().isHeaplessModeEnabled(device->getHardwareInfo())) {
        GTEST_SKIP();
    }

    uint32_t testedGroups = 0;
    for (auto &[engineType, group] : device->lowPrioritySecondaryEngines) {
        if (group.engines.size() < 2) {
            continue;
        }
        testedGroups++;
        auto primaryCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(group.engines[0].commandStreamReceiver);
        auto secondaryCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(group.engines[1].commandStreamReceiver);
        ASSERT_TRUE(device->initializeSecondaryEngine(group.engines[1]));
        *primaryCsr->getTagAddress() = 0;

        auto &stream = secondaryCsr->getCS(0);
        auto start = stream.getUsed();
        ASSERT_EQ(SubmissionStatus::success, secondaryCsr->ensureStateInitSubmitted());
        HardwareParse parser;
        parser.parseCommands<FamilyType>(stream, start);
        ASSERT_FALSE(parser.cmdList.empty());
        auto wait = genCmdCast<MI_SEMAPHORE_WAIT *>(parser.cmdList.front());
        ASSERT_NE(nullptr, wait) << EngineHelpers::engineTypeToString(engineType);
        EXPECT_EQ(primaryCsr->getTagAllocation()->getGpuAddress(), UnitTestHelper<FamilyType>::getSemaphoreWaitAddress(wait));
        if (EngineHelpers::isCcs(engineType)) {
            EXPECT_NE(nullptr, secondaryCsr->commandStreamHeaplessProlog);
        }
        EXPECT_EQ(2u, secondaryCsr->peekTaskCount());
        EXPECT_EQ(SubmissionStatus::success, secondaryCsr->ensureStateInitSubmitted());
        EXPECT_EQ(2u, secondaryCsr->peekTaskCount());
    }
    if (testedGroups == 0) {
        GTEST_SKIP();
    }
}

HWTEST_F(LowPriorityContextGroupTests, givenAggregatedProcessesWhenSecondaryHasAlreadySubmittedWithoutDeferralThenNoExtraPrologueIsSent) {
    auto device = createDeviceForProcessCount(2);
    auto &group = device->secondaryEngines[aub_stream::EngineType::ENGINE_CCS];
    if (group.engines.size() < 2 || !device->getCompilerProductHelper().isHeaplessModeEnabled(device->getHardwareInfo())) {
        GTEST_SKIP();
    }

    auto csr = static_cast<UltCommandStreamReceiver<FamilyType> *>(group.engines[1].commandStreamReceiver);
    ASSERT_TRUE(device->initializeSecondaryEngine(group.engines[1]));
    ASSERT_FALSE(csr->isStateInitSubmissionDeferred());
    ASSERT_EQ(SubmissionStatus::success, csr->flushTagUpdate());
    const auto taskCount = csr->peekTaskCount();
    EXPECT_EQ(SubmissionStatus::success, csr->initializeDeviceWithFirstSubmission(*device));
    EXPECT_EQ(taskCount, csr->peekTaskCount());
}

HWTEST_F(LowPriorityContextGroupTests, givenFailedSecondaryPrologueWhenSubmittingAgainThenTheFailureIsReturnedWithoutRetrying) {
    auto device = createDeviceForProcessCount(2);
    auto &group = device->lowPrioritySecondaryEngines[aub_stream::EngineType::ENGINE_CCS];
    if (group.engines.size() < 2 || !device->getCompilerProductHelper().isHeaplessModeEnabled(device->getHardwareInfo())) {
        GTEST_SKIP();
    }

    auto primaryCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(group.engines[0].commandStreamReceiver);
    auto secondaryCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(group.engines[1].commandStreamReceiver);
    ASSERT_TRUE(device->initializeSecondaryEngine(group.engines[1]));
    ASSERT_EQ(SubmissionStatus::success, primaryCsr->ensureStateInitSubmitted());
    *primaryCsr->getTagAddress() = primaryCsr->peekTaskCount();
    secondaryCsr->flushReturnValue = SubmissionStatus::outOfMemory;
    EXPECT_EQ(SubmissionStatus::outOfMemory, secondaryCsr->ensureStateInitSubmitted());
    secondaryCsr->flushReturnValue.reset();
    EXPECT_EQ(SubmissionStatus::outOfMemory, secondaryCsr->ensureStateInitSubmitted());
    EXPECT_EQ(1u, secondaryCsr->initializeDeviceWithFirstSubmissionCalled);
    EXPECT_EQ(0u, secondaryCsr->peekTaskCount());
}

HWTEST_F(LowPriorityContextGroupTests, givenFailedSubmissionWhenEnsuringPrimaryCsrInitializedThenErrorIsReturnedAndOnlyTheSecondaryWaitIsRetried) {
    auto device = createDevice();

    auto lowPriorityEngine = device->tryGetEngine(aub_stream::EngineType::ENGINE_CCS, EngineUsage::lowPriority);
    if (lowPriorityEngine == nullptr || !lowPriorityEngine->osContext->isPartOfContextGroup()) {
        GTEST_SKIP();
    }
    auto &lowPrioritySecondaryEngines = device->lowPrioritySecondaryEngines[aub_stream::EngineType::ENGINE_CCS];
    ASSERT_LE(2u, lowPrioritySecondaryEngines.engines.size());
    auto primaryCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(lowPrioritySecondaryEngines.engines[0].commandStreamReceiver);
    *primaryCsr->getTagAddress() = 0;
    auto secondaryCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(lowPrioritySecondaryEngines.engines[1].commandStreamReceiver);
    ASSERT_TRUE(device->initializeSecondaryEngine(lowPrioritySecondaryEngines.engines[1]));

    secondaryCsr->flushPrimaryCsrStateInitWaitResult = SubmissionStatus::outOfMemory;
    EXPECT_EQ(SubmissionStatus::outOfMemory, secondaryCsr->ensureStateInitSubmitted());
    EXPECT_EQ(1u, secondaryCsr->flushPrimaryCsrStateInitWaitCalled);
    secondaryCsr->flushPrimaryCsrStateInitWaitResult.reset();

    EXPECT_EQ(SubmissionStatus::success, secondaryCsr->ensureStateInitSubmitted());
    EXPECT_EQ(SubmissionStatus::success, secondaryCsr->ensureStateInitSubmitted());
    EXPECT_EQ(1u, primaryCsr->initializeDeviceWithFirstSubmissionCalled);
    EXPECT_EQ(2u, secondaryCsr->flushPrimaryCsrStateInitWaitCalled);
}

HWTEST_F(LowPriorityContextGroupTests, givenFailedPrimaryStateInitWhenEnsuringPrimaryCsrInitializedAgainThenSameErrorIsReturnedWithoutResubmission) {
    auto device = createDevice();

    auto lowPriorityEngine = device->tryGetEngine(aub_stream::EngineType::ENGINE_CCS, EngineUsage::lowPriority);
    if (lowPriorityEngine == nullptr || !lowPriorityEngine->osContext->isPartOfContextGroup()) {
        GTEST_SKIP();
    }
    auto &lowPrioritySecondaryEngines = device->lowPrioritySecondaryEngines[aub_stream::EngineType::ENGINE_CCS];
    ASSERT_LE(2u, lowPrioritySecondaryEngines.engines.size());
    auto primaryCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(lowPrioritySecondaryEngines.engines[0].commandStreamReceiver);
    auto secondaryCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(lowPrioritySecondaryEngines.engines[1].commandStreamReceiver);
    ASSERT_TRUE(device->initializeSecondaryEngine(lowPrioritySecondaryEngines.engines[1]));

    primaryCsr->initializeDeviceWithFirstSubmissionResult = SubmissionStatus::failed;
    EXPECT_EQ(SubmissionStatus::failed, secondaryCsr->ensureStateInitSubmitted());
    primaryCsr->initializeDeviceWithFirstSubmissionResult.reset();

    EXPECT_EQ(SubmissionStatus::failed, secondaryCsr->ensureStateInitSubmitted());
    EXPECT_EQ(SubmissionStatus::failed, primaryCsr->ensureStateInitSubmitted());
    EXPECT_EQ(1u, primaryCsr->initializeDeviceWithFirstSubmissionCalled);
    EXPECT_EQ(0u, secondaryCsr->flushPrimaryCsrStateInitWaitCalled);
    EXPECT_EQ(0u, secondaryCsr->peekTaskCount());
}

HWTEST_F(LowPriorityContextGroupTests, givenPrimaryStateInitWithoutSubmissionWhenEnsuringPrimaryCsrInitializedOnSecondaryThenNoWaitIsSubmitted) {
    auto device = createDevice();

    auto lowPriorityEngine = device->tryGetEngine(aub_stream::EngineType::ENGINE_CCS, EngineUsage::lowPriority);
    if (lowPriorityEngine == nullptr || !lowPriorityEngine->osContext->isPartOfContextGroup()) {
        GTEST_SKIP();
    }
    auto &lowPrioritySecondaryEngines = device->lowPrioritySecondaryEngines[aub_stream::EngineType::ENGINE_CCS];
    ASSERT_LE(2u, lowPrioritySecondaryEngines.engines.size());
    auto primaryCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(lowPrioritySecondaryEngines.engines[0].commandStreamReceiver);
    auto secondaryCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(lowPrioritySecondaryEngines.engines[1].commandStreamReceiver);
    ASSERT_TRUE(device->initializeSecondaryEngine(lowPrioritySecondaryEngines.engines[1]));

    primaryCsr->initializeDeviceWithFirstSubmissionResult = SubmissionStatus::success;
    EXPECT_EQ(SubmissionStatus::success, secondaryCsr->ensureStateInitSubmitted());
    EXPECT_EQ(1u, primaryCsr->initializeDeviceWithFirstSubmissionCalled);
    EXPECT_EQ(0u, secondaryCsr->flushPrimaryCsrStateInitWaitCalled);
    EXPECT_EQ(1u, secondaryCsr->initializeDeviceWithFirstSubmissionCalled);

    EXPECT_EQ(SubmissionStatus::success, secondaryCsr->ensureStateInitSubmitted());
    EXPECT_EQ(1u, secondaryCsr->initializeDeviceWithFirstSubmissionCalled);
    EXPECT_EQ(0u, secondaryCsr->flushPrimaryCsrStateInitWaitCalled);
}

HWTEST_F(LowPriorityContextGroupTests, givenLowPrioritySecondaryCsrWhenFlushingPrimaryCsrStateInitWaitThenWaitForPrimaryTagPrecedesTagUpdate) {
    using MI_SEMAPHORE_WAIT = typename FamilyType::MI_SEMAPHORE_WAIT;
    using PIPE_CONTROL = typename FamilyType::PIPE_CONTROL;
    using MI_FLUSH_DW = typename FamilyType::MI_FLUSH_DW;

    debugManager.flags.Enable64BitSemaphore.set(HasSemaphore64bCmd<FamilyType> ? 1 : 0);
    auto device = createDevice();

    uint32_t testedGroups = 0;
    for (auto &[engineType, lowPrioritySecondaryEngines] : device->lowPrioritySecondaryEngines) {
        if (lowPrioritySecondaryEngines.engines.size() < 2) {
            continue;
        }
        testedGroups++;
        auto primaryCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(lowPrioritySecondaryEngines.engines[0].commandStreamReceiver);
        auto secondaryCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(lowPrioritySecondaryEngines.engines[1].commandStreamReceiver);
        ASSERT_TRUE(device->initializeSecondaryEngine(lowPrioritySecondaryEngines.engines[1]));

        secondaryCsr->storeMakeResidentAllocations = true;

        auto &commandStream = secondaryCsr->getCS(0);
        auto commandStreamOffset = commandStream.getUsed();
        constexpr TaskCountType primaryStateInitTaskCount = 3;
        EXPECT_EQ(SubmissionStatus::success, secondaryCsr->flushPrimaryCsrStateInitWait(primaryStateInitTaskCount, 1u));

        EXPECT_EQ(1u, secondaryCsr->peekTaskCount());
        EXPECT_EQ(1u, secondaryCsr->peekLatestFlushedTaskCount());
        EXPECT_TRUE(secondaryCsr->isMadeResident(primaryCsr->getTagAllocation()));

        HardwareParse hwParser;
        hwParser.parseCommands<FamilyType>(commandStream, commandStreamOffset);
        auto semaphoreIt = find<MI_SEMAPHORE_WAIT *>(hwParser.cmdList.begin(), hwParser.cmdList.end());
        ASSERT_NE(hwParser.cmdList.end(), semaphoreIt);
        auto semaphore = genCmdCast<MI_SEMAPHORE_WAIT *>(*semaphoreIt);
        EXPECT_EQ(primaryCsr->getTagAllocation()->getGpuAddress(), UnitTestHelper<FamilyType>::getSemaphoreWaitAddress(semaphore));
        EXPECT_EQ(primaryStateInitTaskCount, UnitTestHelper<FamilyType>::getSemaphoreWaitData(semaphore));
        EXPECT_EQ(MI_SEMAPHORE_WAIT::COMPARE_OPERATION::COMPARE_OPERATION_SAD_GREATER_THAN_OR_EQUAL_SDD, semaphore->getCompareOperation());
        if constexpr (HasSemaphore64bCmd<FamilyType>) {
            EXPECT_FALSE(semaphore->get64BCompareDisable());
        }

        const auto tagAddress = secondaryCsr->getTagAllocation()->getGpuAddress();
        bool tagUpdateFound = false;
        for (auto it = semaphoreIt; it != hwParser.cmdList.end(); it++) {
            if (auto pipeControl = genCmdCast<PIPE_CONTROL *>(*it)) {
                tagUpdateFound |= UnitTestHelper<FamilyType>::getPipeControlPostSyncAddress(*pipeControl) == tagAddress && pipeControl->getImmediateData() == 1u;
            }
            if (auto miFlush = genCmdCast<MI_FLUSH_DW *>(*it)) {
                tagUpdateFound |= miFlush->getDestinationAddress() == tagAddress && miFlush->getImmediateData() == 1u;
            }
        }
        EXPECT_TRUE(tagUpdateFound) << EngineHelpers::engineTypeToString(engineType);
    }
    if (testedGroups == 0) {
        GTEST_SKIP();
    }
}

HWTEST_F(LowPriorityContextGroupTests, givenFailedFlushWhenFlushingPrimaryCsrStateInitWaitThenEnginePrologueStateIsRestored) {
    auto device = createDevice();

    auto lowPriorityEngine = device->tryGetEngine(aub_stream::EngineType::ENGINE_CCS, EngineUsage::lowPriority);
    if (lowPriorityEngine == nullptr || !lowPriorityEngine->osContext->isPartOfContextGroup()) {
        GTEST_SKIP();
    }
    auto &lowPrioritySecondaryEngines = device->lowPrioritySecondaryEngines[aub_stream::EngineType::ENGINE_CCS];
    ASSERT_LE(2u, lowPrioritySecondaryEngines.engines.size());
    auto secondaryCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(lowPrioritySecondaryEngines.engines[1].commandStreamReceiver);
    ASSERT_TRUE(device->initializeSecondaryEngine(lowPrioritySecondaryEngines.engines[1]));

    secondaryCsr->isEnginePrologueSent = false;
    secondaryCsr->flushReturnValue = SubmissionStatus::outOfMemory;

    EXPECT_EQ(SubmissionStatus::outOfMemory, secondaryCsr->flushPrimaryCsrStateInitWait(1u, 1u));
    EXPECT_EQ(0u, secondaryCsr->peekTaskCount());
    EXPECT_FALSE(secondaryCsr->isEnginePrologueSent);
}

HWTEST_F(LowPriorityContextGroupTests, givenExposeSingleDeviceModeWhenRootDeviceIsCreatedThenLowPriorityRootEngineIsPrimaryOfLowPriorityContextGroup) {
    VariableBackup<bool> mockDeviceFlagBackup(&MockDevice::createSingleDevice, false);
    debugManager.flags.CreateMultipleSubDevices.set(2);

    auto rootExecutionEnvironment = MockDevice::prepareExecutionEnvironment(&hwInfo, 0);
    rootExecutionEnvironment->rootDeviceEnvironments[0]->setExposeSingleDeviceMode(true);
    auto device = std::unique_ptr<MockDevice>(MockDevice::createWithExecutionEnvironment<MockDevice>(&hwInfo, rootExecutionEnvironment, 0));
    ASSERT_NE(nullptr, device);

    auto lowPriorityEngine = device->tryGetEngine(aub_stream::EngineType::ENGINE_CCS, EngineUsage::lowPriority);
    if (lowPriorityEngine == nullptr || !device->getProductHelper().isLowPriorityContextGroupSupported()) {
        GTEST_SKIP();
    }
    EXPECT_TRUE(lowPriorityEngine->osContext->isRootDevice());
    EXPECT_TRUE(lowPriorityEngine->osContext->isPartOfContextGroup());
    EXPECT_TRUE(lowPriorityEngine->osContext->getIsPrimaryEngine());

    auto lowPrioritySecondaryEnginesIt = device->lowPrioritySecondaryEngines.find(aub_stream::EngineType::ENGINE_CCS);
    ASSERT_NE(device->lowPrioritySecondaryEngines.end(), lowPrioritySecondaryEnginesIt);
    auto &lowPrioritySecondaryEngines = lowPrioritySecondaryEnginesIt->second;
    ASSERT_EQ(contextGroupSize, lowPrioritySecondaryEngines.engines.size());
    for (uint32_t i = 1; i < lowPrioritySecondaryEngines.engines.size(); i++) {
        auto &secondaryOsContext = *lowPrioritySecondaryEngines.engines[i].osContext;
        EXPECT_TRUE(secondaryOsContext.isLowPriority());
        EXPECT_TRUE(secondaryOsContext.isRootDevice());
        EXPECT_EQ(lowPriorityEngine->osContext, secondaryOsContext.getPrimaryContext());
    }

    auto &regularSecondaryEngines = device->secondaryEngines[aub_stream::EngineType::ENGINE_CCS];
    ASSERT_FALSE(regularSecondaryEngines.engines.empty());
    EXPECT_FALSE(regularSecondaryEngines.engines[0].osContext->isLowPriority());
}

HWTEST_F(DeviceTests, givenRootDeviceWithCCSEngineAndContextGroupSizeEnabledWhenDeviceIsCreatedThenSecondaryEnginesAreCreated) {
    if (defaultHwInfo->capabilityTable.defaultEngineType != aub_stream::EngineType::ENGINE_CCS) {
        GTEST_SKIP();
    }
    DebugManagerStateRestore dbgRestorer;
    debugManager.flags.ExperimentalUseSecondaryContextForInternalEngine.set(0);
    const uint32_t contextGroupSize = 8;
    debugManager.flags.ContextGroupSize.set(contextGroupSize);
    debugManager.flags.CreateMultipleSubDevices.set(2);

    HardwareInfo hwInfo = *defaultHwInfo;
    hwInfo.featureTable.flags.ftrCCSNode = true;
    hwInfo.featureTable.ftrBcsInfo = 0;
    hwInfo.capabilityTable.defaultEngineType = aub_stream::ENGINE_CCS;
    hwInfo.gtSystemInfo.CCSInfo.NumberOfCCSEnabled = 1;

    bool singleDeviceMode[] = {false, true};

    for (auto &singleDevMode : singleDeviceMode) {
        auto executionEnvironment = MockDevice::prepareExecutionEnvironment(&hwInfo, 0);

        if (singleDevMode) {
            executionEnvironment->rootDeviceEnvironments[0]->setExposeSingleDeviceMode(true);
        }
        auto device = std::unique_ptr<MockDevice>(MockDevice::createWithExecutionEnvironment<MockDevice>(&hwInfo, executionEnvironment, 0));
        auto &engineGroups = device->getRegularEngineGroups();

        auto engineGroupType = EngineGroupType::compute;
        size_t computeEnginesCount = 0;
        for (const auto &engine : engineGroups) {
            if (engine.engineGroupType == engineGroupType) {
                computeEnginesCount = engine.engines.size();
            }
        }

        if (computeEnginesCount == 0) {
            GTEST_SKIP();
        }

        ASSERT_EQ(computeEnginesCount, device->secondaryEngines.size());
        ASSERT_EQ(contextGroupSize, device->secondaryEngines[aub_stream::EngineType::ENGINE_CCS].engines.size());

        auto defaultEngine = device->getDefaultEngine();
        EXPECT_EQ(defaultEngine.commandStreamReceiver, device->secondaryEngines[aub_stream::EngineType::ENGINE_CCS].engines[0].commandStreamReceiver);

        const uint32_t regularContextCount = std::min(contextGroupSize / 2, 4u);

        for (uint32_t ccsIndex = 0; ccsIndex < computeEnginesCount; ccsIndex++) {
            auto &secondaryEngines = device->secondaryEngines[EngineHelpers::mapCcsIndexToEngineType(ccsIndex)];

            EXPECT_TRUE(secondaryEngines.engines[0].osContext->isPartOfContextGroup());
            EXPECT_EQ(nullptr, secondaryEngines.engines[0].osContext->getPrimaryContext());

            for (size_t i = 1; i < device->secondaryEngines[aub_stream::EngineType::ENGINE_CCS].engines.size(); i++) {
                EXPECT_EQ(secondaryEngines.engines[0].osContext, secondaryEngines.engines[i].osContext->getPrimaryContext());
                EXPECT_TRUE(secondaryEngines.engines[i].osContext->isPartOfContextGroup());
                EXPECT_TRUE(secondaryEngines.engines[i].osContext->isRootDevice());
            }

            EXPECT_EQ(0u, secondaryEngines.regularCounter.load());
            EXPECT_EQ(0u, secondaryEngines.highPriorityCounter.load());

            EXPECT_EQ(regularContextCount, secondaryEngines.regularEnginesTotal);
            EXPECT_EQ(contextGroupSize - regularContextCount, secondaryEngines.highPriorityEnginesTotal);

            for (size_t contextId = 0; contextId < regularContextCount + 1; contextId++) {
                auto engine = device->getSecondaryEngineCsr({EngineHelpers::mapCcsIndexToEngineType(ccsIndex), EngineUsage::regular}, std::nullopt);
                ASSERT_NE(nullptr, engine);

                EXPECT_EQ(contextId + 1, secondaryEngines.regularCounter.load());
                if (contextId == regularContextCount) {
                    auto lowestTaskCountInPool = engine->commandStreamReceiver->peekTaskCount();
                    for (auto poolIndex : secondaryEngines.npIndices) {
                        lowestTaskCountInPool = std::min(lowestTaskCountInPool, secondaryEngines.engines[poolIndex].commandStreamReceiver->peekTaskCount());
                    }
                    EXPECT_EQ(lowestTaskCountInPool, engine->commandStreamReceiver->peekTaskCount());
                    EXPECT_EQ(0u, engine->commandStreamReceiver->getOutstandingWorkCount());
                }
            }

            for (size_t contextId = 0; contextId < contextGroupSize - regularContextCount + 1; contextId++) {
                auto engine = device->getSecondaryEngineCsr({EngineHelpers::mapCcsIndexToEngineType(ccsIndex), EngineUsage::highPriority}, std::nullopt);
                ASSERT_NE(nullptr, engine);

                EXPECT_EQ(contextId + 1, secondaryEngines.highPriorityCounter.load());
                if (contextId == contextGroupSize - regularContextCount) {
                    EXPECT_EQ(&secondaryEngines.engines[regularContextCount], engine);
                }
            }
        }
    }
}

HWTEST_F(DeviceTests, givenRootDeviceAndDebugFlagSetWhenCreatingSecondaryEnginesThenCreateCorrectNumberOfHighPriorityContexts) {
    if (defaultHwInfo->capabilityTable.defaultEngineType != aub_stream::EngineType::ENGINE_CCS) {
        GTEST_SKIP();
    }
    VariableBackup<bool> mockDeviceFlagBackup(&MockDevice::createSingleDevice, false);
    DebugManagerStateRestore dbgRestorer;
    const uint32_t contextGroupSize = 8;
    debugManager.flags.ContextGroupSize.set(contextGroupSize);
    debugManager.flags.CreateMultipleSubDevices.set(2);
    debugManager.flags.OverrideNumHighPriorityContexts.set(1);

    HardwareInfo hwInfo = *defaultHwInfo;
    hwInfo.featureTable.flags.ftrCCSNode = true;
    hwInfo.featureTable.ftrBcsInfo = 0;
    hwInfo.capabilityTable.defaultEngineType = aub_stream::ENGINE_CCS;
    hwInfo.gtSystemInfo.CCSInfo.NumberOfCCSEnabled = 1;

    auto device = std::unique_ptr<MockDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(&hwInfo));
    const uint32_t regularContextCount = 7u;

    uint32_t ccsIndex = 0;
    auto &secondaryEngines = device->secondaryEngines[EngineHelpers::mapCcsIndexToEngineType(ccsIndex)];

    EXPECT_TRUE(secondaryEngines.engines[0].osContext->isPartOfContextGroup());
    EXPECT_EQ(nullptr, secondaryEngines.engines[0].osContext->getPrimaryContext());

    EXPECT_EQ(0u, secondaryEngines.regularCounter.load());
    EXPECT_EQ(0u, secondaryEngines.highPriorityCounter.load());

    EXPECT_EQ(regularContextCount, secondaryEngines.regularEnginesTotal);
    EXPECT_EQ(contextGroupSize - regularContextCount, secondaryEngines.highPriorityEnginesTotal);
}

HWTEST_F(DeviceTests, givenContextGroupSizeEnabledWhenMoreHpEnginesCreatedThenFreeEnginesAreAssignedUpToHalfOfContextGroup) {
    DebugManagerStateRestore dbgRestorer;
    debugManager.flags.ExperimentalUseSecondaryContextForInternalEngine.set(0);
    const uint32_t contextGroupSize = 14;
    debugManager.flags.ContextGroupSize.set(contextGroupSize);

    HardwareInfo hwInfo = *defaultHwInfo;
    hwInfo.featureTable.flags.ftrCCSNode = true;
    hwInfo.featureTable.ftrBcsInfo = 0;
    hwInfo.capabilityTable.defaultEngineType = aub_stream::ENGINE_CCS;
    hwInfo.gtSystemInfo.CCSInfo.NumberOfCCSEnabled = 1;

    auto device = std::unique_ptr<MockDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(&hwInfo));
    auto &engineGroups = device->getRegularEngineGroups();

    auto engineGroupType = EngineGroupType::compute;
    size_t computeEnginesCount = 0;
    for (const auto &engine : engineGroups) {
        if (engine.engineGroupType == engineGroupType) {
            computeEnginesCount = engine.engines.size();
        }
    }

    if (computeEnginesCount == 0) {
        GTEST_SKIP();
    }

    ASSERT_EQ(computeEnginesCount, device->secondaryEngines.size());
    ASSERT_EQ(contextGroupSize, device->secondaryEngines[aub_stream::EngineType::ENGINE_CCS].engines.size());

    auto defaultEngine = device->getDefaultEngine();
    EXPECT_EQ(defaultEngine.commandStreamReceiver, device->secondaryEngines[aub_stream::EngineType::ENGINE_CCS].engines[0].commandStreamReceiver);

    const uint32_t maxHpContextCount = contextGroupSize / 2;

    for (uint32_t ccsIndex = 0; ccsIndex < computeEnginesCount; ccsIndex++) {
        auto &secondaryEngines = device->secondaryEngines[EngineHelpers::mapCcsIndexToEngineType(ccsIndex)];

        EXPECT_TRUE(secondaryEngines.engines[0].osContext->isPartOfContextGroup());
        EXPECT_EQ(nullptr, secondaryEngines.engines[0].osContext->getPrimaryContext());

        for (size_t i = 1; i < device->secondaryEngines[aub_stream::EngineType::ENGINE_CCS].engines.size(); i++) {
            EXPECT_EQ(secondaryEngines.engines[0].osContext, secondaryEngines.engines[i].osContext->getPrimaryContext());
            EXPECT_TRUE(secondaryEngines.engines[i].osContext->isPartOfContextGroup());
        }

        EXPECT_EQ(0u, secondaryEngines.regularCounter.load());
        EXPECT_EQ(0u, secondaryEngines.highPriorityCounter.load());

        auto regularContextCount = secondaryEngines.regularEnginesTotal;
        EXPECT_EQ(contextGroupSize - regularContextCount, secondaryEngines.highPriorityEnginesTotal);

        uint32_t npCounter = 0;
        uint32_t hpCounter = 0;
        std::vector<EngineControl *> hpEngines;

        for (size_t contextId = 0; contextId < maxHpContextCount + 2; contextId++) {

            if (contextId == 2) {
                auto engine = device->getSecondaryEngineCsr({EngineHelpers::mapCcsIndexToEngineType(ccsIndex), EngineUsage::regular}, std::nullopt);
                ASSERT_NE(nullptr, engine);

                EXPECT_EQ(1, secondaryEngines.regularCounter.load());
                EXPECT_EQ(&secondaryEngines.engines[npCounter], engine);
                EXPECT_FALSE(secondaryEngines.engines[npCounter].osContext->isHighPriority());

                npCounter++;
            }
            if (contextId == 6) {
                auto engine = device->getSecondaryEngineCsr({EngineHelpers::mapCcsIndexToEngineType(ccsIndex), EngineUsage::regular}, std::nullopt);
                ASSERT_NE(nullptr, engine);

                EXPECT_EQ(2, secondaryEngines.regularCounter.load());
                EXPECT_EQ(&secondaryEngines.engines[npCounter], engine);
                EXPECT_FALSE(secondaryEngines.engines[npCounter].osContext->isHighPriority());

                npCounter++;
            }

            auto engine = device->getSecondaryEngineCsr({EngineHelpers::mapCcsIndexToEngineType(ccsIndex), EngineUsage::highPriority}, std::nullopt);
            ASSERT_NE(nullptr, engine);
            hpEngines.push_back(engine);
            hpCounter++;

            if (contextId < secondaryEngines.highPriorityEnginesTotal) {
                EXPECT_EQ(&secondaryEngines.engines[regularContextCount + hpCounter - 1], engine);
                EXPECT_TRUE(secondaryEngines.engines[regularContextCount + hpCounter - 1].osContext->isHighPriority());
            } else if (contextId >= secondaryEngines.highPriorityEnginesTotal) {

                if (hpCounter <= maxHpContextCount) {
                    EXPECT_EQ(&secondaryEngines.engines[npCounter], engine);
                    EXPECT_TRUE(secondaryEngines.engines[npCounter].osContext->isHighPriority());
                    npCounter++;
                } else {
                    EXPECT_EQ(hpEngines[hpCounter - 1 % maxHpContextCount], engine);
                    EXPECT_TRUE(hpEngines[hpCounter - 1 % maxHpContextCount]->osContext->isHighPriority());
                }
            }
        }
    }
}

HWTEST_F(DeviceTests, givenDeviceWithCCSEngineAndAggregatedProcessesWhenDeviceIsCreatedThenNumberOfSecondaryEnginesIsLimited) {
    if (defaultHwInfo->capabilityTable.defaultEngineType != aub_stream::EngineType::ENGINE_CCS) {
        GTEST_SKIP();
    }
    DebugManagerStateRestore dbgRestorer;
    debugManager.flags.ExperimentalUseSecondaryContextForInternalEngine.set(0);

    HardwareInfo hwInfo = *defaultHwInfo;
    hwInfo.featureTable.flags.ftrCCSNode = true;
    hwInfo.featureTable.ftrBcsInfo = 0;
    hwInfo.capabilityTable.defaultEngineType = aub_stream::ENGINE_CCS;
    hwInfo.gtSystemInfo.CCSInfo.NumberOfCCSEnabled = 2;

    const auto numProcesses = 4u;
    auto executionEnvironment = new MockExecutionEnvironment(&hwInfo, false, 1);
    executionEnvironment->incRefInternal();
    auto osInterface = new MockOsInterface();
    auto driverModelMock = std::make_unique<MockDriverModel>();
    osInterface->setDriverModel(std::move(driverModelMock));

    executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(osInterface);
    osInterface->numberOfProcesses = numProcesses;

    uint32_t testedContextGroupSizes[] = {10, 22};
    uint32_t expectedRegularCounts[] = {1u, 3u};
    uint32_t expectedHpCounts[] = {1u, 2u};

    for (uint32_t contextGroupSizeIndex = 0; contextGroupSizeIndex < 2; contextGroupSizeIndex++) {
        debugManager.flags.ContextGroupSize.set(testedContextGroupSizes[contextGroupSizeIndex]);

        auto device = std::unique_ptr<MockDevice>(MockDevice::createWithExecutionEnvironment<MockDevice>(&hwInfo, executionEnvironment, 0));
        auto &engineGroups = device->getRegularEngineGroups();

        auto engineGroupType = EngineGroupType::compute;
        size_t computeEnginesCount = 0;
        for (const auto &engine : engineGroups) {
            if (engine.engineGroupType == engineGroupType) {
                computeEnginesCount = engine.engines.size();
            }
        }

        ASSERT_EQ(computeEnginesCount, device->secondaryEngines.size());
        ASSERT_EQ(testedContextGroupSizes[contextGroupSizeIndex] / numProcesses, device->secondaryEngines[aub_stream::EngineType::ENGINE_CCS].engines.size());

        auto defaultEngine = device->getDefaultEngine();
        EXPECT_EQ(defaultEngine.commandStreamReceiver, device->secondaryEngines[aub_stream::EngineType::ENGINE_CCS].engines[0].commandStreamReceiver);

        const uint32_t regularContextCount = expectedRegularCounts[contextGroupSizeIndex];
        const uint32_t hpContextCount = expectedHpCounts[contextGroupSizeIndex];

        for (uint32_t ccsIndex = 0; ccsIndex < computeEnginesCount; ccsIndex++) {
            auto &secondaryEngines = device->secondaryEngines[EngineHelpers::mapCcsIndexToEngineType(ccsIndex)];

            EXPECT_TRUE(secondaryEngines.engines[0].osContext->isPartOfContextGroup());
            EXPECT_EQ(nullptr, secondaryEngines.engines[0].osContext->getPrimaryContext());

            for (size_t i = 1; i < device->secondaryEngines[aub_stream::EngineType::ENGINE_CCS].engines.size(); i++) {
                EXPECT_EQ(secondaryEngines.engines[0].osContext, secondaryEngines.engines[i].osContext->getPrimaryContext());
                EXPECT_TRUE(secondaryEngines.engines[i].osContext->isPartOfContextGroup());
            }

            EXPECT_EQ(regularContextCount, secondaryEngines.regularEnginesTotal);
            EXPECT_EQ(hpContextCount, secondaryEngines.highPriorityEnginesTotal);

            for (size_t contextId = 0; contextId < regularContextCount + 1; contextId++) {
                auto engine = device->getSecondaryEngineCsr({EngineHelpers::mapCcsIndexToEngineType(ccsIndex), EngineUsage::regular}, std::nullopt);
                ASSERT_NE(nullptr, engine);

                if (contextId == regularContextCount) {
                    auto lowestTaskCountInPool = engine->commandStreamReceiver->peekTaskCount();
                    for (auto poolIndex : secondaryEngines.npIndices) {
                        lowestTaskCountInPool = std::min(lowestTaskCountInPool, secondaryEngines.engines[poolIndex].commandStreamReceiver->peekTaskCount());
                    }
                    EXPECT_EQ(lowestTaskCountInPool, engine->commandStreamReceiver->peekTaskCount());
                    EXPECT_EQ(0u, engine->commandStreamReceiver->getOutstandingWorkCount());
                }
            }

            for (size_t contextId = 0; contextId < hpContextCount; contextId++) {
                auto engine = device->getSecondaryEngineCsr({EngineHelpers::mapCcsIndexToEngineType(ccsIndex), EngineUsage::highPriority}, std::nullopt);
                ASSERT_NE(nullptr, engine);

                EXPECT_EQ(contextId + 1, secondaryEngines.highPriorityCounter.load());
                if (contextId == testedContextGroupSizes[contextGroupSizeIndex] - regularContextCount) {
                    EXPECT_EQ(&secondaryEngines.engines[regularContextCount], engine);
                }
            }
        }
        auto memoryManager = static_cast<MockMemoryManager *>(executionEnvironment->memoryManager.get());
        EXPECT_GT(memoryManager->maxOsContextCount, memoryManager->latestContextId);
        executionEnvironment->memoryManager->reInitLatestContextId();
    }
    executionEnvironment->decRefInternal();
}

HWTEST_F(DeviceTests, givenRootDeviceAndAggregatedProcessesWhenDeviceIsCreatedThenSecondaryEnginesCountIsLimited) {
    if (defaultHwInfo->capabilityTable.defaultEngineType != aub_stream::EngineType::ENGINE_CCS) {
        GTEST_SKIP();
    }
    DebugManagerStateRestore dbgRestorer;
    const uint32_t contextGroupSize = 12;
    debugManager.flags.ContextGroupSize.set(contextGroupSize);
    debugManager.flags.CreateMultipleSubDevices.set(2);

    HardwareInfo hwInfo = *defaultHwInfo;
    hwInfo.featureTable.flags.ftrCCSNode = true;
    hwInfo.featureTable.ftrBcsInfo = 0;
    hwInfo.capabilityTable.defaultEngineType = aub_stream::ENGINE_CCS;
    hwInfo.gtSystemInfo.CCSInfo.NumberOfCCSEnabled = 1;

    const auto numProcesses = 4u;
    bool singleDeviceMode[] = {false, true};

    for (auto &exposeDeviceMode : singleDeviceMode) {
        auto executionEnvironment = MockDevice::prepareExecutionEnvironment(&hwInfo, 0);
        auto osInterface = new MockOsInterface();
        auto driverModelMock = std::make_unique<MockDriverModel>();
        osInterface->setDriverModel(std::move(driverModelMock));
        executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(osInterface);
        osInterface->numberOfProcesses = numProcesses;

        if (exposeDeviceMode) {
            executionEnvironment->rootDeviceEnvironments[0]->setExposeSingleDeviceMode(true);
        }

        auto device = std::unique_ptr<MockDevice>(MockDevice::createWithExecutionEnvironment<MockDevice>(&hwInfo, executionEnvironment, 0));
        auto &secondaryEngines = device->secondaryEngines[aub_stream::EngineType::ENGINE_CCS];

        ASSERT_EQ(3u, device->secondaryEngines[aub_stream::EngineType::ENGINE_CCS].engines.size());
        EXPECT_EQ(2u, secondaryEngines.regularEnginesTotal);
        EXPECT_EQ(1u, secondaryEngines.highPriorityEnginesTotal);
    }
}

HWTEST_F(DeviceTests, givenDebugFlagSetWhenCreatingSecondaryEnginesThenCreateCorrectNumberOfHighPriorityContexts) {
    DebugManagerStateRestore dbgRestorer;
    constexpr uint32_t contextGroupSize = 16;
    constexpr uint32_t numHighPriorityContexts = 6;
    debugManager.flags.ContextGroupSize.set(contextGroupSize);
    debugManager.flags.OverrideNumHighPriorityContexts.set(numHighPriorityContexts);

    HardwareInfo hwInfo = *defaultHwInfo;
    hwInfo.featureTable.flags.ftrCCSNode = true;
    hwInfo.featureTable.ftrBcsInfo = 0;
    hwInfo.capabilityTable.defaultEngineType = aub_stream::ENGINE_CCS;
    hwInfo.gtSystemInfo.CCSInfo.NumberOfCCSEnabled = 1;

    {
        auto device = std::unique_ptr<MockDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(&hwInfo));
        auto &engineGroups = device->getRegularEngineGroups();

        auto engineGroupType = EngineGroupType::compute;
        size_t computeEnginesCount = 0;
        for (const auto &engine : engineGroups) {
            if (engine.engineGroupType == engineGroupType) {
                computeEnginesCount = engine.engines.size();
            }
        }

        if (computeEnginesCount == 0) {
            GTEST_SKIP();
        }

        ASSERT_EQ(computeEnginesCount, device->secondaryEngines.size());
        ASSERT_EQ(contextGroupSize, device->secondaryEngines[aub_stream::EngineType::ENGINE_CCS].engines.size());

        constexpr uint32_t regularContextCount = contextGroupSize - numHighPriorityContexts;

        auto &secondaryEngines = device->secondaryEngines[EngineHelpers::mapCcsIndexToEngineType(0)];

        EXPECT_EQ(regularContextCount, secondaryEngines.regularEnginesTotal);
        EXPECT_EQ(contextGroupSize - regularContextCount, secondaryEngines.highPriorityEnginesTotal);
    }
    {
        debugManager.flags.OverrideNumHighPriorityContexts.set(0);
        auto device = std::unique_ptr<MockDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(&hwInfo));

        ASSERT_EQ(contextGroupSize, device->secondaryEngines[aub_stream::EngineType::ENGINE_CCS].engines.size());

        auto &secondaryEngines = device->secondaryEngines[EngineHelpers::mapCcsIndexToEngineType(0)];

        EXPECT_EQ(nullptr, secondaryEngines.getEngine(EngineUsage::highPriority, HwQueuePriority{0}));
    }
    {
        debugManager.flags.OverrideNumHighPriorityContexts.set(contextGroupSize);
        auto device = std::unique_ptr<MockDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(&hwInfo));

        ASSERT_EQ(contextGroupSize, device->secondaryEngines[aub_stream::EngineType::ENGINE_CCS].engines.size());

        auto &secondaryEngines = device->secondaryEngines[EngineHelpers::mapCcsIndexToEngineType(0)];

        EXPECT_EQ(nullptr, secondaryEngines.getEngine(EngineUsage::regular, HwQueuePriority{0}));
    }
}

HWTEST_F(DeviceTests, givenPriorityLevelWhenGetSecondaryEnginesThenPriorityLevelIsSetInOsContext) {
    if (defaultHwInfo->capabilityTable.defaultEngineType != aub_stream::EngineType::ENGINE_CCS) {
        GTEST_SKIP();
    }
    DebugManagerStateRestore dbgRestorer;
    constexpr uint32_t contextGroupSize = 16;
    debugManager.flags.ContextGroupSize.set(contextGroupSize);
    debugManager.flags.PrintSecondaryContextEngineInfo.set(1);

    HardwareInfo hwInfo = *defaultHwInfo;
    hwInfo.featureTable.flags.ftrCCSNode = true;
    StreamCapture capture;
    auto device = std::unique_ptr<MockDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(&hwInfo));

    ASSERT_EQ(contextGroupSize, device->secondaryEngines[aub_stream::EngineType::ENGINE_CCS].engines.size());

    auto &secondaryEngines = device->secondaryEngines[EngineHelpers::mapCcsIndexToEngineType(0)];

    capture.captureStdout();
    auto &gfxCoreHelper = device->getRootDeviceEnvironment().getHelper<GfxCoreHelper>();
    auto hwPriority = gfxCoreHelper.getHwQueuePriority(getLowestQueuePriorityLevel(gfxCoreHelper));

    auto engineControl = secondaryEngines.getEngine(EngineUsage::regular, hwPriority);
    auto capturedStdout = capture.getCapturedStdout();

    std::stringstream expectedContextEngineInfo;
    expectedContextEngineInfo << "SecondaryContexts::getEngine-> engineType: CCS engineUsage: Regular index: 0 osContextId: " << engineControl->osContext->getContextId() << " osContext->hwPriority: " << static_cast<uint32_t>(hwPriority);

    EXPECT_NE(nullptr, engineControl);
    EXPECT_TRUE(hasSubstr(capturedStdout, expectedContextEngineInfo.str().c_str())) << capturedStdout;
    EXPECT_TRUE(engineControl->osContext->hasHwPriority());
    EXPECT_EQ(hwPriority, engineControl->osContext->getHwPriority());
}

HWTEST_F(DeviceTests, givenNulloptPriorityLevelWhenGetSecondaryEnginesThenPriorityLevelIsNotOverrideInOsContext) {
    if (defaultHwInfo->capabilityTable.defaultEngineType != aub_stream::EngineType::ENGINE_CCS) {
        GTEST_SKIP();
    }
    DebugManagerStateRestore dbgRestorer;
    debugManager.flags.ExperimentalUseSecondaryContextForInternalEngine.set(0);
    constexpr uint32_t contextGroupSize = 16;
    debugManager.flags.ContextGroupSize.set(contextGroupSize);
    debugManager.flags.PrintSecondaryContextEngineInfo.set(1);

    HardwareInfo hwInfo = *defaultHwInfo;
    hwInfo.featureTable.flags.ftrCCSNode = true;

    std::stringstream expectedContextEngineInfoForPrimary;
    std::stringstream expectedContextEngineInfo;

    auto device = std::unique_ptr<MockDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(&hwInfo));

    auto &gfxCoreHelper = device->getRootDeviceEnvironment().getHelper<GfxCoreHelper>();
    StreamCapture capture;
    auto hwPriority = gfxCoreHelper.getHwQueuePriority(getLowestQueuePriorityLevel(gfxCoreHelper));

    ASSERT_EQ(contextGroupSize, device->secondaryEngines[aub_stream::EngineType::ENGINE_CCS].engines.size());

    auto &secondaryEngines = device->secondaryEngines[EngineHelpers::mapCcsIndexToEngineType(0)];

    capture.captureStdout();
    // primary context
    auto engineControl = secondaryEngines.getEngine(EngineUsage::regular, std::nullopt);
    auto capturedStdout = capture.getCapturedStdout();
    expectedContextEngineInfoForPrimary << "SecondaryContexts::getEngine-> engineType: CCS engineUsage: Regular index: 0 osContextId: " << engineControl->osContext->getContextId() << " osContext->hwPriority: " << static_cast<uint32_t>(hwPriority);

    EXPECT_NE(nullptr, engineControl);
    EXPECT_TRUE(hasSubstr(capturedStdout, expectedContextEngineInfoForPrimary.str().c_str())) << capturedStdout;
    EXPECT_TRUE(engineControl->osContext->hasHwPriority());
    EXPECT_EQ(hwPriority, engineControl->osContext->getHwPriority());

    // second context
    capture.captureStdout();
    engineControl = secondaryEngines.getEngine(EngineUsage::regular, std::nullopt);
    capturedStdout = capture.getCapturedStdout();
    expectedContextEngineInfo << "SecondaryContexts::getEngine-> engineType: CCS engineUsage: Regular index: 1 osContextId: " << engineControl->osContext->getContextId() << " osContext->hwPriority: std::nullopt";

    EXPECT_NE(nullptr, engineControl);
    EXPECT_TRUE(hasSubstr(capturedStdout, expectedContextEngineInfo.str().c_str())) << capturedStdout;
    EXPECT_FALSE(engineControl->osContext->hasHwPriority());
}

HWTEST_F(DeviceTests, givenReleasedSecondaryContextWhenSelectingEngineThenReuseOnlyAfterLastQueueReleasesMatchingPriority) {
    DebugManagerStateRestore dbgRestorer;
    debugManager.flags.ContextGroupSize.set(8);
    debugManager.flags.OverrideNumHighPriorityContexts.set(2);

    HardwareInfo hwInfo = *defaultHwInfo;
    hwInfo.featureTable.flags.ftrCCSNode = true;
    hwInfo.featureTable.ftrBcsInfo = 0;
    hwInfo.capabilityTable.defaultEngineType = aub_stream::ENGINE_CCS;
    hwInfo.gtSystemInfo.CCSInfo.NumberOfCCSEnabled = 1;

    for (auto usage : {EngineUsage::regular, EngineUsage::highPriority}) {
        auto device = std::unique_ptr<MockDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(&hwInfo));
        auto &contexts = device->secondaryEngines[aub_stream::ENGINE_CCS];

        auto first = contexts.getEngine(usage, std::nullopt);
        ASSERT_NE(nullptr, first);
        auto csr = first->commandStreamReceiver;
        ASSERT_TRUE(csr->initializeResources(device->getPreemptionMode()));
        EXPECT_EQ(1u, csr->getOwningQueueCount());

        csr->retainQueueOwnership();
        EXPECT_EQ(2u, csr->getOwningQueueCount());
        csr->releaseQueueOwnership();

        auto second = contexts.getEngine(usage, std::nullopt);
        ASSERT_NE(nullptr, second);
        EXPECT_NE(first, second);
        EXPECT_EQ(1u, second->commandStreamReceiver->getOwningQueueCount());

        csr->releaseQueueOwnership();
        EXPECT_EQ(0u, csr->getOwningQueueCount());

        auto assignedCount = contexts.assignedContextsCounter.load();
        auto regularCount = contexts.regularCounter.load();
        auto hpCount = contexts.highPriorityCounter.load();
        for (auto i = 0; i < 10; i++) {
            EXPECT_EQ(first, contexts.getEngine(usage, std::nullopt));
            EXPECT_EQ(1u, csr->getOwningQueueCount());
            csr->releaseQueueOwnership();
        }
        EXPECT_EQ(assignedCount, contexts.assignedContextsCounter.load());
        EXPECT_EQ(regularCount, contexts.regularCounter.load());
        EXPECT_EQ(hpCount, contexts.highPriorityCounter.load());

        second->commandStreamReceiver->releaseQueueOwnership();
    }
}

HWTEST_F(DeviceTests, givenUninitializedFreeSecondaryContextWhenSelectingEngineThenDoNotReuseIt) {
    DebugManagerStateRestore dbgRestorer;
    debugManager.flags.ContextGroupSize.set(8);
    debugManager.flags.OverrideNumHighPriorityContexts.set(2);

    HardwareInfo hwInfo = *defaultHwInfo;
    hwInfo.featureTable.flags.ftrCCSNode = true;
    hwInfo.featureTable.ftrBcsInfo = 0;
    hwInfo.capabilityTable.defaultEngineType = aub_stream::ENGINE_CCS;
    hwInfo.gtSystemInfo.CCSInfo.NumberOfCCSEnabled = 1;

    auto device = std::unique_ptr<MockDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(&hwInfo));
    auto &contexts = device->secondaryEngines[aub_stream::ENGINE_CCS];

    auto first = contexts.getEngine(EngineUsage::regular, std::nullopt);
    ASSERT_NE(nullptr, first);
    auto second = contexts.getEngine(EngineUsage::regular, std::nullopt);
    ASSERT_NE(nullptr, second);
    ASSERT_NE(first, second);

    ASSERT_FALSE(second->commandStreamReceiver->isInitialized());
    second->commandStreamReceiver->releaseQueueOwnership();
    first->commandStreamReceiver->releaseQueueOwnership();

    EXPECT_EQ(first, contexts.getEngine(EngineUsage::regular, std::nullopt));
    first->commandStreamReceiver->releaseQueueOwnership();
}

HWTEST_F(DeviceTests, givenPriorityChangeSupportedWhenReusingFreeSecondaryContextThenRequestedPriorityIsProgrammed) {
    DebugManagerStateRestore dbgRestorer;
    debugManager.flags.ContextGroupSize.set(8);
    debugManager.flags.OverrideNumHighPriorityContexts.set(2);

    HardwareInfo hwInfo = *defaultHwInfo;
    hwInfo.featureTable.flags.ftrCCSNode = true;
    hwInfo.featureTable.ftrBcsInfo = 0;
    hwInfo.capabilityTable.defaultEngineType = aub_stream::ENGINE_CCS;
    hwInfo.gtSystemInfo.CCSInfo.NumberOfCCSEnabled = 1;

    auto device = std::unique_ptr<MockDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(&hwInfo));
    auto &contexts = device->secondaryEngines[aub_stream::ENGINE_CCS];

    auto engine = contexts.getEngine(EngineUsage::regular, std::nullopt);
    ASSERT_NE(nullptr, engine);
    ASSERT_TRUE(engine->commandStreamReceiver->initializeResources(device->getPreemptionMode()));

    const bool priorityChangeSupported = engine->osContext->isPriorityChangeSupported();
    const auto defaultPriority = engine->osContext->getDefaultHwPriority();
    engine->commandStreamReceiver->releaseQueueOwnership();

    auto reusedWithPriority = contexts.getEngine(EngineUsage::regular, HwQueuePriority{1});
    ASSERT_NE(nullptr, reusedWithPriority);
    if (priorityChangeSupported) {
        EXPECT_EQ(engine, reusedWithPriority);
        EXPECT_EQ(HwQueuePriority{1}, reusedWithPriority->osContext->getHwPriority());
    } else {
        EXPECT_NE(engine, reusedWithPriority);
    }
    reusedWithPriority->commandStreamReceiver->releaseQueueOwnership();

    if (priorityChangeSupported && defaultPriority.has_value()) {
        auto reusedWithoutPriority = contexts.getEngine(EngineUsage::regular, std::nullopt);
        ASSERT_NE(nullptr, reusedWithoutPriority);
        EXPECT_EQ(engine, reusedWithoutPriority);
        EXPECT_EQ(defaultPriority.value(), reusedWithoutPriority->osContext->getHwPriority());
        reusedWithoutPriority->commandStreamReceiver->releaseQueueOwnership();
    }
}

HWTEST_F(DeviceTests, givenAllSecondaryContextsInUseWhenSelectingEngineThenPreferLeastLoadedAndThenLeastUsed) {
    DebugManagerStateRestore dbgRestorer;
    debugManager.flags.ExperimentalUseSecondaryContextForInternalEngine.set(0);
    debugManager.flags.ContextGroupSize.set(4);
    debugManager.flags.OverrideNumHighPriorityContexts.set(1);

    HardwareInfo hwInfo = *defaultHwInfo;
    hwInfo.featureTable.flags.ftrCCSNode = true;
    hwInfo.featureTable.ftrBcsInfo = 0;
    hwInfo.capabilityTable.defaultEngineType = aub_stream::ENGINE_CCS;
    hwInfo.gtSystemInfo.CCSInfo.NumberOfCCSEnabled = 1;

    auto device = std::unique_ptr<MockDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(&hwInfo));
    auto &contexts = device->secondaryEngines[aub_stream::ENGINE_CCS];
    ASSERT_GT(contexts.regularEnginesTotal, 2u);

    for (uint32_t i = 0; i < contexts.regularEnginesTotal; i++) {
        ASSERT_NE(nullptr, device->getSecondaryEngineCsr({aub_stream::ENGINE_CCS, EngineUsage::regular}, std::nullopt));
    }
    ASSERT_EQ(contexts.regularEnginesTotal, contexts.npIndices.size());

    std::vector<TagAddressType> initialTags;
    std::vector<TaskCountType> initialTaskCounts;
    for (auto index : contexts.npIndices) {
        auto csr = contexts.engines[index].commandStreamReceiver;
        ASSERT_NE(nullptr, csr->getTagAddress());
        initialTags.push_back(static_cast<TagAddressType>(*csr->getTagAddress()));
        initialTaskCounts.push_back(csr->peekTaskCount());
        *csr->getTagAddress() = 0u;
        static_cast<UltCommandStreamReceiver<FamilyType> *>(csr)->taskCount = 8u;
        static_cast<UltCommandStreamReceiver<FamilyType> *>(csr)->latestFlushedTaskCount = 8u;
    }

    auto leastLoadedIndex = contexts.npIndices[1];
    auto leastLoadedCsr = contexts.engines[leastLoadedIndex].commandStreamReceiver;
    *leastLoadedCsr->getTagAddress() = 6u;

    auto selected = contexts.getEngine(EngineUsage::regular, std::nullopt);
    ASSERT_NE(nullptr, selected);
    EXPECT_EQ(&contexts.engines[leastLoadedIndex], selected);
    selected->commandStreamReceiver->releaseQueueOwnership();

    for (auto index : contexts.npIndices) {
        auto csr = contexts.engines[index].commandStreamReceiver;
        *csr->getTagAddress() = 4u;
        static_cast<UltCommandStreamReceiver<FamilyType> *>(csr)->taskCount = 8u;
        static_cast<UltCommandStreamReceiver<FamilyType> *>(csr)->latestFlushedTaskCount = 8u;
    }
    auto leastUsedIndex = contexts.npIndices[2];
    auto leastUsedCsr = contexts.engines[leastUsedIndex].commandStreamReceiver;
    *leastUsedCsr->getTagAddress() = 1u;
    static_cast<UltCommandStreamReceiver<FamilyType> *>(leastUsedCsr)->taskCount = 5u;
    static_cast<UltCommandStreamReceiver<FamilyType> *>(leastUsedCsr)->latestFlushedTaskCount = 5u;

    auto selectedByTaskCount = contexts.getEngine(EngineUsage::regular, std::nullopt);
    ASSERT_NE(nullptr, selectedByTaskCount);
    EXPECT_EQ(&contexts.engines[leastUsedIndex], selectedByTaskCount);
    selectedByTaskCount->commandStreamReceiver->releaseQueueOwnership();

    for (size_t i = 0; i < contexts.npIndices.size(); i++) {
        auto csr = contexts.engines[contexts.npIndices[i]].commandStreamReceiver;
        *csr->getTagAddress() = initialTags[i];
        static_cast<UltCommandStreamReceiver<FamilyType> *>(csr)->taskCount = initialTaskCounts[i];
        static_cast<UltCommandStreamReceiver<FamilyType> *>(csr)->latestFlushedTaskCount = initialTaskCounts[i];
    }
}

HWTEST_F(DeviceTests, givenAllSecondaryContextsInUseWithEqualLoadWhenSelectingEnginesInRowThenContextWithFewestOwningQueuesIsPreferredOverLeastUsed) {
    DebugManagerStateRestore dbgRestorer;
    debugManager.flags.ExperimentalUseSecondaryContextForInternalEngine.set(0);
    debugManager.flags.ContextGroupSize.set(4);
    debugManager.flags.OverrideNumHighPriorityContexts.set(1);

    HardwareInfo hwInfo = *defaultHwInfo;
    hwInfo.featureTable.flags.ftrCCSNode = true;
    hwInfo.featureTable.ftrBcsInfo = 0;
    hwInfo.capabilityTable.defaultEngineType = aub_stream::ENGINE_CCS;
    hwInfo.gtSystemInfo.CCSInfo.NumberOfCCSEnabled = 1;

    auto device = std::unique_ptr<MockDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(&hwInfo));
    auto &contexts = device->secondaryEngines[aub_stream::ENGINE_CCS];
    ASSERT_GT(contexts.regularEnginesTotal, 2u);

    for (uint32_t i = 0; i < contexts.regularEnginesTotal; i++) {
        ASSERT_NE(nullptr, device->getSecondaryEngineCsr({aub_stream::ENGINE_CCS, EngineUsage::regular}, std::nullopt));
    }
    ASSERT_EQ(contexts.regularEnginesTotal, contexts.npIndices.size());

    std::vector<TagAddressType> initialTags;
    std::vector<TaskCountType> initialTaskCounts;
    for (size_t i = 0; i < contexts.npIndices.size(); i++) {
        auto csr = static_cast<UltCommandStreamReceiver<FamilyType> *>(contexts.engines[contexts.npIndices[i]].commandStreamReceiver);
        ASSERT_NE(nullptr, csr->getTagAddress());
        ASSERT_EQ(1u, csr->getOwningQueueCount());
        initialTags.push_back(static_cast<TagAddressType>(*csr->getTagAddress()));
        initialTaskCounts.push_back(csr->peekTaskCount());
        const auto leastUsedFirstTaskCount = static_cast<TaskCountType>(10u + i);
        *csr->getTagAddress() = static_cast<TagAddressType>(leastUsedFirstTaskCount);
        csr->taskCount = leastUsedFirstTaskCount;
        csr->latestFlushedTaskCount = leastUsedFirstTaskCount;
    }

    std::vector<EngineControl *> selectedEngines;
    for (size_t i = 0; i < contexts.npIndices.size(); i++) {
        auto selected = contexts.getEngine(EngineUsage::regular, std::nullopt);
        ASSERT_NE(nullptr, selected);
        EXPECT_EQ(&contexts.engines[contexts.npIndices[i]], selected);
        EXPECT_EQ(2u, selected->commandStreamReceiver->getOwningQueueCount());
        selectedEngines.push_back(selected);
    }

    for (auto selected : selectedEngines) {
        selected->commandStreamReceiver->releaseQueueOwnership();
    }

    for (size_t i = 0; i < contexts.npIndices.size(); i++) {
        auto csr = static_cast<UltCommandStreamReceiver<FamilyType> *>(contexts.engines[contexts.npIndices[i]].commandStreamReceiver);
        *csr->getTagAddress() = initialTags[i];
        csr->taskCount = initialTaskCounts[i];
        csr->latestFlushedTaskCount = initialTaskCounts[i];
    }
}

HWTEST_F(DeviceTests, givenAllSecondaryContextsInUseAndNoContextWithRequestedPriorityWhenSelectingEngineWithoutSharedContextPriorityOverrideThenNoEngineIsReturned) {
    DebugManagerStateRestore dbgRestorer;
    debugManager.flags.ExperimentalUseSecondaryContextForInternalEngine.set(0);
    debugManager.flags.ContextGroupSize.set(4);
    debugManager.flags.OverrideNumHighPriorityContexts.set(1);

    HardwareInfo hwInfo = *defaultHwInfo;
    hwInfo.featureTable.flags.ftrCCSNode = true;
    hwInfo.featureTable.ftrBcsInfo = 0;
    hwInfo.capabilityTable.defaultEngineType = aub_stream::ENGINE_CCS;
    hwInfo.gtSystemInfo.CCSInfo.NumberOfCCSEnabled = 1;

    auto device = std::unique_ptr<MockDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(&hwInfo));
    auto &contexts = device->secondaryEngines[aub_stream::ENGINE_CCS];
    ASSERT_GT(contexts.regularEnginesTotal, 1u);
    ASSERT_EQ(1u, contexts.highPriorityEnginesTotal);

    ASSERT_NE(nullptr, device->getSecondaryEngineCsr({aub_stream::ENGINE_CCS, EngineUsage::highPriority}, std::nullopt));
    for (uint32_t i = 0; i < contexts.regularEnginesTotal; i++) {
        ASSERT_NE(nullptr, device->getSecondaryEngineCsr({aub_stream::ENGINE_CCS, EngineUsage::regular}, std::nullopt));
    }
    ASSERT_EQ(contexts.regularEnginesTotal, contexts.npIndices.size());
    ASSERT_EQ(contexts.highPriorityEnginesTotal, contexts.hpIndices.size());

    constexpr HwQueuePriority assignedPriority{2};
    constexpr HwQueuePriority unavailablePriority{1000};
    for (auto &engine : contexts.engines) {
        engine.osContext->overrideHwPriority(assignedPriority);
        ASSERT_FALSE(engine.osContext->isPriorityChangeSupported());
    }
    ASSERT_FALSE(contexts.selectLeastLoadedIndex(contexts.npIndices, unavailablePriority, false, 0u).has_value());
    ASSERT_FALSE(contexts.selectLeastLoadedIndex(contexts.hpIndices, unavailablePriority, false, 0u).has_value());

    std::vector<uint32_t> owningQueueCounts;
    for (auto &engine : contexts.engines) {
        owningQueueCounts.push_back(engine.commandStreamReceiver->getOwningQueueCount());
    }

    for (auto usage : {EngineUsage::regular, EngineUsage::highPriority}) {
        EXPECT_EQ(nullptr, contexts.getEngineWithoutSharedContextPriorityOverride(usage, unavailablePriority));
        EXPECT_EQ(nullptr, device->getSecondaryEngineCsrWithoutSharedContextPriorityOverride({aub_stream::ENGINE_CCS, usage}, unavailablePriority));
        for (size_t i = 0; i < contexts.engines.size(); i++) {
            EXPECT_EQ(owningQueueCounts[i], contexts.engines[i].commandStreamReceiver->getOwningQueueCount());
        }

        auto fallbackEngine = contexts.getEngine(usage, unavailablePriority);
        ASSERT_NE(nullptr, fallbackEngine);
        fallbackEngine->commandStreamReceiver->releaseQueueOwnership();

        const auto &poolIndices = (usage == EngineUsage::highPriority) ? contexts.hpIndices : contexts.npIndices;
        const auto poolPriority = contexts.engines[poolIndices[0]].osContext->getHwPriority();
        auto matchingEngine = contexts.getEngineWithoutSharedContextPriorityOverride(usage, poolPriority);
        ASSERT_NE(nullptr, matchingEngine);
        EXPECT_EQ(poolPriority, matchingEngine->osContext->getHwPriority());
        matchingEngine->commandStreamReceiver->releaseQueueOwnership();
    }
}

HWTEST_F(DeviceTests, givenOwnedContextsWithDifferentPrioritiesWhenSelectingLeastLoadedOwnedContextThenMatchingPriorityIsPreferredOverLowerLoad) {
    struct PriorityChangeOsContext : OsContext {
        using OsContext::OsContext;
        bool isPriorityChangeSupported() const override { return true; }
    };

    DebugManagerStateRestore dbgRestorer;
    debugManager.flags.ContextGroupSize.set(4);
    debugManager.flags.OverrideNumHighPriorityContexts.set(1);

    HardwareInfo hwInfo = *defaultHwInfo;
    hwInfo.featureTable.flags.ftrCCSNode = true;
    hwInfo.featureTable.ftrBcsInfo = 0;
    hwInfo.capabilityTable.defaultEngineType = aub_stream::ENGINE_CCS;
    hwInfo.gtSystemInfo.CCSInfo.NumberOfCCSEnabled = 1;

    auto device = std::unique_ptr<MockDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(&hwInfo));
    auto &contexts = device->secondaryEngines[aub_stream::ENGINE_CCS];
    ASSERT_GE(contexts.engines.size(), 2u);

    constexpr HwQueuePriority requestedPriority{1};
    constexpr HwQueuePriority otherPriority{2};
    const EngineDescriptor engineDescriptor({aub_stream::ENGINE_CCS, EngineUsage::regular}, device->getDeviceBitfield(), PreemptionMode::Disabled, false);
    PriorityChangeOsContext matchingPriorityContext(0, 0, engineDescriptor);
    PriorityChangeOsContext otherPriorityContext(0, 0, engineDescriptor);
    matchingPriorityContext.overrideHwPriority(requestedPriority);
    otherPriorityContext.overrideHwPriority(otherPriority);

    for (uint32_t engineIndex = 0; engineIndex < 2; engineIndex++) {
        auto commandStreamReceiver = contexts.engines[engineIndex].commandStreamReceiver;
        if (commandStreamReceiver->getTagAllocation() == nullptr) {
            ASSERT_TRUE(commandStreamReceiver->initializeTagAllocation());
        }
    }

    auto originalMatchingOsContext = contexts.engines[0].osContext;
    auto originalOtherOsContext = contexts.engines[1].osContext;
    contexts.engines[0].osContext = &matchingPriorityContext;
    contexts.engines[1].osContext = &otherPriorityContext;

    auto matchingCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(contexts.engines[0].commandStreamReceiver);
    auto otherCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(contexts.engines[1].commandStreamReceiver);
    const auto matchingTag = *matchingCsr->getTagAddress();
    const auto otherTag = *otherCsr->getTagAddress();
    *matchingCsr->getTagAddress() = 0u;
    matchingCsr->latestFlushedTaskCount = 3u;
    *otherCsr->getTagAddress() = 0u;
    otherCsr->latestFlushedTaskCount = 1u;

    const std::vector<int32_t> candidates = {0, 1};
    EXPECT_EQ(0, contexts.selectLeastLoadedIndex(candidates, requestedPriority, false, 0u));

    constexpr HwQueuePriority unusedPriority{3};
    EXPECT_EQ(1, contexts.selectLeastLoadedIndex(candidates, unusedPriority, false, 0u));

    contexts.engines[0].osContext = originalMatchingOsContext;
    contexts.engines[1].osContext = originalOtherOsContext;
    *matchingCsr->getTagAddress() = matchingTag;
    *otherCsr->getTagAddress() = otherTag;
    matchingCsr->latestFlushedTaskCount = 0u;
    otherCsr->latestFlushedTaskCount = 0u;
}

HWTEST_F(DeviceTests, givenNonDefaultPriorityLevelWhenGetEngineThenReturnNotPrimaryEngine) {
    DebugManagerStateRestore dbgRestorer;

    debugManager.flags.ContextGroupSize.set(6);

    HardwareInfo hwInfo = *defaultHwInfo;
    hwInfo.featureTable.flags.ftrCCSNode = true;
    hwInfo.featureTable.ftrBcsInfo = 0;
    hwInfo.capabilityTable.defaultEngineType = aub_stream::ENGINE_CCS;
    hwInfo.gtSystemInfo.CCSInfo.NumberOfCCSEnabled = 1;
    auto nonDefaultHwPriority = HwQueuePriority{1};
    {
        auto device = std::unique_ptr<MockDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(&hwInfo));
        auto &secondaryEngines = device->secondaryEngines[EngineHelpers::mapCcsIndexToEngineType(0)];
        auto engine = secondaryEngines.getEngine(EngineUsage::regular, std::nullopt);
        EXPECT_TRUE(engine->osContext->getIsPrimaryEngine());
        EXPECT_NE(nonDefaultHwPriority, engine->osContext->getHwPriority());
    }
    {
        auto device = std::unique_ptr<MockDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(&hwInfo));
        auto &secondaryEngines = device->secondaryEngines[EngineHelpers::mapCcsIndexToEngineType(0)];
        EXPECT_FALSE(secondaryEngines.getEngine(EngineUsage::regular, nonDefaultHwPriority)->osContext->getIsPrimaryEngine());
    }
}

HWTEST_F(DeviceTests, givenContextGroupEnabledWhenGettingSecondaryEngineThenResourcesAndContextAreInitialized) {

    HardwareInfo hwInfo = *defaultHwInfo;
    if (hwInfo.capabilityTable.defaultEngineType != aub_stream::EngineType::ENGINE_CCS) {
        GTEST_SKIP();
    }

    DebugManagerStateRestore dbgRestorer;
    debugManager.flags.ExperimentalUseSecondaryContextForInternalEngine.set(0);
    debugManager.flags.ContextGroupSize.set(5);

    hwInfo.featureTable.flags.ftrCCSNode = true;
    hwInfo.capabilityTable.defaultEngineType = aub_stream::ENGINE_CCS;
    hwInfo.gtSystemInfo.CCSInfo.NumberOfCCSEnabled = 1;
    hwInfo.capabilityTable.defaultPreemptionMode = PreemptionMode::MidThread;

    auto device = std::unique_ptr<MockDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(&hwInfo));
    const auto &gfxCoreHelper = device->getRootDeviceEnvironment().getHelper<GfxCoreHelper>();

    const auto ccsIndex = 0;

    auto &secondaryEngines = device->secondaryEngines[EngineHelpers::mapCcsIndexToEngineType(ccsIndex)];

    auto secondaryEnginesCount = secondaryEngines.engines.size();
    ASSERT_EQ(5u, secondaryEnginesCount);

    EXPECT_TRUE(secondaryEngines.engines[0].commandStreamReceiver->isInitialized());
    EXPECT_EQ(1u, secondaryEngines.engines[0].commandStreamReceiver->peekLatestSentTaskCount());

    auto primaryCsr = secondaryEngines.engines[0].commandStreamReceiver;
    for (uint32_t secondaryIndex = 1; secondaryIndex < secondaryEnginesCount; secondaryIndex++) {

        EXPECT_FALSE(secondaryEngines.engines[secondaryIndex].osContext->isInitialized());
        EXPECT_FALSE(secondaryEngines.engines[secondaryIndex].commandStreamReceiver->isInitialized());

        EXPECT_EQ(nullptr, secondaryEngines.engines[secondaryIndex].commandStreamReceiver->getTagAllocation());
        EXPECT_EQ(primaryCsr->getGlobalFenceAllocation(), secondaryEngines.engines[secondaryIndex].commandStreamReceiver->getGlobalFenceAllocation());
        if (device->getPreemptionMode() == PreemptionMode::MidThread) {
            EXPECT_EQ(primaryCsr->getPreemptionAllocation(), secondaryEngines.engines[secondaryIndex].commandStreamReceiver->getPreemptionAllocation());
        }

        device->getSecondaryEngineCsr({EngineHelpers::mapCcsIndexToEngineType(ccsIndex), EngineUsage::regular}, std::nullopt);
    }

    for (uint32_t i = 0; i < secondaryEngines.highPriorityEnginesTotal; i++) {
        device->getSecondaryEngineCsr({EngineHelpers::mapCcsIndexToEngineType(ccsIndex), EngineUsage::highPriority}, std::nullopt);
    }

    for (uint32_t secondaryIndex = 0; secondaryIndex < secondaryEnginesCount; secondaryIndex++) {

        EXPECT_TRUE(secondaryEngines.engines[secondaryIndex].osContext->isInitialized());
        EXPECT_TRUE(secondaryEngines.engines[secondaryIndex].commandStreamReceiver->isInitialized());

        EXPECT_NE(nullptr, secondaryEngines.engines[secondaryIndex].commandStreamReceiver->getTagAllocation());

        if (gfxCoreHelper.isFenceAllocationRequired(hwInfo, device->getRootDeviceEnvironment().getHelper<ProductHelper>())) {
            EXPECT_NE(nullptr, secondaryEngines.engines[secondaryIndex].commandStreamReceiver->getGlobalFenceAllocation());
        }
        if (device->getPreemptionMode() == PreemptionMode::MidThread) {
            EXPECT_NE(nullptr, secondaryEngines.engines[secondaryIndex].commandStreamReceiver->getPreemptionAllocation());
        }
    }
}

HWTEST_F(DeviceTests, givenContextGroupEnabledWhenDeviceIsDestroyedThenSecondaryContextsAreReleased) {

    HardwareInfo hwInfo = *defaultHwInfo;
    if (hwInfo.capabilityTable.defaultEngineType != aub_stream::EngineType::ENGINE_CCS) {
        GTEST_SKIP();
    }

    DebugManagerStateRestore dbgRestorer;
    debugManager.flags.ContextGroupSize.set(5);

    hwInfo.featureTable.flags.ftrCCSNode = true;
    hwInfo.capabilityTable.defaultEngineType = aub_stream::ENGINE_CCS;
    hwInfo.gtSystemInfo.CCSInfo.NumberOfCCSEnabled = 1;

    auto executionEnvironment = NEO::MockDevice::prepareExecutionEnvironment(&hwInfo, 0u);
    executionEnvironment->incRefInternal();
    auto device = std::unique_ptr<MockDevice>(MockDevice::createWithExecutionEnvironment<MockDevice>(&hwInfo, executionEnvironment, 0));
    auto memoryManager = static_cast<MockMemoryManager *>(executionEnvironment->memoryManager.get());

    const auto ccsIndex = 0;
    auto &secondaryEngines = device->secondaryEngines[EngineHelpers::mapCcsIndexToEngineType(ccsIndex)];
    auto secondaryEnginesCount = secondaryEngines.engines.size();
    ASSERT_EQ(5u, secondaryEnginesCount);
    ASSERT_LE(1u, memoryManager->secondaryEngines.size());
    auto expectedSecondaryContextsCount = secondaryEnginesCount - 1;
    for (auto &lowPrioritySecondaryEngines : device->lowPrioritySecondaryEngines) {
        expectedSecondaryContextsCount += lowPrioritySecondaryEngines.second.engines.size() - 1;
    }
    EXPECT_EQ(expectedSecondaryContextsCount, memoryManager->secondaryEngines[0].size());

    device.reset(nullptr);

    EXPECT_EQ(0u, memoryManager->secondaryEngines[0].size());
    executionEnvironment->decRefInternal();
}

HWTEST_F(DeviceTests, givenContextGroupEnabledAndAllocationUsedBySeconadryContextWhenDeviceIsDestroyedThenNotCompletedAllocationsAreWaitedOn) {

    HardwareInfo hwInfo = *defaultHwInfo;
    if (hwInfo.capabilityTable.defaultEngineType != aub_stream::EngineType::ENGINE_CCS) {
        GTEST_SKIP();
    }

    DebugManagerStateRestore dbgRestorer;
    debugManager.flags.ContextGroupSize.set(5);

    hwInfo.featureTable.flags.ftrCCSNode = true;
    hwInfo.capabilityTable.defaultEngineType = aub_stream::ENGINE_CCS;
    hwInfo.gtSystemInfo.CCSInfo.NumberOfCCSEnabled = 1;

    auto executionEnvironment = NEO::MockDevice::prepareExecutionEnvironment(&hwInfo, 0u);
    executionEnvironment->incRefInternal();
    auto device = std::unique_ptr<MockDevice>(MockDevice::createWithExecutionEnvironment<MockDevice>(&hwInfo, executionEnvironment, 0));
    auto memoryManager = static_cast<MockMemoryManager *>(executionEnvironment->memoryManager.get());

    EXPECT_TRUE(device->secondaryEngines.contains(aub_stream::ENGINE_CCS));
    auto &secondaryEngines = device->secondaryEngines[aub_stream::ENGINE_CCS];
    auto secondaryEnginesCount = secondaryEngines.engines.size();
    ASSERT_EQ(5u, secondaryEnginesCount);

    auto engine = device->getSecondaryEngineCsr({aub_stream::ENGINE_CCS, EngineUsage::regular}, std::nullopt);
    ASSERT_NE(nullptr, engine);
    auto csr = engine->commandStreamReceiver;
    auto engine2 = device->getSecondaryEngineCsr({aub_stream::ENGINE_CCS, EngineUsage::regular}, std::nullopt);
    ASSERT_NE(nullptr, engine2);
    auto csr2 = engine2->commandStreamReceiver;
    ASSERT_NE(csr, csr2);
    auto tagAddress = csr->getTagAddress();
    auto tagAddress2 = csr2->getTagAddress();

    EXPECT_NE(csr->getOsContext().getContextId(), csr2->getOsContext().getContextId());
    EXPECT_NE(tagAddress, tagAddress2);

    auto usedAllocationAndNotGpuCompleted = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr->getRootDeviceIndex(), MemoryConstants::pageSize});
    usedAllocationAndNotGpuCompleted->updateTaskCount(*tagAddress + 1, csr->getOsContext().getContextId());

    auto usedAllocationAndNotGpuCompleted2 = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr->getRootDeviceIndex(), MemoryConstants::pageSize});
    usedAllocationAndNotGpuCompleted2->updateTaskCount(*tagAddress2 + 1, csr2->getOsContext().getContextId());

    memoryManager->checkGpuUsageAndDestroyGraphicsAllocations(usedAllocationAndNotGpuCompleted);
    memoryManager->checkGpuUsageAndDestroyGraphicsAllocations(usedAllocationAndNotGpuCompleted2);
    EXPECT_TRUE(csr->getTemporaryAllocations().peekIsEmpty());
    EXPECT_FALSE(csr->getDeferredAllocations().peekIsEmpty());
    EXPECT_EQ(MockAllocationsList::whiteboxCast(csr->getDeferredAllocations()).peekFront(), usedAllocationAndNotGpuCompleted);

    usedAllocationAndNotGpuCompleted->updateTaskCount(csr->peekLatestFlushedTaskCount(), csr->getOsContext().getContextId());
    usedAllocationAndNotGpuCompleted2->updateTaskCount(csr2->peekLatestFlushedTaskCount(), csr2->getOsContext().getContextId());

    device.reset(nullptr);

    EXPECT_EQ(0u, memoryManager->secondaryEngines[0].size());
    EXPECT_EQ(0u, memoryManager->allRegisteredEngines[0].size());
    executionEnvironment->decRefInternal();
}

HWTEST_F(DeviceTests, givenCopyEnginesWhenCreatingSecondaryContextsThenUseCopyTypes) {
    HardwareInfo hwInfo = *defaultHwInfo;

    DebugManagerStateRestore dbgRestorer;
    debugManager.flags.ExperimentalUseSecondaryContextForInternalEngine.set(0);
    debugManager.flags.ContextGroupSize.set(5);

    hwInfo.capabilityTable.blitterOperationsSupported = true;
    hwInfo.featureTable.ftrBcsInfo = 0b1111;

    auto executionEnvironment = NEO::MockDevice::prepareExecutionEnvironment(&hwInfo, 0u);
    executionEnvironment->incRefInternal();
    auto device = std::unique_ptr<MockDevice>(MockDevice::createWithExecutionEnvironment<MockDevice>(&hwInfo, executionEnvironment, 0));
    auto &gfxCoreHelper = device->getRootDeviceEnvironment().getHelper<GfxCoreHelper>();

    auto memoryManager = static_cast<MockMemoryManager *>(executionEnvironment->memoryManager.get());

    auto &enabledEngines = gfxCoreHelper.getGpgpuEngineInstances(device->getRootDeviceEnvironment());

    for (auto engineType : {aub_stream::EngineType::ENGINE_BCS, aub_stream::EngineType::ENGINE_BCS1, aub_stream::EngineType::ENGINE_BCS2, aub_stream::EngineType::ENGINE_BCS3}) {
        auto supportedRegular = std::find_if(enabledEngines.begin(), enabledEngines.end(),
                                             [&engineType](const auto &engine) { return (engine.first == engineType) && (engine.second == EngineUsage::regular); }) != enabledEngines.end();
        auto supportedHp = std::find_if(enabledEngines.begin(), enabledEngines.end(),
                                        [&engineType](const auto &engine) { return (engine.first == engineType) && (engine.second == EngineUsage::highPriority); }) != enabledEngines.end();

        if (supportedRegular || supportedHp) {
            auto usage = supportedRegular ? EngineUsage::regular : EngineUsage::highPriority;
            EXPECT_TRUE(device->secondaryEngines.contains(engineType));

            auto expectedEngineCount = 5u;
            if (supportedRegular) {
                gfxCoreHelper.adjustCopyEngineRegularContextCount(device->secondaryEngines[engineType].engines.size(), expectedEngineCount);
            }

            EXPECT_EQ(expectedEngineCount, device->secondaryEngines[engineType].engines.size());

            auto engine = device->getSecondaryEngineCsr({engineType, usage}, std::nullopt);
            ASSERT_NE(nullptr, engine);

            auto csr = engine->commandStreamReceiver;
            auto engine2 = device->getSecondaryEngineCsr({engineType, usage}, std::nullopt);
            ASSERT_NE(nullptr, engine2);

            auto csr2 = engine2->commandStreamReceiver;
            ASSERT_NE(csr, csr2);

            auto tagAddress = csr->getTagAddress();
            auto tagAddress2 = csr2->getTagAddress();

            EXPECT_NE(csr->getOsContext().getContextId(), csr2->getOsContext().getContextId());
            EXPECT_NE(tagAddress, tagAddress2);
        } else {
            EXPECT_FALSE(device->secondaryEngines.contains(engineType));
        }
    }

    device.reset(nullptr);

    EXPECT_EQ(0u, memoryManager->secondaryEngines[0].size());
    EXPECT_EQ(0u, memoryManager->allRegisteredEngines[0].size());

    EXPECT_GT(memoryManager->maxOsContextCount, memoryManager->latestContextId);

    executionEnvironment->decRefInternal();
}

HWTEST_F(DeviceTests, givenDebugFlagSetWhenCreatingSecondaryEnginesThenSkipSelectedEngineTypes) {
    HardwareInfo hwInfo = *defaultHwInfo;
    if (hwInfo.capabilityTable.defaultEngineType != aub_stream::EngineType::ENGINE_CCS) {
        GTEST_SKIP();
    }

    uint32_t computeEngineBit = 1 << static_cast<uint32_t>(aub_stream::EngineType::ENGINE_CCS);

    DebugManagerStateRestore dbgRestorer;
    debugManager.flags.ContextGroupSize.set(5);
    debugManager.flags.SecondaryContextEngineTypeMask.set(~computeEngineBit);

    hwInfo.featureTable.flags.ftrCCSNode = true;
    hwInfo.capabilityTable.defaultEngineType = aub_stream::ENGINE_CCS;
    hwInfo.gtSystemInfo.CCSInfo.NumberOfCCSEnabled = 1;

    auto executionEnvironment = NEO::MockDevice::prepareExecutionEnvironment(&hwInfo, 0u);
    executionEnvironment->incRefInternal();
    auto device = std::unique_ptr<MockDevice>(MockDevice::createWithExecutionEnvironment<MockDevice>(&hwInfo, executionEnvironment, 0));

    EXPECT_FALSE(device->secondaryEngines.contains(aub_stream::ENGINE_CCS));

    executionEnvironment->decRefInternal();
}

HWTEST_F(DeviceTests, givenHpCopyEngineAndDebugFlagSetWhenCreatingSecondaryEnginesThenSkipSelectedEngineTypes) {
    HardwareInfo hwInfo = *defaultHwInfo;

    DebugManagerStateRestore dbgRestorer;
    debugManager.flags.ContextGroupSize.set(5);

    hwInfo.featureTable.flags.ftrCCSNode = true;
    hwInfo.capabilityTable.defaultEngineType = aub_stream::ENGINE_CCS;
    hwInfo.gtSystemInfo.CCSInfo.NumberOfCCSEnabled = 1;
    hwInfo.capabilityTable.blitterOperationsSupported = true;
    hwInfo.featureTable.ftrBcsInfo = 0b111;

    auto executionEnvironment = std::unique_ptr<ExecutionEnvironment>(NEO::MockDevice::prepareExecutionEnvironment(&hwInfo, 0u));
    const auto &gfxCoreHelper = executionEnvironment->rootDeviceEnvironments[0]->getHelper<GfxCoreHelper>();

    auto hpEngine = gfxCoreHelper.getDefaultHpCopyEngine(hwInfo);
    if (hpEngine == aub_stream::EngineType::NUM_ENGINES) {
        GTEST_SKIP();
    }

    auto device = std::unique_ptr<MockDevice>(MockDevice::createWithExecutionEnvironment<MockDevice>(&hwInfo, executionEnvironment.release(), 0));

    EXPECT_NE(nullptr, device->getHpCopyEngine());
    auto secondaryEnginesIt = device->secondaryEngines.find(hpEngine);
    ASSERT_NE(device->secondaryEngines.end(), secondaryEnginesIt);
    for (auto &enginePair : secondaryEnginesIt->second.engines) {
        EXPECT_TRUE(enginePair.osContext->isExclusivelyHpContext());
    }
}

HWTEST_F(DeviceTests, givenHpCopyEngineAndAggregatedProcessCountWhenCreatingSecondaryEnginesThenContextCountIsDividedByProcessCount) {
    HardwareInfo hwInfo = *defaultHwInfo;

    DebugManagerStateRestore dbgRestorer;
    debugManager.flags.ContextGroupSize.set(64);

    hwInfo.featureTable.flags.ftrCCSNode = true;
    hwInfo.capabilityTable.defaultEngineType = aub_stream::ENGINE_CCS;
    hwInfo.gtSystemInfo.CCSInfo.NumberOfCCSEnabled = 1;
    hwInfo.capabilityTable.blitterOperationsSupported = true;
    hwInfo.featureTable.ftrBcsInfo = 0b111;

    // Determine hpEngine type first
    auto executionEnvironment = std::unique_ptr<ExecutionEnvironment>(NEO::MockDevice::prepareExecutionEnvironment(&hwInfo, 0u));
    const auto &gfxCoreHelper = executionEnvironment->rootDeviceEnvironments[0]->getHelper<GfxCoreHelper>();
    auto hpEngine = gfxCoreHelper.getDefaultHpCopyEngine(hwInfo);
    if (hpEngine == aub_stream::EngineType::NUM_ENGINES) {
        GTEST_SKIP();
    }

    // Test single process scenario first
    {
        auto executionEnvironment = NEO::MockDevice::prepareExecutionEnvironment(&hwInfo, 0u);
        auto device = std::unique_ptr<MockDevice>(MockDevice::createWithExecutionEnvironment<MockDevice>(&hwInfo, executionEnvironment, 0));

        EXPECT_NE(nullptr, device->getHpCopyEngine());

        if (auto it = device->secondaryEngines.find(hpEngine); it != device->secondaryEngines.end()) {
            auto &secondaryEngines = it->second;
            auto expectedContextCount = gfxCoreHelper.getContextGroupContextsCount();
            // Without process division, should have full context group count (64 contexts total)
            EXPECT_EQ(expectedContextCount, secondaryEngines.engines.size());
        }
    }

    // Test multi-process scenario with process count division
    {
        auto executionEnvironment = NEO::MockDevice::prepareExecutionEnvironment(&hwInfo, 0u);
        auto osInterface = new MockOsInterface();
        auto driverModelMock = std::make_unique<MockDriverModel>();
        osInterface->setDriverModel(std::move(driverModelMock));
        executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(osInterface);

        const auto numProcesses = 4u;
        osInterface->numberOfProcesses = numProcesses;

        auto device = std::unique_ptr<MockDevice>(MockDevice::createWithExecutionEnvironment<MockDevice>(&hwInfo, executionEnvironment, 0));

        EXPECT_NE(nullptr, device->getHpCopyEngine());

        if (auto it = device->secondaryEngines.find(hpEngine); it != device->secondaryEngines.end()) {
            auto &secondaryEngines = it->second;

            // With process division: max(64/4, 2) = max(16, 2) = 16 contexts total
            const uint32_t expectedContextCount = std::max(gfxCoreHelper.getContextGroupContextsCount() / numProcesses, 2u);
            EXPECT_EQ(expectedContextCount, secondaryEngines.engines.size());
        }
    }
}

TEST_F(DeviceTests, GivenDebuggingEnabledWhenDeviceIsInitializedThenL0DebuggerIsCreated) {
    auto executionEnvironment = MockDevice::prepareExecutionEnvironment(defaultHwInfo.get(), 0u);
    executionEnvironment->setDebuggingMode(NEO::DebuggingMode::online);
    auto device = std::unique_ptr<MockDevice>(MockDevice::createWithExecutionEnvironment<MockDevice>(defaultHwInfo.get(), executionEnvironment, 0u));
    EXPECT_NE(nullptr, device->getL0Debugger());
}

TEST_F(DeviceTests, GivenDebuggingEnabledAndInvalidStateSaveAreaHeaderWhenDeviceIsInitializedThenFailureIsReturned) {
    auto executionEnvironment = MockDevice::prepareExecutionEnvironment(defaultHwInfo.get(), 0u);
    executionEnvironment->setDebuggingMode(NEO::DebuggingMode::online);
    VariableBackup<char> backupStateSaveAreaHeader{MockSipData::mockSipKernel->mockStateSaveAreaHeader.data(), '\0'};
    auto device = std::unique_ptr<MockDevice>(MockDevice::createWithExecutionEnvironment<MockDevice>(defaultHwInfo.get(), executionEnvironment, 0u));
    EXPECT_EQ(nullptr, device);
}

TEST_F(DeviceTests, givenDebuggerRequestedByUserAndNotAvailableWhenDeviceIsInitializedThenDeviceIsNullAndErrorIsPrinted) {
    extern bool forceCreateNullptrDebugger;

    VariableBackup backupForceCreateNullptrDebugger{&forceCreateNullptrDebugger, true};
    DebugManagerStateRestore restorer;

    auto executionEnvironment = MockDevice::prepareExecutionEnvironment(defaultHwInfo.get(), 0u);
    executionEnvironment->setDebuggingMode(NEO::DebuggingMode::online);

    NEO::debugManager.flags.PrintDebugMessages.set(1);
    StreamCapture capture;
    capture.captureStderr();
    auto device = std::unique_ptr<MockDevice>(MockDevice::createWithExecutionEnvironment<MockDevice>(defaultHwInfo.get(), executionEnvironment, 0u));
    auto output = capture.getCapturedStderr();

    EXPECT_EQ(std::string("Debug mode is not enabled in the system.\n"), output);
    EXPECT_EQ(nullptr, device);
}

TEST_F(DeviceTests, givenDebuggingEnabledAndSipExternalLibRequiredButNotAvailableWhenDeviceIsInitializedThenDeviceIsNullAndDebuggerIsReleasedAndErrorIsPrinted) {
    DebugManagerStateRestore restorer;
    debugManager.flags.GetSipBinaryFromExternalLib.set(1);
    debugManager.flags.PrintDebugMessages.set(1);
    VariableBackup<bool> mockSipBackup(&MockSipData::useMockSip, false);
    auto executionEnvironment = MockDevice::prepareExecutionEnvironment(defaultHwInfo.get(), 0u);
    executionEnvironment->setDebuggingMode(NEO::DebuggingMode::online);
    executionEnvironment->rootDeviceEnvironments[0]->sipExternalLibLookupDone = true;
    executionEnvironment->incRefInternal();
    StreamCapture capture;
    capture.captureStderr();

    auto device = std::unique_ptr<MockDevice>(MockDevice::createWithExecutionEnvironment<MockDevice>(defaultHwInfo.get(), executionEnvironment, 0u));

    EXPECT_EQ(std::string("SIP external library is required but not available.\n"), capture.getCapturedStderr());
    EXPECT_EQ(nullptr, device);
    EXPECT_EQ(nullptr, executionEnvironment->rootDeviceEnvironments[0]->debugger);
    executionEnvironment->decRefInternal();
}

TEST_F(DeviceTests, givenDebuggerRequestedByUserWhenDeviceWithSubDevicesCreatedThenInitializeDebuggerOncePerRootDevice) {
    extern size_t createDebuggerCallCount;

    DebugManagerStateRestore dbgRestorer;
    debugManager.flags.DeferStateInitSubmissionToFirstRegularUsage.set(1);

    createDebuggerCallCount = 0;
    auto executionEnvironment = MockDevice::prepareExecutionEnvironment(defaultHwInfo.get(), 0u);
    executionEnvironment->setDebuggingMode(DebuggingMode::online);

    UltDeviceFactory deviceFactory{1, 4, *executionEnvironment};
    EXPECT_EQ(1u, createDebuggerCallCount);
    EXPECT_NE(nullptr, deviceFactory.rootDevices[0]->getL0Debugger());
}

TEST(DeviceWithoutAILTest, givenNoAILWhenCreateDeviceThenDeviceIsCreated) {
    DebugManagerStateRestore dbgRestorer;
    debugManager.flags.EnableAIL.set(false);
    auto hwInfo = *defaultHwInfo;
    setupDefaultFeatureTableAndWorkaroundTable(&hwInfo);
    auto device = std::unique_ptr<Device>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(&hwInfo));

    EXPECT_NE(nullptr, device.get());
}

HWTEST_F(DeviceTests, givenCopyInternalEngineWhenStopDirectSubmissionForCopyEngineCalledThenStopDirectSubmission) {
    DebugManagerStateRestore dbgRestorer;
    debugManager.flags.ExperimentalUseSecondaryContextForInternalEngine.set(0);
    VariableBackup<HardwareInfo> backupHwInfo(defaultHwInfo.get());
    VariableBackup<UltHwConfig> backup(&ultHwConfig);
    debugManager.flags.ForceBCSForInternalCopyEngine.set(0);
    defaultHwInfo->capabilityTable.blitterOperationsSupported = true;
    ultHwConfig.csrBaseCallBlitterDirectSubmissionAvailable = false;

    UltDeviceFactory factory{1, 0};
    factory.rootDevices[0]->createEngine({aub_stream::EngineType::ENGINE_BCS, EngineUsage::regular});

    auto device = factory.rootDevices[0];
    auto regularCsr = device->getEngine(aub_stream::EngineType::ENGINE_BCS, EngineUsage::regular).commandStreamReceiver;
    auto regularUltCsr = reinterpret_cast<UltCommandStreamReceiver<FamilyType> *>(regularCsr);
    regularUltCsr->callBaseStopDirectSubmission = false;

    device->stopDirectSubmissionForCopyEngine();
    EXPECT_FALSE(regularUltCsr->stopDirectSubmissionCalled);

    factory.rootDevices[0]->createEngine({aub_stream::EngineType::ENGINE_BCS, EngineUsage::internal});
    device->stopDirectSubmissionForCopyEngine();
    EXPECT_FALSE(regularUltCsr->stopDirectSubmissionCalled);

    regularUltCsr->blitterDirectSubmissionAvailable = true;
    device->stopDirectSubmissionForCopyEngine();
    EXPECT_TRUE(regularUltCsr->stopDirectSubmissionCalled);
}

TEST(Device, givenDeviceWhenGettingMicrosecondResolutionThenCorrectValueReturned) {
    auto device = std::unique_ptr<MockDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(defaultHwInfo.get()));
    uint32_t expectedMicrosecondResolution = 123;
    device->microsecondResolution = expectedMicrosecondResolution;
    EXPECT_EQ(device->getMicrosecondResolution(), expectedMicrosecondResolution);
}

TEST(Device, givenDeviceWhenCallingUsmAllocationPoolMethodsThenCorrectValueReturned) {
    auto device = std::unique_ptr<MockDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(defaultHwInfo.get()));

    EXPECT_EQ(nullptr, device->getDeviceUsmMemAllocPoolFacade().getPool());
    device->cleanupUsmAllocationPool();

    auto poolInfo = PoolInfo::getPoolInfos(device->getGfxCoreHelper())[0];

    void *beforePoolPtr = addrToPtr(0xBEEF - 1);
    void *poolStartPtr = addrToPtr(0xBEEF);
    void *poolEndPtr = addrToPtr(0xBEEF + poolInfo.poolSize - 1);
    void *pastPoolEndPtr = addrToPtr(0xBEEF + poolInfo.poolSize);
    auto &mockFacade = static_cast<MockUsmMemAllocPoolsFacade &>(device->getDeviceUsmMemAllocPoolFacade());
    {
        auto *usmAllocPool = new MockUsmMemAllocPool;
        mockFacade.pool.reset(usmAllocPool);
        EXPECT_EQ(usmAllocPool, device->getDeviceUsmMemAllocPoolFacade().getPool());
        usmAllocPool->pool = poolStartPtr;
        usmAllocPool->poolEnd = pastPoolEndPtr;
        usmAllocPool->poolInfo = poolInfo;
        usmAllocPool->callBaseCleanup = false;
        EXPECT_EQ(nullptr, device->getDeviceUsmMemAllocPoolFacade().getPoolContainingAlloc(beforePoolPtr).pool);
        EXPECT_EQ(usmAllocPool, device->getDeviceUsmMemAllocPoolFacade().getPoolContainingAlloc(poolStartPtr).pool);
        EXPECT_EQ(usmAllocPool, device->getDeviceUsmMemAllocPoolFacade().getPoolContainingAlloc(poolEndPtr).pool);
        EXPECT_EQ(nullptr, device->getDeviceUsmMemAllocPoolFacade().getPoolContainingAlloc(pastPoolEndPtr).pool);

        EXPECT_EQ(0u, usmAllocPool->cleanupCalled);
        device->cleanupUsmAllocationPool();
        EXPECT_EQ(nullptr, device->getDeviceUsmMemAllocPoolFacade().getPool());
    }

    {
        EXPECT_EQ(nullptr, device->getDeviceUsmMemAllocPoolFacade().getPoolManager());
        RootDeviceIndicesContainer rootDeviceIndices = {device->getRootDeviceIndex()};
        std::map<uint32_t, DeviceBitfield> deviceBitfields{{device->getRootDeviceIndex(), device->getDeviceBitfield()}};
        MockUsmMemAllocPoolsManager *usmAllocPoolManager = new MockUsmMemAllocPoolsManager(InternalMemoryType::deviceUnifiedMemory, rootDeviceIndices, deviceBitfields, device.get(), false);
        mockFacade.poolManager.reset(usmAllocPoolManager);
        EXPECT_EQ(usmAllocPoolManager, device->getDeviceUsmMemAllocPoolFacade().getPoolManager());
        usmAllocPoolManager->canAddPoolCallBase = true;
        EXPECT_TRUE(usmAllocPoolManager->canAddPool(PoolInfo::getPoolInfos(device->getGfxCoreHelper())[0]));

        auto usmAllocPool = new MockUsmMemAllocPool;
        usmAllocPool->pool = poolStartPtr;
        usmAllocPool->poolEnd = pastPoolEndPtr;
        usmAllocPool->poolInfo = poolInfo;
        usmAllocPool->callBaseCleanup = false;
        usmAllocPoolManager->pools[poolInfo].push_back(std::unique_ptr<UsmMemAllocPool>(usmAllocPool));

        EXPECT_EQ(nullptr, device->getDeviceUsmMemAllocPoolFacade().getPoolContainingAlloc(beforePoolPtr).pool);
        EXPECT_EQ(usmAllocPool, device->getDeviceUsmMemAllocPoolFacade().getPoolContainingAlloc(poolStartPtr).pool);
        EXPECT_EQ(usmAllocPool, device->getDeviceUsmMemAllocPoolFacade().getPoolContainingAlloc(poolEndPtr).pool);
        EXPECT_EQ(nullptr, device->getDeviceUsmMemAllocPoolFacade().getPoolContainingAlloc(pastPoolEndPtr).pool);
    }
}

TEST(GroupDevicesTest, whenMultipleDevicesAreCreatedThenGroupDevicesCreatesVectorPerEachProductFamilySortedOverGpuTypeAndProductFamily) {
    DebugManagerStateRestore restorer;
    const size_t numRootDevices = 5u;

    debugManager.flags.CreateMultipleRootDevices.set(numRootDevices);
    auto executionEnvironment = new ExecutionEnvironment();

    for (auto i = 0u; i < numRootDevices; i++) {
        executionEnvironment->rootDeviceEnvironments.push_back(std::make_unique<MockRootDeviceEnvironment>(*executionEnvironment));
    }
    auto inputDevices = DeviceFactory::createDevices(*executionEnvironment);
    EXPECT_EQ(numRootDevices, inputDevices.size());

    auto lnl0Device = inputDevices[0].get();
    auto bmg0Device = inputDevices[1].get();
    auto lnl1Device = inputDevices[2].get();
    auto lnl2Device = inputDevices[3].get();
    auto ptl0Device = inputDevices[4].get();

    executionEnvironment->rootDeviceEnvironments[0]->getMutableHardwareInfo()->platform.eProductFamily = IGFX_LUNARLAKE;
    executionEnvironment->rootDeviceEnvironments[0]->getMutableHardwareInfo()->capabilityTable.isIntegratedDevice = true;
    executionEnvironment->rootDeviceEnvironments[1]->getMutableHardwareInfo()->platform.eProductFamily = IGFX_BMG;
    executionEnvironment->rootDeviceEnvironments[1]->getMutableHardwareInfo()->capabilityTable.isIntegratedDevice = false;
    executionEnvironment->rootDeviceEnvironments[2]->getMutableHardwareInfo()->platform.eProductFamily = IGFX_LUNARLAKE;
    executionEnvironment->rootDeviceEnvironments[2]->getMutableHardwareInfo()->capabilityTable.isIntegratedDevice = true;
    executionEnvironment->rootDeviceEnvironments[3]->getMutableHardwareInfo()->platform.eProductFamily = IGFX_LUNARLAKE;
    executionEnvironment->rootDeviceEnvironments[3]->getMutableHardwareInfo()->capabilityTable.isIntegratedDevice = true;
    executionEnvironment->rootDeviceEnvironments[4]->getMutableHardwareInfo()->platform.eProductFamily = IGFX_PTL;
    executionEnvironment->rootDeviceEnvironments[4]->getMutableHardwareInfo()->capabilityTable.isIntegratedDevice = true;

    auto groupedDevices = Device::groupDevices(std::move(inputDevices));

    EXPECT_EQ(3u, groupedDevices.size());
    EXPECT_EQ(1u, groupedDevices[0].size());
    EXPECT_EQ(1u, groupedDevices[1].size());
    EXPECT_EQ(3u, groupedDevices[2].size());

    EXPECT_EQ(lnl0Device, groupedDevices[2][0].get());
    EXPECT_EQ(lnl1Device, groupedDevices[2][1].get());
    EXPECT_EQ(lnl2Device, groupedDevices[2][2].get());
    EXPECT_EQ(ptl0Device, groupedDevices[1][0].get());
    EXPECT_EQ(bmg0Device, groupedDevices[0][0].get());
}

TEST(GroupDevicesTest, givenEmptyDeviceVectorWhenGroupDevicesThenEmptyVectorIsReturned) {
    DeviceVector inputDevices{};
    auto groupedDevices = Device::groupDevices(std::move(inputDevices));

    EXPECT_TRUE(groupedDevices.empty());
}

TEST(GroupDevicesTest, givenNullInputInDeviceVectorWhenGroupDevicesThenEmptyVectorIsReturned) {
    DeviceVector inputDevices{};
    inputDevices.push_back(nullptr);
    inputDevices.push_back(nullptr);
    auto groupedDevices = Device::groupDevices(std::move(inputDevices));

    EXPECT_TRUE(groupedDevices.empty());
}

HWTEST_F(DeviceTests, givenVariousCsrModeWhenDevicePollForCompletionIsCalledThenPollForCompletionIsCalledCorrectlyOnCommandStreamReceivers) {
    auto device = std::unique_ptr<MockDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(defaultHwInfo.get()));
    std::vector<uint32_t> csrCallCounts;
    csrCallCounts.reserve(device->commandStreamReceivers.size());

    for (uint32_t csrIndex = 0; csrIndex < device->commandStreamReceivers.size(); csrIndex++) {
        auto &csr = device->getUltCommandStreamReceiverFromIndex<FamilyType>(csrIndex);
        csrCallCounts.push_back(csr.pollForCompletionCalled);
    }

    device->getUltCommandStreamReceiver<FamilyType>().setType(CommandStreamReceiverType::hardwareWithAub);
    device->pollForCompletion();

    for (uint32_t csrIndex = 0; csrIndex < device->commandStreamReceivers.size(); csrIndex++) {
        auto &csr = device->getUltCommandStreamReceiverFromIndex<FamilyType>(csrIndex);
        EXPECT_EQ(++csrCallCounts[csrIndex], csr.pollForCompletionCalled);
    }

    device->getUltCommandStreamReceiver<FamilyType>().setType(CommandStreamReceiverType::hardware);
    device->pollForCompletion();

    for (uint32_t csrIndex = 0; csrIndex < device->commandStreamReceivers.size(); csrIndex++) {
        auto &csr = device->getUltCommandStreamReceiverFromIndex<FamilyType>(csrIndex);
        EXPECT_EQ(csrCallCounts[csrIndex], csr.pollForCompletionCalled);
    }
}

HWTEST_F(DeviceTests, givenDeviceWithNoEnginesWhenPollForCompletionIsCalledThenEarlyReturnAndDontCrash) {
    auto device = std::unique_ptr<MockDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(defaultHwInfo.get()));

    auto &allEngines = const_cast<std::vector<NEO::EngineControl> &>(device->getAllEngines());
    allEngines.clear();

    EXPECT_EQ(device->allEngines.size(), 0u);
    EXPECT_NO_THROW(device->pollForCompletion());
}

TEST_F(DeviceTests, givenRootDeviceWithSubDevicesWhenGettingNumAggregatedSubDevicesThenSubDevicesAreCountedUnlessTheyArePhysicalAdapters) {
    UltDeviceFactory deviceFactory{1, 2};
    auto &rootDevice = *deviceFactory.rootDevices[0];
    EXPECT_EQ(2u, rootDevice.getNumAggregatedSubDevices());
    EXPECT_EQ(1u, deviceFactory.subDevices[0]->getNumAggregatedSubDevices());

    rootDevice.getRootDeviceEnvironmentRef().getMutableHardwareInfo()->capabilityTable.numPhysicalAdapters = 2u;
    EXPECT_EQ(1u, rootDevice.getNumAggregatedSubDevices());
}

TEST_F(DeviceTests, givenMultiplePhysicalAdaptersWhenCheckingPeerAccessThenRootDeviceAndSubDevicesHavePeerAccess) {
    UltDeviceFactory deviceFactory{1, 2};
    auto rootDevice = deviceFactory.rootDevices[0];
    rootDevice->getRootDeviceEnvironmentRef().getMutableHardwareInfo()->capabilityTable.numPhysicalAdapters = 2u;
    rootDevice->hasPeerAccess = false;

    EXPECT_EQ(std::optional<bool>{true}, rootDevice->hasAnyPeerAccess());
    for (const auto subDevice : deviceFactory.subDevices) {
        EXPECT_EQ(std::optional<bool>{true}, subDevice->hasAnyPeerAccess());
    }
}

TEST_F(DeviceTests, givenSinglePhysicalAdapterWhenCheckingPeerAccessThenQueriedPeerAccessIsReturned) {
    UltDeviceFactory deviceFactory{1, 0};
    auto device = deviceFactory.rootDevices[0];
    device->getRootDeviceEnvironmentRef().getMutableHardwareInfo()->capabilityTable.numPhysicalAdapters = 1u;

    for (const auto hasPeerAccess : {std::optional<bool>{}, std::optional<bool>{false}}) {
        device->hasPeerAccess = hasPeerAccess;
        EXPECT_EQ(hasPeerAccess, device->hasAnyPeerAccess());
    }
}

TEST_F(DeviceTests, givenMultiplePhysicalAdaptersWhenRootDeviceIsCreatedThenRootEngineUsesOnlyFirstPhysicalAdapter) {
    VariableBackup<bool> mockDeviceFlagBackup(&MockDevice::createSingleDevice, false);
    auto hwInfo = *defaultHwInfo;
    hwInfo.capabilityTable.numPhysicalAdapters = 3u;

    auto device = std::unique_ptr<MockDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(&hwInfo, 0));
    ASSERT_NE(nullptr, device);

    EXPECT_EQ(3u, device->getNumSubDevices());
    EXPECT_EQ(0b111u, device->getDeviceBitfield().to_ulong());
    EXPECT_EQ(0b1u, device->getDefaultEngine().osContext->getDeviceBitfield().to_ulong());
}

TEST_F(DeviceTests, givenMultiplePhysicalAdaptersAndAffinityMaskWithoutFirstAdapterWhenRootDeviceIsCreatedThenRootEngineUsesLowestExposedPhysicalAdapter) {
    constexpr uint32_t numPhysicalAdapters = 3u;
    DebugManagerStateRestore restorer;
    debugManager.flags.ZE_AFFINITY_MASK.set("0.1,0.2");
    auto hwInfo = *defaultHwInfo;
    hwInfo.capabilityTable.numPhysicalAdapters = numPhysicalAdapters;

    auto executionEnvironment = std::make_unique<NEO::ExecutionEnvironment>();
    executionEnvironment->prepareRootDeviceEnvironments(1);
    executionEnvironment->rootDeviceEnvironments[0]->setHwInfoAndInitHelpers(&hwInfo);
    executionEnvironment->rootDeviceEnvironments[0]->initGmm();
    executionEnvironment->parseAffinityMask();
    UltDeviceFactory deviceFactory{1, numPhysicalAdapters, *executionEnvironment.release()};
    auto rootDevice = deviceFactory.rootDevices[0];
    ASSERT_NE(nullptr, rootDevice);

    EXPECT_EQ(0b110u, rootDevice->getDeviceBitfield().to_ulong());
    EXPECT_EQ(0b010u, rootDevice->getDefaultEngine().osContext->getDeviceBitfield().to_ulong());
}

TEST_F(DeviceTests, givenMultiplePhysicalAdaptersAndExposeSingleDeviceWhenRootDeviceIsCreatedThenRootEnginesUseOnlyFirstPhysicalAdapter) {
    VariableBackup<bool> mockDeviceFlagBackup(&MockDevice::createSingleDevice, false);
    auto hwInfo = *defaultHwInfo;
    hwInfo.capabilityTable.numPhysicalAdapters = 3u;

    auto executionEnvironment = MockDevice::prepareExecutionEnvironment(&hwInfo, 0);
    executionEnvironment->rootDeviceEnvironments[0]->setExposeSingleDeviceMode(true);
    auto device = std::unique_ptr<MockDevice>(MockDevice::createWithExecutionEnvironment<MockDevice>(&hwInfo, executionEnvironment, 0));
    ASSERT_NE(nullptr, device);

    EXPECT_EQ(0b111u, device->getDeviceBitfield().to_ulong());
    ASSERT_FALSE(device->getAllEngines().empty());
    for (const auto &engine : device->getAllEngines()) {
        EXPECT_EQ(0b1u, engine.osContext->getDeviceBitfield().to_ulong());
    }
}

HWTEST_F(DeviceTests, givenRootDeviceWhenPollForCompletionIsCalledThenPollForCompletionIsCalledOnAllSubDevices) {
    UltDeviceFactory factory{1, 2};
    auto rootDevice = factory.rootDevices[0];
    for (auto subDevice : factory.subDevices) {
        auto *mockSubDevice = static_cast<MockSubDevice *>(subDevice);
        EXPECT_FALSE(mockSubDevice->pollForCompletionCalled);
    }

    rootDevice->getUltCommandStreamReceiver<FamilyType>().setType(CommandStreamReceiverType::hardwareWithAub);
    rootDevice->pollForCompletion();

    for (auto subDevice : factory.subDevices) {
        auto *mockSubDevice = static_cast<MockSubDevice *>(subDevice);
        EXPECT_TRUE(mockSubDevice->pollForCompletionCalled);
    }
}

HWTEST_F(DeviceTests, givenMaskedSubDevicesWhenCallingPollForCompletionOnRootDeviceThenPollForCompletionIsCalledOnlyOnMaskedDevices) {
    constexpr uint32_t numSubDevices = 3;
    constexpr uint32_t numMaskedSubDevices = 2;

    DebugManagerStateRestore restorer;
    debugManager.flags.CreateMultipleSubDevices.set(numSubDevices);
    debugManager.flags.ZE_AFFINITY_MASK.set("0.0,0.2");

    auto executionEnvironment = std::make_unique<NEO::ExecutionEnvironment>();
    executionEnvironment->prepareRootDeviceEnvironments(1);

    executionEnvironment->rootDeviceEnvironments[0]->setHwInfoAndInitHelpers(defaultHwInfo.get());
    executionEnvironment->rootDeviceEnvironments[0]->initGmm();
    executionEnvironment->parseAffinityMask();
    UltDeviceFactory deviceFactory{1, numSubDevices, *executionEnvironment.release()};
    auto rootDevice = deviceFactory.rootDevices[0];
    EXPECT_NE(nullptr, rootDevice);
    EXPECT_EQ(numMaskedSubDevices, rootDevice->getNumSubDevices());

    for (auto subDevice : rootDevice->getSubDevices()) {
        if (subDevice != nullptr) {
            auto *mockSubDevice = static_cast<MockSubDevice *>(subDevice);
            EXPECT_FALSE(mockSubDevice->pollForCompletionCalled);
        }
    }

    rootDevice->getUltCommandStreamReceiver<FamilyType>().setType(CommandStreamReceiverType::hardwareWithAub);
    rootDevice->pollForCompletion();

    unsigned int callCount = 0;
    for (auto subDevice : rootDevice->getSubDevices()) {
        if (subDevice != nullptr) {
            auto *mockSubDevice = static_cast<MockSubDevice *>(subDevice);
            if (mockSubDevice->pollForCompletionCalled) {
                callCount++;
            }
        }
    }
    EXPECT_EQ(callCount, numMaskedSubDevices);
}

HWTEST_F(DeviceTests, givenEngineUsageWhenCreatingRootDeviceEngineThenIsPartOfContextGroupIsSetCorrectly) {
    DebugManagerStateRestore dbgRestorer;
    const uint32_t contextGroupSize = 8;
    debugManager.flags.ContextGroupSize.set(contextGroupSize);

    struct TestCase {
        EngineUsage engineUsage;
        bool expectedIsPartOfContextGroup;
    };

    MockExecutionEnvironment mockExecutionEnvironment;
    const bool lowPriorityContextGroupSupported = mockExecutionEnvironment.rootDeviceEnvironments[0]->getProductHelper().isLowPriorityContextGroupSupported();

    std::vector<TestCase> testCases = {
        {EngineUsage::regular, true},       // Regular engine should be part of context group
        {EngineUsage::highPriority, false}, // High-priority engine should NOT be part of context group
        {EngineUsage::lowPriority, lowPriorityContextGroupSupported},
    };

    for (const auto &testCase : testCases) {
        auto device = std::make_unique<MockDevice>();
        EngineTypeUsage engineTypeUsage = {aub_stream::ENGINE_CCS, testCase.engineUsage};
        bool result = device->createRootDeviceEngine(engineTypeUsage, device->getDeviceBitfield());
        EXPECT_TRUE(result);

        auto &osContext = device->getAllEngines().back().osContext;
        EXPECT_EQ(testCase.expectedIsPartOfContextGroup, osContext->isPartOfContextGroup());
    }
}

TEST(DeviceCanAccessPeerTest, givenTheSameDeviceThenCanAccessPeerReturnsTrue) {
    UltDeviceFactory deviceFactory{2, 0};
    auto rootDevice0 = deviceFactory.rootDevices[0];

    rootDevice0->queryPeerAccessFunc = [](Device &device, Device &peerDevice, GraphicsAllocation **probeAllocPtr, uint64_t *handle) -> bool {
        return false;
    };

    bool canAccess = rootDevice0->canAccessPeer(rootDevice0);
    EXPECT_TRUE(canAccess);
}

TEST(DeviceCanAccessPeerTest, givenTwoRootDevicesThenCanAccessPeerReturnsValueBasedOnDebugVariable) {
    DebugManagerStateRestore restorer;

    UltDeviceFactory deviceFactory{2, 0};
    auto rootDevice0 = deviceFactory.rootDevices[0];
    auto rootDevice1 = deviceFactory.rootDevices[1];

    uint32_t queryCalled = 0;
    rootDevice0->queryPeerAccessFunc = [&queryCalled](Device &device, Device &peerDevice, GraphicsAllocation **probeAllocPtr, uint64_t *handle) -> bool {
        queryCalled++;
        return false;
    };

    {
        debugManager.flags.ForceZeDeviceCanAccessPerReturnValue.set(1);
        bool canAccess = rootDevice0->canAccessPeer(rootDevice1);
        EXPECT_TRUE(canAccess);
    }

    {
        debugManager.flags.ForceZeDeviceCanAccessPerReturnValue.set(0);
        bool canAccess = rootDevice0->canAccessPeer(rootDevice1);
        EXPECT_FALSE(canAccess);
    }

    EXPECT_EQ(0u, queryCalled);
}

TEST(DeviceCanAccessPeerTest, givenCanAccessPeerCalledTwiceThenCanAccessPeerCachesResultAndReturnsSameValueEachTime) {
    UltDeviceFactory deviceFactory{2, 0};
    auto rootDevice0 = deviceFactory.rootDevices[0];
    auto rootDevice1 = deviceFactory.rootDevices[1];

    uint32_t queryCalled = 0;

    rootDevice0->queryPeerAccessFunc = [&queryCalled](Device &device, Device &peerDevice, GraphicsAllocation **probeAllocPtr, uint64_t *handle) -> bool {
        queryCalled++;
        return true;
    };

    bool canAccess = rootDevice0->canAccessPeer(rootDevice1);
    EXPECT_EQ(1u, queryCalled);
    EXPECT_TRUE(canAccess);

    canAccess = rootDevice0->canAccessPeer(rootDevice1);
    EXPECT_EQ(1u, queryCalled);
    EXPECT_TRUE(canAccess);
}

TEST(DeviceCanAccessPeerTest, givenTwoSubDevicesFromTheSameRootDeviceThenCanAccessPeerReturnsTrue) {
    UltDeviceFactory deviceFactory{1, 2};

    auto rootDevice = deviceFactory.rootDevices[0];
    auto subDevice0 = rootDevice->getSubDevices()[0];
    auto subDevice1 = rootDevice->getSubDevices()[1];

    uint32_t queryCalled = 0;
    static_cast<MockSubDevice *>(deviceFactory.subDevices[0])->queryPeerAccessFunc = [&queryCalled](Device &device, Device &peerDevice, GraphicsAllocation **probeAllocPtr, uint64_t *handle) -> bool {
        queryCalled++;
        return false;
    };

    bool canAccess = subDevice0->canAccessPeer(subDevice1);
    EXPECT_TRUE(canAccess);
    EXPECT_EQ(0u, queryCalled);
}

TEST(DeviceCanAccessPeerTest, givenMemoryAllocationWhenCanAccessPeerThenFreeAllocation) {
    UltDeviceFactory deviceFactory{2, 0};
    auto rootDevice0 = deviceFactory.rootDevices[0];
    auto rootDevice1 = deviceFactory.rootDevices[1];

    auto memoryManager = static_cast<MockMemoryManager *>(rootDevice0->getMemoryManager());

    uint32_t queryCalled = 0;

    rootDevice0->queryPeerAccessFunc = [&queryCalled](Device &device, Device &peerDevice, GraphicsAllocation **probeAllocPtr, uint64_t *handle) -> bool {
        queryCalled++;

        AllocationProperties properties{device.getRootDeviceIndex(), MemoryConstants::pageSize, AllocationType::buffer, device.getDeviceBitfield()};
        *probeAllocPtr = device.getMemoryManager()->allocateGraphicsMemoryWithProperties(properties);
        return true;
    };

    const uint32_t freeCalledBefore = memoryManager->freeGraphicsMemoryCalled.load();
    rootDevice0->canAccessPeer(rootDevice1);
    EXPECT_EQ(1u, queryCalled);
    EXPECT_EQ(freeCalledBefore + 1u, memoryManager->freeGraphicsMemoryCalled.load());
}

TEST(DevicePeerAccessDisabledTest, givenTwoRootDevicesWhenNothingIsSetThenNoPeerAccessIsDisabled) {
    UltDeviceFactory deviceFactory{2, 0};
    auto rootDevice0 = deviceFactory.rootDevices[0];
    auto rootDevice1 = deviceFactory.rootDevices[1];

    EXPECT_TRUE(rootDevice0->isPeerAccessEnabled(rootDevice1->getRootDeviceIndex()));
    EXPECT_TRUE(rootDevice1->isPeerAccessEnabled(rootDevice0->getRootDeviceIndex()));
    EXPECT_FALSE(rootDevice0->isAnyPeerAccessDisabled());
    EXPECT_FALSE(rootDevice1->isAnyPeerAccessDisabled());
}

TEST(DevicePeerAccessDisabledTest, givenTwoRootDevicesWhenPeerAccessIsDisabledAndEnabledThenBothDevicesAreUpdated) {
    UltDeviceFactory deviceFactory{2, 0};
    auto rootDevice0 = deviceFactory.rootDevices[0];
    auto rootDevice1 = deviceFactory.rootDevices[1];

    rootDevice0->setPeerAccess(*rootDevice1, false);
    EXPECT_FALSE(rootDevice0->isPeerAccessEnabled(rootDevice1->getRootDeviceIndex()));
    EXPECT_FALSE(rootDevice1->isPeerAccessEnabled(rootDevice0->getRootDeviceIndex()));
    EXPECT_TRUE(rootDevice0->isAnyPeerAccessDisabled());
    EXPECT_TRUE(rootDevice1->isAnyPeerAccessDisabled());

    rootDevice1->setPeerAccess(*rootDevice0, true);
    EXPECT_TRUE(rootDevice0->isPeerAccessEnabled(rootDevice1->getRootDeviceIndex()));
    EXPECT_TRUE(rootDevice1->isPeerAccessEnabled(rootDevice0->getRootDeviceIndex()));
    EXPECT_FALSE(rootDevice0->isAnyPeerAccessDisabled());
    EXPECT_FALSE(rootDevice1->isAnyPeerAccessDisabled());
}

TEST(DevicePeerAccessDisabledTest, givenPeerAccessDisabledTwiceWhenEnabledOnceThenPeerAccessIsNotDisabled) {
    UltDeviceFactory deviceFactory{2, 0};
    auto rootDevice0 = deviceFactory.rootDevices[0];
    auto rootDevice1 = deviceFactory.rootDevices[1];

    rootDevice0->setPeerAccess(*rootDevice1, false);
    rootDevice0->setPeerAccess(*rootDevice1, false);
    rootDevice0->setPeerAccess(*rootDevice1, true);
    EXPECT_TRUE(rootDevice0->isPeerAccessEnabled(rootDevice1->getRootDeviceIndex()));
    EXPECT_FALSE(rootDevice0->isAnyPeerAccessDisabled());
}

TEST(DevicePeerAccessDisabledTest, givenThreeRootDevicesWhenOnePairIsEnabledThenOtherDisabledPairIsKept) {
    UltDeviceFactory deviceFactory{3, 0};
    auto rootDevice0 = deviceFactory.rootDevices[0];
    auto rootDevice1 = deviceFactory.rootDevices[1];
    auto rootDevice2 = deviceFactory.rootDevices[2];

    rootDevice0->setPeerAccess(*rootDevice1, false);
    rootDevice0->setPeerAccess(*rootDevice2, false);
    rootDevice0->setPeerAccess(*rootDevice1, true);

    EXPECT_TRUE(rootDevice0->isPeerAccessEnabled(rootDevice1->getRootDeviceIndex()));
    EXPECT_FALSE(rootDevice0->isPeerAccessEnabled(rootDevice2->getRootDeviceIndex()));
    EXPECT_TRUE(rootDevice0->isAnyPeerAccessDisabled());
    EXPECT_FALSE(rootDevice1->isAnyPeerAccessDisabled());
    EXPECT_TRUE(rootDevice2->isAnyPeerAccessDisabled());
}

TEST(DevicePeerAccessDisabledTest, givenSubDevicesWhenPeerAccessIsDisabledThenRootDevicesAreMarked) {
    UltDeviceFactory deviceFactory{2, 2};
    auto subDevice00 = deviceFactory.subDevices[0];
    auto subDevice01 = deviceFactory.subDevices[1];
    auto subDevice10 = deviceFactory.subDevices[2];

    subDevice00->setPeerAccess(*subDevice10, false);
    EXPECT_FALSE(deviceFactory.rootDevices[0]->isPeerAccessEnabled(1u));
    EXPECT_FALSE(deviceFactory.rootDevices[1]->isPeerAccessEnabled(0u));
    EXPECT_FALSE(subDevice01->isPeerAccessEnabled(1u));
    EXPECT_TRUE(subDevice01->isAnyPeerAccessDisabled());
}

TEST(DevicePeerAccessDisabledTest, givenDevicesFromTheSameRootDeviceWhenPeerAccessIsDisabledThenNothingIsMarked) {
    UltDeviceFactory deviceFactory{1, 2};
    auto rootDevice = deviceFactory.rootDevices[0];

    rootDevice->setPeerAccess(*rootDevice, false);
    deviceFactory.subDevices[0]->setPeerAccess(*deviceFactory.subDevices[1], false);
    EXPECT_TRUE(rootDevice->isPeerAccessEnabled(rootDevice->getRootDeviceIndex()));
    EXPECT_FALSE(rootDevice->isAnyPeerAccessDisabled());
}

TEST(DevicePeerAccessInitializationTest, givenDeviceListWhenInitializePeerAccessThenQueryOnlyRelevantPeers) {
    UltDeviceFactory deviceFactory{3, 0};
    std::vector<NEO::Device *> rootDevices = {deviceFactory.rootDevices[0], deviceFactory.rootDevices[1], deviceFactory.rootDevices[2]};

    rootDevices[0]->getRootDeviceEnvironmentRef().getMutableHardwareInfo()->caps.queryPeerAccess = false;
    rootDevices[1]->getRootDeviceEnvironmentRef().getMutableHardwareInfo()->caps.queryPeerAccess = true;
    rootDevices[2]->getRootDeviceEnvironmentRef().getMutableHardwareInfo()->caps.queryPeerAccess = true;

    uint32_t queryCalled = 0;
    auto queryPeerAccess = [&queryCalled](Device &device, Device &peerDevice, GraphicsAllocation **probeAllocPtr, uint64_t *handle) -> bool {
        queryCalled++;
        return true;
    };
    for (auto &device : deviceFactory.rootDevices) {
        device->queryPeerAccessFunc = queryPeerAccess;
    }

    MockDevice::initializePeerAccessForDevices(rootDevices);

    // Check device[0] with none
    // Check device[1] with device[0] and device[2] - 2 calls
    // Check device[2] with device[0] and device[1] (cached) - 1 call
    uint32_t numberOfCalls = 3;
    EXPECT_EQ(numberOfCalls, queryCalled);
}

TEST(DevicePeerAccessInitializationTest, givenSubDevicesWhenInitializePeerAccessThenSkipPeerAccessQuery) {
    UltDeviceFactory deviceFactory{1, 2};
    std::vector<NEO::Device *> subDevices = {deviceFactory.subDevices[0], deviceFactory.subDevices[1]};

    subDevices[0]->getRootDeviceEnvironmentRef().getMutableHardwareInfo()->caps.queryPeerAccess = true;
    subDevices[1]->getRootDeviceEnvironmentRef().getMutableHardwareInfo()->caps.queryPeerAccess = true;

    uint32_t queryCalled = 0;
    auto queryPeerAccess = [&queryCalled](Device &device, Device &peerDevice, GraphicsAllocation **probeAllocPtr, uint64_t *handle) -> bool {
        queryCalled++;
        return true;
    };
    for (auto &subDevice : deviceFactory.subDevices) {
        static_cast<MockSubDevice *>(subDevice)->queryPeerAccessFunc = queryPeerAccess;
    }

    MockDevice::initializePeerAccessForDevices(subDevices);

    EXPECT_EQ(0u, queryCalled);
}

TEST(DevicePeerAccessInitializationTest, givenDevicesWithPeerAccessCachedWhenInitializePeerAccessForDevicesThenSkipPeerAccessQuery) {
    UltDeviceFactory deviceFactory{2, 0};
    std::vector<NEO::Device *> rootDevices = {deviceFactory.rootDevices[0], deviceFactory.rootDevices[1]};

    rootDevices[0]->getRootDeviceEnvironmentRef().getMutableHardwareInfo()->caps.queryPeerAccess = true;
    rootDevices[1]->getRootDeviceEnvironmentRef().getMutableHardwareInfo()->caps.queryPeerAccess = true;

    rootDevices[0]->updatePeerAccessCache(rootDevices[1], true);

    uint32_t queryCalled = 0;
    auto queryPeerAccess = [&queryCalled](Device &device, Device &peerDevice, GraphicsAllocation **probeAllocPtr, uint64_t *handle) -> bool {
        queryCalled++;
        return false;
    };
    for (auto &device : deviceFactory.rootDevices) {
        device->queryPeerAccessFunc = queryPeerAccess;
    }

    MockDevice::initializePeerAccessForDevices(rootDevices);

    EXPECT_EQ(0u, queryCalled);
}

TEST(DevicePeerAccessInitializationTest, givenDevicesWhenInitializePeerAccessForDevicesThenSetsHasAnyPeerAccessAccordingToP2PConnection) {
    // Devices have P2P connection
    {
        UltDeviceFactory deviceFactory{2, 0};
        std::vector<NEO::Device *> rootDevices = {deviceFactory.rootDevices[0], deviceFactory.rootDevices[1]};

        rootDevices[0]->getRootDeviceEnvironmentRef().getMutableHardwareInfo()->caps.queryPeerAccess = true;
        rootDevices[1]->getRootDeviceEnvironmentRef().getMutableHardwareInfo()->caps.queryPeerAccess = true;

        uint32_t queryCalled = 0;
        auto queryPeerAccess = [&queryCalled](Device &device, Device &peerDevice, GraphicsAllocation **probeAllocPtr, uint64_t *handle) -> bool {
            queryCalled++;
            return true;
        };
        for (auto &device : deviceFactory.rootDevices) {
            device->queryPeerAccessFunc = queryPeerAccess;
        }

        MockDevice::initializePeerAccessForDevices(rootDevices);

        EXPECT_EQ(1u, queryCalled);
        ASSERT_TRUE(rootDevices[0]->hasAnyPeerAccess().has_value());
        ASSERT_TRUE(rootDevices[1]->hasAnyPeerAccess().has_value());
        EXPECT_TRUE(rootDevices[0]->hasAnyPeerAccess().value());
        EXPECT_TRUE(rootDevices[1]->hasAnyPeerAccess().value());
    }

    // Devices do not have P2P connection
    {
        UltDeviceFactory deviceFactory{2, 0};
        std::vector<NEO::Device *> rootDevices = {deviceFactory.rootDevices[0], deviceFactory.rootDevices[1]};

        rootDevices[0]->getRootDeviceEnvironmentRef().getMutableHardwareInfo()->caps.queryPeerAccess = true;
        rootDevices[1]->getRootDeviceEnvironmentRef().getMutableHardwareInfo()->caps.queryPeerAccess = true;

        uint32_t queryCalled = 0;
        auto queryPeerAccess = [&queryCalled](Device &device, Device &peerDevice, GraphicsAllocation **probeAllocPtr, uint64_t *handle) -> bool {
            queryCalled++;
            return false;
        };
        for (auto &device : deviceFactory.rootDevices) {
            device->queryPeerAccessFunc = queryPeerAccess;
        }

        MockDevice::initializePeerAccessForDevices(rootDevices);

        EXPECT_EQ(1u, queryCalled);
        ASSERT_TRUE(rootDevices[0]->hasAnyPeerAccess().has_value());
        ASSERT_TRUE(rootDevices[1]->hasAnyPeerAccess().has_value());
        EXPECT_FALSE(rootDevices[0]->hasAnyPeerAccess().value());
        EXPECT_FALSE(rootDevices[1]->hasAnyPeerAccess().value());
    }
}

TEST(DevicePeerAccessInitializationTest, givenDevicesThatDontRequirePeerAccessQueryWhenInitializePeerAccessThenDontSetHasPeerAccess) {
    UltDeviceFactory deviceFactory{2, 0};
    std::vector<NEO::Device *> rootDevices = {deviceFactory.rootDevices[0], deviceFactory.rootDevices[1]};

    rootDevices[0]->getRootDeviceEnvironmentRef().getMutableHardwareInfo()->caps.queryPeerAccess = false;
    rootDevices[1]->getRootDeviceEnvironmentRef().getMutableHardwareInfo()->caps.queryPeerAccess = false;

    uint32_t queryCalled = 0;
    auto queryPeerAccess = [&queryCalled](Device &device, Device &peerDevice, GraphicsAllocation **probeAllocPtr, uint64_t *handle) -> bool {
        queryCalled++;
        return true;
    };
    for (auto &device : deviceFactory.rootDevices) {
        device->queryPeerAccessFunc = queryPeerAccess;
    }

    MockDevice::initializePeerAccessForDevices(rootDevices);

    EXPECT_EQ(0u, queryCalled);

    EXPECT_FALSE(rootDevices[0]->hasAnyPeerAccess().has_value());
    EXPECT_FALSE(rootDevices[1]->hasAnyPeerAccess().has_value());
}

TEST(DevicePeerAccessInitializationTest, givenMemoryAllocationWhenInitializePeerAccessForDevicesThenFreeAllocation) {
    UltDeviceFactory deviceFactory{4, 0};
    std::vector<NEO::Device *> rootDevices = {deviceFactory.rootDevices[0], deviceFactory.rootDevices[1], deviceFactory.rootDevices[2], deviceFactory.rootDevices[3]};

    rootDevices[0]->getRootDeviceEnvironmentRef().getMutableHardwareInfo()->caps.queryPeerAccess = true;
    rootDevices[1]->getRootDeviceEnvironmentRef().getMutableHardwareInfo()->caps.queryPeerAccess = true;
    rootDevices[2]->getRootDeviceEnvironmentRef().getMutableHardwareInfo()->caps.queryPeerAccess = true;
    rootDevices[3]->getRootDeviceEnvironmentRef().getMutableHardwareInfo()->caps.queryPeerAccess = true;

    auto memoryManager = static_cast<MockMemoryManager *>(rootDevices[0]->getMemoryManager());

    uint32_t queryCalled = 0;

    auto queryPeerAccess = [&queryCalled](Device &device, Device &peerDevice, GraphicsAllocation **probeAllocPtr, uint64_t *handle) -> bool {
        queryCalled++;

        if (*probeAllocPtr == nullptr) {
            AllocationProperties properties{device.getRootDeviceIndex(), MemoryConstants::pageSize, AllocationType::buffer, device.getDeviceBitfield()};
            *probeAllocPtr = device.getMemoryManager()->allocateGraphicsMemoryWithProperties(properties);
        }
        return true;
    };
    for (auto &device : deviceFactory.rootDevices) {
        device->queryPeerAccessFunc = queryPeerAccess;
    }

    const uint32_t freeCalledBefore = memoryManager->freeGraphicsMemoryCalled.load();
    MockDevice::initializePeerAccessForDevices(rootDevices);

    // Each unique device pair is queried once (6 pairs for 4 devices), and the probe allocation is freed once per probing device
    EXPECT_EQ(6u, queryCalled);
    EXPECT_EQ(freeCalledBefore + 3u, memoryManager->freeGraphicsMemoryCalled.load());
}

HWTEST2_F(DeviceTests, givenSkipHpBcsInitializationWhenDeviceCreatedThenHpCopyEngineIsNotCreated, IsAtLeastXe3pCore) {
    HardwareInfo hwInfo = *defaultHwInfo;

    DebugManagerStateRestore dbgRestorer;
    debugManager.flags.ContextGroupSize.set(5);
    debugManager.flags.SkipHpBcsInitialization.set(true);

    hwInfo.featureTable.flags.ftrCCSNode = true;
    hwInfo.capabilityTable.defaultEngineType = aub_stream::ENGINE_CCS;
    hwInfo.gtSystemInfo.CCSInfo.NumberOfCCSEnabled = 1;
    hwInfo.capabilityTable.blitterOperationsSupported = true;
    hwInfo.featureTable.ftrBcsInfo = 0b111;

    auto executionEnvironment = std::unique_ptr<ExecutionEnvironment>(NEO::MockDevice::prepareExecutionEnvironment(&hwInfo, 0u));
    const auto &gfxCoreHelper = executionEnvironment->rootDeviceEnvironments[0]->getHelper<GfxCoreHelper>();

    auto hpEngine = gfxCoreHelper.getDefaultHpCopyEngine(hwInfo);
    EXPECT_EQ(hpEngine, aub_stream::EngineType::NUM_ENGINES);

    auto device = std::unique_ptr<MockDevice>(MockDevice::createWithExecutionEnvironment<MockDevice>(&hwInfo, executionEnvironment.release(), 0));

    EXPECT_EQ(nullptr, device->getHpCopyEngine());
}

HWTEST2_F(DeviceTests, givenCriWhenDeviceCreatedThenHpCopyEngineIsNotCreatedAndEachCopyEngineHasRegularAndHighPriorityContexts, IsCRI) {
    HardwareInfo hwInfo = *defaultHwInfo;

    DebugManagerStateRestore dbgRestorer;
    debugManager.flags.ContextGroupSize.set(64);

    hwInfo.featureTable.flags.ftrCCSNode = true;
    hwInfo.capabilityTable.defaultEngineType = aub_stream::ENGINE_CCS;
    hwInfo.gtSystemInfo.CCSInfo.NumberOfCCSEnabled = 1;
    hwInfo.capabilityTable.blitterOperationsSupported = true;
    hwInfo.featureTable.ftrBcsInfo = 0b1111;

    auto device = std::unique_ptr<MockDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(&hwInfo, 0));

    EXPECT_EQ(aub_stream::EngineType::NUM_ENGINES, device->getGfxCoreHelper().getDefaultHpCopyEngine(hwInfo));
    EXPECT_EQ(nullptr, device->getHpCopyEngine());

    auto copyEngineGroup = device->tryGetRegularEngineGroup(EngineGroupType::copy);
    ASSERT_NE(nullptr, copyEngineGroup);
    ASSERT_EQ(3u, copyEngineGroup->engines.size());

    for (auto &engine : copyEngineGroup->engines) {
        EXPECT_FALSE(engine.osContext->isHighPriority());
        auto &secondaryEngines = device->secondaryEngines[engine.getEngineType()];
        EXPECT_EQ(64u, secondaryEngines.engines.size());
        EXPECT_EQ(60u, secondaryEngines.regularEnginesTotal);
        EXPECT_EQ(4u, secondaryEngines.highPriorityEnginesTotal);
    }
}

HWTEST2_F(DeviceTests, givenNoDedicatedHpCopyEngineAndTwoCopyEnginesWhenDeviceCreatedThenEachCopyEngineUsesWholeContextGroupWithRegularAndHighPriorityContexts, IsAtLeastXe3pCore) {
    struct ContextGroupConfig {
        int32_t contextGroupSize;
        uint32_t expectedContextCount;
        uint32_t expectedRegularContextCount;
        uint32_t expectedHighPriorityContextCount;
    };
    const ContextGroupConfig configs[] = {
        {8, 8u, 4u, 4u},
        {2, 2u, 1u, 1u},
    };

    HardwareInfo hwInfo = *defaultHwInfo;
    hwInfo.featureTable.flags.ftrCCSNode = true;
    hwInfo.capabilityTable.defaultEngineType = aub_stream::ENGINE_CCS;
    hwInfo.gtSystemInfo.CCSInfo.NumberOfCCSEnabled = 1;
    hwInfo.capabilityTable.blitterOperationsSupported = true;
    hwInfo.featureTable.ftrBcsInfo = 0b110;

    for (const auto &config : configs) {
        DebugManagerStateRestore dbgRestorer;
        debugManager.flags.ContextGroupSize.set(config.contextGroupSize);
        debugManager.flags.SkipHpBcsInitialization.set(1);

        auto device = std::unique_ptr<MockDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(&hwInfo, 0));

        EXPECT_EQ(nullptr, device->getHpCopyEngine());

        for (auto engineType : {aub_stream::ENGINE_BCS1, aub_stream::ENGINE_BCS2}) {
            auto secondaryEnginesIt = device->secondaryEngines.find(engineType);
            ASSERT_NE(device->secondaryEngines.end(), secondaryEnginesIt);
            auto &secondaryEngines = secondaryEnginesIt->second;
            EXPECT_EQ(config.expectedContextCount, secondaryEngines.engines.size());
            EXPECT_EQ(config.expectedRegularContextCount, secondaryEngines.regularEnginesTotal);
            EXPECT_EQ(config.expectedHighPriorityContextCount, secondaryEngines.highPriorityEnginesTotal);
        }
    }
}

HWTEST2_F(DeviceTests, givenNoDedicatedHpCopyEngineWhenAcquiringSecondaryContextsThenHighPriorityCopyContextInUseIsSetOnlyByHighPriorityCopyContext, IsAtLeastXe3pCore) {
    DebugManagerStateRestore dbgRestorer;
    debugManager.flags.ContextGroupSize.set(8);
    debugManager.flags.SkipHpBcsInitialization.set(1);

    HardwareInfo hwInfo = *defaultHwInfo;
    hwInfo.featureTable.flags.ftrCCSNode = true;
    hwInfo.capabilityTable.defaultEngineType = aub_stream::ENGINE_CCS;
    hwInfo.gtSystemInfo.CCSInfo.NumberOfCCSEnabled = 1;
    hwInfo.capabilityTable.blitterOperationsSupported = true;
    hwInfo.featureTable.ftrBcsInfo = 0b110;

    auto device = std::unique_ptr<MockDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(&hwInfo, 0));
    ASSERT_EQ(nullptr, device->getHpCopyEngine());
    ASSERT_TRUE(device->secondaryEngines.contains(aub_stream::ENGINE_BCS1));
    ASSERT_TRUE(device->secondaryEngines.contains(aub_stream::ENGINE_CCS));

    const auto &rootDeviceEnvironment = device->getRootDeviceEnvironment();
    EXPECT_FALSE(rootDeviceEnvironment.isHighPriorityCopyContextInUse());

    EXPECT_NE(nullptr, device->getSecondaryEngineCsr({aub_stream::ENGINE_BCS1, EngineUsage::regular}, std::nullopt));
    EXPECT_FALSE(rootDeviceEnvironment.isHighPriorityCopyContextInUse());

    EXPECT_NE(nullptr, device->getSecondaryEngineCsr({aub_stream::ENGINE_CCS, EngineUsage::highPriority}, std::nullopt));
    EXPECT_FALSE(rootDeviceEnvironment.isHighPriorityCopyContextInUse());

    EXPECT_NE(nullptr, device->getSecondaryEngineCsr({aub_stream::ENGINE_BCS1, EngineUsage::highPriority}, std::nullopt));
    EXPECT_TRUE(rootDeviceEnvironment.isHighPriorityCopyContextInUse());
}

namespace {
class MockMemoryManagerWithUsage : public MockMemoryManager {
  public:
    static constexpr uint64_t systemMemUsedSize = 4 * MemoryConstants::gigaByte;
    static constexpr uint64_t localMemUsedSize = 8 * MemoryConstants::gigaByte;

    MockMemoryManagerWithUsage(ExecutionEnvironment &executionEnvironment, bool enableLocalMemory)
        : MockMemoryManager(executionEnvironment) {
        localMemorySupported[0] = enableLocalMemory;
    }

    uint64_t getCurrentUsedSystemSharedMemorySize(uint32_t rootDeviceIndex) override {
        return systemMemUsedSize;
    }

    uint64_t getCurrentUsedLocalMemorySize(uint32_t rootDeviceIndex, uint32_t deviceBitfield) override {
        return localMemUsedSize;
    }
};
} // namespace

TEST_F(DeviceTest, givenDeviceWithSharedSystemMemoryWhenQueryingUsableMemorySizeThenExpectValidValue) {
    auto device = std::make_unique<MockDevice>();
    auto originalMemoryManager = device->getExecutionEnvironment()->memoryManager.release();
    device->getExecutionEnvironment()->memoryManager.reset(
        new MockMemoryManagerWithUsage(*device->getExecutionEnvironment(), false));

    device->deviceInfo.globalMemSize = 16 * MemoryConstants::gigaByte;
    const uint64_t expectedUsableMemSize = device->deviceInfo.globalMemSize - MockMemoryManagerWithUsage::systemMemUsedSize;
    auto usableMemSize = device->getUsableMemorySize(0u);

    EXPECT_EQ(expectedUsableMemSize, usableMemSize);

    device->getExecutionEnvironment()->memoryManager.reset(originalMemoryManager);
}

TEST_F(DeviceTest, givenDeviceWithLocalMemoryEnabledWhenQueryingUsableMemorySizeThenExpectValidValue) {
    auto device = std::make_unique<MockDevice>();
    auto originalMemoryManager = device->getExecutionEnvironment()->memoryManager.release();
    device->getExecutionEnvironment()->memoryManager.reset(
        new MockMemoryManagerWithUsage(*device->getExecutionEnvironment(), true));

    device->deviceInfo.globalMemSize = 16 * MemoryConstants::gigaByte;
    const uint64_t expectedUsableMemSize = device->deviceInfo.globalMemSize - MockMemoryManagerWithUsage::localMemUsedSize;
    auto usableMemSize = device->getUsableMemorySize(0u);

    EXPECT_EQ(expectedUsableMemSize, usableMemSize);

    device->getExecutionEnvironment()->memoryManager.reset(originalMemoryManager);
}

TEST_F(DeviceTest, givenUsedMemoryExceedsTotalMemoryWhenQueryingUsableMemorySizeThenExpectZeroUsableMemory) {
    auto originalMemoryManager = pDevice->getExecutionEnvironment()->memoryManager.release();
    pDevice->getExecutionEnvironment()->memoryManager.reset(
        new MockMemoryManagerWithUsage(*pDevice->getExecutionEnvironment(), false));

    pDevice->deviceInfo.globalMemSize = MockMemoryManagerWithUsage::systemMemUsedSize - 1;
    auto usableMemSize = pDevice->getUsableMemorySize(0u);
    EXPECT_EQ(0u, usableMemSize);

    pDevice->getExecutionEnvironment()->memoryManager.reset(originalMemoryManager);
}

TEST_F(DeviceTest, givenUsedMemoryExceedsTotalMemoryWhenQueryingUsableMemorySizeWithRecycledMemoryThenRecycledMemoryIsSubtractedFromUsedMemoryFirst) {
    auto originalMemoryManager = pDevice->getExecutionEnvironment()->memoryManager.release();
    pDevice->getExecutionEnvironment()->memoryManager.reset(
        new MockMemoryManagerWithUsage(*pDevice->getExecutionEnvironment(), false));
    const auto usedSize = MockMemoryManagerWithUsage::systemMemUsedSize;
    pDevice->deviceInfo.globalMemSize = usedSize - MemoryConstants::megaByte;

    EXPECT_EQ(0u, pDevice->getUsableMemorySize(MemoryConstants::megaByte / 2));
    EXPECT_EQ(MemoryConstants::megaByte, pDevice->getUsableMemorySize(2 * MemoryConstants::megaByte));
    EXPECT_EQ(pDevice->deviceInfo.globalMemSize, pDevice->getUsableMemorySize(2 * usedSize));

    pDevice->getExecutionEnvironment()->memoryManager.reset(originalMemoryManager);
}

using DeviceTestRayTracing = Test<DeviceFixture>;

HWTEST2_F(DeviceTestRayTracing, WhenAllocateRTDispatchGlobalsIsCalledThenStackSizePerDssIsSetCorrectly, IsXe3pLpg) {

    pDevice->initializeRayTracing(8);
    pDevice->allocateRTDispatchGlobals(8);
    EXPECT_NE(nullptr, pDevice->getRTDispatchGlobals(3));
    RTDispatchGlobals dispatchGlobals = *reinterpret_cast<RTDispatchGlobals *>(pDevice->getRTDispatchGlobals(3)->rtDispatchGlobalsArray->getUnderlyingBuffer());

    const auto &hwInfo = pDevice->getHardwareInfo();
    auto expectedNumDSSRTStacks = std::min(RayTracingHelper::getNumRtStacksPerDss(hwInfo), 2048u);
    auto expectedSyncNumDSSRTStacks = std::min(RayTracingHelper::getNumRtStacksPerDss(hwInfo), 4096u);

    EXPECT_FALSE(hwInfo.caps.numRtStacksPerDssFixedValue);

    EXPECT_EQ(expectedNumDSSRTStacks, dispatchGlobals.numDSSRTStacks);
    EXPECT_EQ(expectedSyncNumDSSRTStacks, dispatchGlobals.syncNumDSSRTStacks);

    EXPECT_EQ(0u, dispatchGlobals.maxBVHLevels);
}

HWTEST2_F(DeviceTestRayTracing, giveSetMaxBVHLevelsWhenAllocateRTDispatchGlobalsIsCalledThenStackSizePerDssIsSetCorrectly, IsXe3pLpg) {

    DebugManagerStateRestore dbgRestorer;
    debugManager.flags.SetMaxBVHLevels.set(7);

    pDevice->initializeRayTracing(7);
    pDevice->allocateRTDispatchGlobals(7);
    EXPECT_NE(nullptr, pDevice->getRTDispatchGlobals(3));
    RTDispatchGlobals dispatchGlobals = *reinterpret_cast<RTDispatchGlobals *>(pDevice->getRTDispatchGlobals(3)->rtDispatchGlobalsArray->getUnderlyingBuffer());

    const auto &hwInfo = pDevice->getHardwareInfo();
    auto expectedNumDSSRTStacks = std::min(RayTracingHelper::getNumRtStacksPerDss(hwInfo), 2048u);
    auto expectedSyncNumDSSRTStacks = std::min(RayTracingHelper::getNumRtStacksPerDss(hwInfo), 4096u);

    EXPECT_FALSE(hwInfo.caps.numRtStacksPerDssFixedValue);

    EXPECT_EQ(expectedNumDSSRTStacks, dispatchGlobals.numDSSRTStacks);
    EXPECT_EQ(expectedSyncNumDSSRTStacks, dispatchGlobals.syncNumDSSRTStacks);
    EXPECT_EQ(7u, dispatchGlobals.maxBVHLevels);
}

TEST(DeviceTimestampPtrTest, givenTimestampMmioReadEnabledWhenCreatingDeviceThenTimestampPtrIsInitializedOnceWithDefaultEngineContext) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableTimestampMmioRead.set(1);

    struct MockDeviceTimeWithTimestampPtr : public MockDeviceTime {
        MmioTimestampPtrHelper getMmioTimestampPtrHelper(OsContext &osContext) override {
            getMmioTimestampPtrHelperCalled++;
            passedOsContext = &osContext;
            return {&timestampDwords[0], &timestampDwords[1]};
        }
        uint32_t timestampDwords[2] = {0x2u, 0x1u};
        uint32_t getMmioTimestampPtrHelperCalled = 0u;
        OsContext *passedOsContext = nullptr;
    };

    auto executionEnvironment = MockDevice::prepareExecutionEnvironment(defaultHwInfo.get(), 0u);
    auto osTime = new MockOSTime();
    auto deviceTime = new MockDeviceTimeWithTimestampPtr();
    osTime->deviceTime.reset(deviceTime);
    executionEnvironment->rootDeviceEnvironments[0]->osTime.reset(osTime);

    auto device = std::unique_ptr<MockDevice>(MockDevice::createWithExecutionEnvironment<MockDevice>(defaultHwInfo.get(), executionEnvironment, 0u));

    EXPECT_TRUE(device->getOSTime()->isTimestampMmioReadAvailable());
    EXPECT_EQ(1u, deviceTime->getMmioTimestampPtrHelperCalled);
    EXPECT_EQ(device->getDefaultEngine().osContext, deviceTime->passedOsContext);
}

TEST(MmioTimestampPtrHelperTest, givenHighDwordChangedDuringReadWhenReadingThenReadIsRepeated) {
    struct MockMmioTimestampPtrHelper : public MmioTimestampPtrHelper {
        using MmioTimestampPtrHelper::MmioTimestampPtrHelper;
        uint32_t readHighDword() const override {
            return highDwordValues[readHighDwordCalled++];
        }
        mutable uint32_t readHighDwordCalled = 0u;
        uint32_t highDwordValues[4] = {0x1u, 0x2u, 0x2u, 0x2u};
    };

    uint32_t timestampDwords[2] = {0x100u, 0x0u};
    MockMmioTimestampPtrHelper mmioTimestampPtrHelper(&timestampDwords[0], &timestampDwords[1]);

    EXPECT_EQ(0x200000100u, mmioTimestampPtrHelper.read());
    EXPECT_EQ(4u, mmioTimestampPtrHelper.readHighDwordCalled);
}

TEST(MmioTimestampPtrHelperTest, givenCounterTicksPerTimestampTickWhenReadingThenCounterValueIsConvertedToTimestampTicks) {
    uint32_t timestampDwords[2] = {0x100u, 0x2u};
    MmioTimestampPtrHelper mmioTimestampPtrHelper(&timestampDwords[0], &timestampDwords[1], 4u);

    EXPECT_EQ(0x200000100u / 4, mmioTimestampPtrHelper.read());
}

TEST(DeviceDummyAllocationTest, givenDeviceWhenCreatedThenDummyAllocationPropertiesUseRootDeviceBitfield) {
    auto executionEnvironment = new MockExecutionEnvironment(defaultHwInfo.get(), false, 1);
    auto rootDeviceEnvironment = static_cast<MockRootDeviceEnvironment *>(executionEnvironment->rootDeviceEnvironments[0].get());
    auto device = std::unique_ptr<MockDevice>(MockDevice::createWithExecutionEnvironment<MockDevice>(defaultHwInfo.get(), executionEnvironment, 0u));
    ASSERT_NE(nullptr, device);

    ASSERT_NE(nullptr, rootDeviceEnvironment->dummyBlitProperties);
    EXPECT_EQ(rootDeviceEnvironment->getRootDeviceBitfield(), rootDeviceEnvironment->dummyBlitProperties->subDevicesBitfield);
    EXPECT_NE(systemMemoryBitfield, rootDeviceEnvironment->dummyBlitProperties->subDevicesBitfield);
}
