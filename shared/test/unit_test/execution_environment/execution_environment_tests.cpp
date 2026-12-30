/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/unit_test/execution_environment/execution_environment_tests.h"

#include "shared/source/aub/aub_center.h"
#include "shared/source/built_ins/built_ins.h"
#include "shared/source/compiler_interface/compiler_interface.h"
#include "shared/source/debugger/debugger.h"
#include "shared/source/device/device.h"
#include "shared/source/device/device_group_sort_key.h"
#include "shared/source/direct_submission/direct_submission_controller.h"
#include "shared/source/execution_environment/execution_environment.h"
#include "shared/source/gmm_helper/gmm_helper.h"
#include "shared/source/helpers/driver_model_type.h"
#include "shared/source/helpers/gfx_core_helper.h"
#include "shared/source/helpers/hw_info.h"
#include "shared/source/memory_manager/deferrable_allocation_deletion.h"
#include "shared/source/memory_manager/deferred_deleter.h"
#include "shared/source/memory_manager/unified_memory_reuse_cleaner.h"
#include "shared/source/os_interface/device_factory.h"
#include "shared/source/os_interface/driver_info.h"
#include "shared/source/os_interface/os_interface.h"
#include "shared/source/os_interface/os_thread.h"
#include "shared/source/os_interface/os_time.h"
#include "shared/source/release_helpers/release_helper/release_helper.h"
#include "shared/source/utilities/logger.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/helpers/raii_gfx_core_helper.h"
#include "shared/test/common/helpers/stream_capture.h"
#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/mocks/mock_ail_configuration.h"
#include "shared/test/common/mocks/mock_allocation_properties.h"
#include "shared/test/common/mocks/mock_aub_manager.h"
#include "shared/test/common/mocks/mock_device.h"
#include "shared/test/common/mocks/mock_driver_model.h"
#include "shared/test/common/mocks/mock_execution_environment.h"
#include "shared/test/common/mocks/mock_gfx_core_helper.h"
#include "shared/test/common/mocks/mock_gmm.h"
#include "shared/test/common/mocks/mock_gmm_client_context.h"
#include "shared/test/common/mocks/mock_io_functions.h"
#include "shared/test/common/mocks/mock_memory_manager.h"
#include "shared/test/common/mocks/mock_memory_operations_handler.h"
#include "shared/test/common/mocks/mock_sip_external_lib.h"
#include "shared/test/common/mocks/mock_usm_memory_reuse_cleaner.h"
#include "shared/test/common/test_macros/hw_test.h"
#include "shared/test/common/test_macros/test.h"
#include "shared/test/common/utilities/destructor_counted.h"
#include "shared/test/unit_test/direct_submission/direct_submission_controller_mock.h"

using namespace NEO;

using RootDeviceEnvironmentSipExternalLibTest = ::testing::Test;

TEST(ExecutionEnvironment, givenDefaultConstructorWhenItIsCalledThenExecutionEnvironmentHasInitialRefCountZero) {
    ExecutionEnvironment environment;
    EXPECT_EQ(0, environment.getRefInternalCount());
    EXPECT_EQ(0, environment.getRefApiCount());
}

TEST(ExecutionEnvironment, givenUsmReusePerfLoggerWhenRequestedMoreThanOnceThenTheSameInstanceIsReturned) {
    MockExecutionEnvironment executionEnvironment;

    auto &firstLogger = executionEnvironment.getUsmReusePerfLogger();
    auto &secondLogger = executionEnvironment.getUsmReusePerfLogger();

    EXPECT_EQ(&firstLogger, &secondLogger);
}

TEST(ExecutionEnvironment, WhenCreatingDevicesThenThoseDevicesAddRefcountsToExecutionEnvironment) {
    auto executionEnvironment = new ExecutionEnvironment();

    auto expectedRefCounts = executionEnvironment->getRefInternalCount();
    auto devices = DeviceFactory::createDevices(*executionEnvironment);
    EXPECT_LE(0u, devices[0]->getNumSubDevices());
    if (devices[0]->getNumSubDevices() > 1) {
        expectedRefCounts++;
    }
    expectedRefCounts += std::max(devices[0]->getNumSubDevices(), 1u);
    EXPECT_EQ(expectedRefCounts, executionEnvironment->getRefInternalCount());
}

TEST(ExecutionEnvironment, givenDeviceCreatorWhenIsMicrosecondAdjustmendRequiredByAilThenGetMicrosecondResolutionCalled) {
    auto executionEnvironment = new ExecutionEnvironment();
    prepareDeviceEnvironments(*executionEnvironment);
    executionEnvironment->rootDeviceEnvironments[0u]->ailConfiguration.reset(new MockAILConfiguration());
    auto mockAIL = static_cast<MockAILConfiguration *>(executionEnvironment->rootDeviceEnvironments[0u]->ailConfiguration.get());
    mockAIL->adjustMicrosecondResolution = true;
    auto device = Device::create<RootDevice>(executionEnvironment, 0u);
    EXPECT_EQ(mockAIL->getMicrosecondResolutionCalledTimes, 1u);
    delete device;
}

TEST(ExecutionEnvironment, givenDeviceCreatorWhenIsMicrosecondAdjustmendRequiredByAilThenMicrosecondResolutionIsSameAsInMock) {
    auto executionEnvironment = new ExecutionEnvironment();
    prepareDeviceEnvironments(*executionEnvironment);
    executionEnvironment->rootDeviceEnvironments[0u]->ailConfiguration.reset(new MockAILConfiguration());
    auto mockAIL = static_cast<MockAILConfiguration *>(executionEnvironment->rootDeviceEnvironments[0u]->ailConfiguration.get());
    mockAIL->adjustMicrosecondResolution = true;
    uint32_t expectedResolution = 3u;
    mockAIL->mockMicrosecondResolution = expectedResolution;
    auto device = Device::create<RootDevice>(executionEnvironment, 0u);
    EXPECT_EQ(device->getMicrosecondResolution(), expectedResolution);
    delete device;
}
TEST(ExecutionEnvironment, givenDeviceCreatorWhenAilHelperIsNullThenDefaultValueReturned) {
    auto executionEnvironment = new ExecutionEnvironment();
    prepareDeviceEnvironments(*executionEnvironment);
    executionEnvironment->rootDeviceEnvironments[0u]->ailConfiguration.reset();
    uint32_t expectedResolution = 1000u;
    auto device = Device::create<RootDevice>(executionEnvironment, 0u);
    EXPECT_EQ(device->getMicrosecondResolution(), expectedResolution);
    delete device;
}

TEST(ExecutionEnvironment, givenDeviceCreatorWhenIsMicrosecondAdjustmendIsNotRequiredByAilThenGetMicrosecondResolutionIsNotCalled) {
    auto executionEnvironment = new ExecutionEnvironment();
    prepareDeviceEnvironments(*executionEnvironment);
    MockAILConfiguration mockAilConfigurationHelper;
    executionEnvironment->rootDeviceEnvironments[0u]->ailConfiguration.reset(new MockAILConfiguration());
    auto mockAIL = static_cast<MockAILConfiguration *>(executionEnvironment->rootDeviceEnvironments[0u]->ailConfiguration.get());
    mockAIL->adjustMicrosecondResolution = false;
    auto device = Device::create<RootDevice>(executionEnvironment, 0u);
    EXPECT_EQ(mockAIL->getMicrosecondResolutionCalledTimes, 0u);
    delete device;
}

TEST(ExecutionEnvironment, givenMemoryManagerIsNotInitializedInExecutionEnvironmentWhenCreatingDevicesThenEmptyDeviceVectorIsReturned) {
    class FailedInitializeMemoryManagerExecutionEnvironment : public MockExecutionEnvironment {
        bool initializeMemoryManager() override { return false; }
    };

    auto executionEnvironment = std::make_unique<FailedInitializeMemoryManagerExecutionEnvironment>();
    prepareDeviceEnvironments(*executionEnvironment);
    auto devices = DeviceFactory::createDevices(*executionEnvironment);
    EXPECT_TRUE(devices.empty());
}

TEST(ExecutionEnvironment, givenDeviceWhenItIsDestroyedThenMemoryManagerIsStillAvailable) {
    MockExecutionEnvironment executionEnvironment{};
    executionEnvironment.incRefInternal();
    executionEnvironment.initializeMemoryManager();
    std::unique_ptr<Device> device(Device::create<RootDevice>(&executionEnvironment, 0u));
    device.reset(nullptr);
    EXPECT_NE(nullptr, executionEnvironment.memoryManager);
}

TEST(RootDeviceEnvironment, givenNullptrAubManagerWhenInitializeAubCenterIsCalledThenMessErrorIsPrintedAndAbortCalled) {
    VariableBackup<bool> backupCreateAubManagerReturnsNullptr(&createAubManagerReturnsNullptr, true);
    StreamCapture capture;
    capture.captureStderr();
    MockExecutionEnvironment executionEnvironment{defaultHwInfo.get(), false, 1u};
    auto rootDeviceEnvironment = executionEnvironment.rootDeviceEnvironments[0].get();

    EXPECT_THROW(rootDeviceEnvironment->initAubCenter(true, "test.aub", CommandStreamReceiverType::aub), std::runtime_error);

    std::string output = capture.getCapturedStderr();
    EXPECT_NE(output.find("ERROR: Simulation mode detected but Aubstream is not available.\n"), std::string::npos);
}

TEST(RootDeviceEnvironment, givenExecutionEnvironmentWhenInitializeAubCenterIsCalledThenItIsReceivesCorrectInputParams) {
    MockExecutionEnvironment executionEnvironment;
    executionEnvironment.rootDeviceEnvironments[0]->setHwInfoAndInitHelpers(defaultHwInfo.get());
    auto rootDeviceEnvironment = static_cast<MockRootDeviceEnvironment *>(executionEnvironment.rootDeviceEnvironments[0].get());
    rootDeviceEnvironment->initAubCenter(true, "test.aub", CommandStreamReceiverType::aub);
    EXPECT_TRUE(rootDeviceEnvironment->initAubCenterCalled);
    EXPECT_TRUE(rootDeviceEnvironment->localMemoryEnabledReceived);
    EXPECT_STREQ(rootDeviceEnvironment->aubFileNameReceived.c_str(), "test.aub");
}

TEST(RootDeviceEnvironment, whenCreatingRootDeviceEnvironmentThenCreateOsAgnosticOsTime) {
    DebugManagerStateRestore dbgRestore;
    MockExecutionEnvironment executionEnvironment;
    executionEnvironment.rootDeviceEnvironments[0]->setHwInfoAndInitHelpers(defaultHwInfo.get());
    auto profilingTimerResolution = CommonConstants::defaultProfilingTimerResolution;

    auto rootDeviceEnvironment = static_cast<MockRootDeviceEnvironment *>(executionEnvironment.rootDeviceEnvironments[0].get());

    EXPECT_EQ(nullptr, rootDeviceEnvironment->osTime.get());
    rootDeviceEnvironment->initOsTime();

    uint64_t ts = 123;
    EXPECT_TRUE(rootDeviceEnvironment->osTime->getCpuTime(&ts));
    EXPECT_EQ(0u, ts);

    EXPECT_EQ(0u, rootDeviceEnvironment->osTime->getHostTimerResolution());

    TimeStampData tsData{1, 2};
    TimeQueryStatus error = rootDeviceEnvironment->osTime->getGpuCpuTime(&tsData);
    EXPECT_EQ(error, TimeQueryStatus::success);
    EXPECT_EQ(0u, tsData.gpuTimeStamp);

    EXPECT_EQ(profilingTimerResolution, rootDeviceEnvironment->osTime->getDynamicDeviceTimerResolution());
    EXPECT_EQ(static_cast<uint64_t>(1000000000.0 / OSTime::getDeviceTimerResolution()), rootDeviceEnvironment->osTime->getDynamicDeviceTimerClock());

    struct MockOSTime : public OSTime {
        using OSTime::deviceTime;
    };
    auto deviceTime = static_cast<MockOSTime *>(rootDeviceEnvironment->osTime.get())->deviceTime.get();
    EXPECT_TRUE(deviceTime->isTimestampsRefreshEnabled());
    debugManager.flags.EnableReusingGpuTimestamps.set(0);
    EXPECT_FALSE(deviceTime->isTimestampsRefreshEnabled());
}

TEST(RootDeviceEnvironment, givenExecutionEnvironmentWhenInitializeAubCenterIsCalledThenItIsInitializedOnce) {
    MockExecutionEnvironment executionEnvironment{defaultHwInfo.get(), false, 1u};
    auto rootDeviceEnvironment = executionEnvironment.rootDeviceEnvironments[0].get();
    rootDeviceEnvironment->initAubCenter(false, "", CommandStreamReceiverType::aub);
    auto currentAubCenter = rootDeviceEnvironment->aubCenter.get();
    EXPECT_NE(nullptr, currentAubCenter);
    rootDeviceEnvironment->initAubCenter(false, "", CommandStreamReceiverType::aub);
    EXPECT_EQ(currentAubCenter, rootDeviceEnvironment->aubCenter.get());
}
TEST(RootDeviceEnvironment, givenRootExecutionEnvironmentWhenGetAssertHandlerIsCalledThenItIsInitializedOnce) {
    const HardwareInfo *hwInfo = defaultHwInfo.get();
    auto device = std::unique_ptr<Device>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(hwInfo));
    auto executionEnvironment = device->getExecutionEnvironment();
    auto rootDeviceEnvironment = executionEnvironment->rootDeviceEnvironments[0].get();
    auto assertHandler = rootDeviceEnvironment->getAssertHandler(device.get());

    EXPECT_NE(nullptr, assertHandler);
    EXPECT_EQ(assertHandler, rootDeviceEnvironment->getAssertHandler(device.get()));
}

TEST(RootDeviceEnvironment, givenEnableAILFlagSetToFalseWhenInitializingAILConfigurationThenSkipInitializingIt) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableAIL.set(false);

    MockExecutionEnvironment executionEnvironment;
    auto rootDeviceEnvironment = static_cast<MockRootDeviceEnvironment *>(executionEnvironment.rootDeviceEnvironments[0].get());
    ASSERT_EQ(nullptr, rootDeviceEnvironment->ailConfiguration);
    rootDeviceEnvironment->initAilConfiguration();
    EXPECT_EQ(nullptr, rootDeviceEnvironment->ailConfiguration);
}

TEST(ExecutionEnvironment, givenExecutionEnvironmentWhenInitializeMemoryManagerIsCalledThenLocalMemorySupportedInMemoryManagerHasCorrectValue) {
    const HardwareInfo *hwInfo = defaultHwInfo.get();
    auto device = std::unique_ptr<Device>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(hwInfo));
    auto executionEnvironment = device->getExecutionEnvironment();
    auto &gfxCoreHelper = device->getGfxCoreHelper();
    auto enableLocalMemory = gfxCoreHelper.getEnableLocalMemory(*hwInfo);
    executionEnvironment->initializeMemoryManager();
    EXPECT_EQ(enableLocalMemory, executionEnvironment->memoryManager->isLocalMemorySupported(device->getRootDeviceIndex()));
}

TEST(ExecutionEnvironment, givenEnableDirectSubmissionControllerSetWhenInitializeDirectSubmissionControllerThenNotNull) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableDirectSubmissionController.set(1);

    VariableBackup<decltype(NEO::Thread::createFunc)> funcBackup{&NEO::Thread::createFunc, [](void *(*func)(void *), void *arg) -> std::unique_ptr<Thread> { return nullptr; }};
    MockExecutionEnvironment executionEnvironment{};
    auto controller = executionEnvironment.initializeDirectSubmissionController();

    EXPECT_NE(controller, nullptr);
}

TEST(ExecutionEnvironment, givenSetCsrFlagSetWhenInitializeDirectSubmissionControllerThenNull) {
    DebugManagerStateRestore restorer;
    debugManager.flags.SetCommandStreamReceiver.set(1);

    MockExecutionEnvironment executionEnvironment{};
    auto controller = executionEnvironment.initializeDirectSubmissionController();

    EXPECT_EQ(controller, nullptr);
}

TEST(ExecutionEnvironment, givenSupportedControllerAndTbxCsrWithDirectSubmissionInSimulationModeWhenInitializeDirectSubmissionControllerThenNotNull) {
    DebugManagerStateRestore restorer;
    debugManager.flags.SetCommandStreamReceiver.set(static_cast<int32_t>(CommandStreamReceiverType::tbx));

    VariableBackup<bool> supportedBackup{&mockDirectSubmissionControllerSupported, true};
    VariableBackup<decltype(NEO::Thread::createFunc)> funcBackup{&NEO::Thread::createFunc, [](void *(*func)(void *), void *arg) -> std::unique_ptr<Thread> { return nullptr; }};
    MockExecutionEnvironment executionEnvironment{};
    auto controller = executionEnvironment.initializeDirectSubmissionController();

    EXPECT_NE(controller, nullptr);
}

TEST(ExecutionEnvironment, givenSupportedControllerAndTbxCsrWithDirectSubmissionInSimulationModeDisabledWhenInitializeDirectSubmissionControllerThenNull) {
    DebugManagerStateRestore restorer;
    debugManager.flags.SetCommandStreamReceiver.set(static_cast<int32_t>(CommandStreamReceiverType::tbx));
    debugManager.flags.EnableDirectSubmissionInSimulationMode.set(0);

    VariableBackup<bool> supportedBackup{&mockDirectSubmissionControllerSupported, true};
    MockExecutionEnvironment executionEnvironment{};
    auto controller = executionEnvironment.initializeDirectSubmissionController();

    EXPECT_EQ(controller, nullptr);
}

TEST(ExecutionEnvironment, givenEnableDirectSubmissionControllerSetZeroWhenInitializeDirectSubmissionControllerThenNull) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableDirectSubmissionController.set(0);

    MockExecutionEnvironment executionEnvironment{};
    auto controller = executionEnvironment.initializeDirectSubmissionController();

    EXPECT_EQ(controller, nullptr);
}

TEST(ExecutionEnvironment, givenExperimentalUSMAllocationReuseCleanerSetWhenInitializeUnifiedMemoryReuseCleanerThenNotNull) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ExperimentalUSMAllocationReuseCleaner.set(1);

    VariableBackup<decltype(NEO::Thread::createFunc)> funcBackup{&NEO::Thread::createFunc, [](void *(*func)(void *), void *arg) -> std::unique_ptr<Thread> { return nullptr; }};
    MockExecutionEnvironment executionEnvironment{};
    executionEnvironment.initializeUnifiedMemoryReuseCleaner(true);
    auto cleaner = executionEnvironment.unifiedMemoryReuseCleaner.get();

    EXPECT_NE(cleaner, nullptr);
    executionEnvironment.initializeUnifiedMemoryReuseCleaner(true);
    EXPECT_EQ(cleaner, executionEnvironment.unifiedMemoryReuseCleaner.get());
}

TEST(ExecutionEnvironment, givenExperimentalUSMAllocationReuseCleanerSetZeroWhenInitializeUnifiedMemoryReuseCleanerThenNull) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ExperimentalUSMAllocationReuseCleaner.set(0);

    MockExecutionEnvironment executionEnvironment{};
    executionEnvironment.initializeUnifiedMemoryReuseCleaner(true);

    EXPECT_EQ(nullptr, executionEnvironment.unifiedMemoryReuseCleaner.get());
}

TEST(ExecutionEnvironment, givenExperimentalUSMAllocationReuseCleanerSetAndNotEnabledWhenInitializeUnifiedMemoryReuseCleanerThenForceInit) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ExperimentalUSMAllocationReuseCleaner.set(1);

    VariableBackup<decltype(NEO::Thread::createFunc)> funcBackup{&NEO::Thread::createFunc, [](void *(*func)(void *), void *arg) -> std::unique_ptr<Thread> { return nullptr; }};
    MockExecutionEnvironment executionEnvironment{};
    executionEnvironment.initializeUnifiedMemoryReuseCleaner(false);
    auto cleaner = executionEnvironment.unifiedMemoryReuseCleaner.get();

    EXPECT_NE(cleaner, nullptr);
}

TEST(ExecutionEnvironment, givenDirectSubmissionLightEnabledWhenInitializeUnifiedMemoryReuseCleanerThenCleanerIsCreated) {
    VariableBackup<bool> supportedBackup{&mockUnifiedMemoryReuseCleanerSupported, true};
    VariableBackup<decltype(NEO::Thread::createFunc)> funcBackup{&NEO::Thread::createFunc, [](void *(*func)(void *), void *arg) -> std::unique_ptr<Thread> { return nullptr; }};
    MockExecutionEnvironment executionEnvironment{};
    executionEnvironment.initializeUnifiedMemoryReuseCleaner(true);

    EXPECT_NE(nullptr, executionEnvironment.unifiedMemoryReuseCleaner.get());
}

TEST(ExecutionEnvironment, givenNeoCalEnabledWhenCreateExecutionEnvironmentThenSetDebugVariables) {
    DebugManagerStateRestore restorer;
    debugManager.flags.NEO_CAL_ENABLED.set(1);
    DebugVariables expected = debugManager.flags;
    expected.UseKmdMigration.set(0);
    expected.SplitBcsSize.set(256);

    ExecutionEnvironment exeEnv;

    EXPECT_TRUE(expected == debugManager.flags);
}

TEST(ExecutionEnvironment, givenEnvVarUsedInCalConfigAlsoSetByAppWhenCreateExecutionEnvironmentThenRespectAppSetting) {
    constexpr int32_t appCommandBufferAlignment = 12345;
    DebugManagerStateRestore restorer;
    debugManager.flags.NEO_CAL_ENABLED.set(1);
    debugManager.flags.ForceCommandBufferAlignment.set(appCommandBufferAlignment);
    ExecutionEnvironment exeEnv;

    EXPECT_EQ(debugManager.flags.ForceCommandBufferAlignment.get(), appCommandBufferAlignment);
}

TEST(ExecutionEnvironment, givenLeoPlatformKeysAddedInDiscoveryOrderThenTheyAreReportedInDeviceGroupOrder) {
    MockExecutionEnvironment executionEnvironment{};

    HardwareInfo integrated = *defaultHwInfo;
    integrated.platform.eProductFamily = IGFX_ALDERLAKE_S;
    integrated.capabilityTable.isIntegratedDevice = true;

    HardwareInfo discrete = *defaultHwInfo;
    discrete.platform.eProductFamily = IGFX_DG2;
    discrete.capabilityTable.isIntegratedDevice = false;

    executionEnvironment.addLeoPlatformKey(integrated);
    executionEnvironment.addLeoPlatformKey(discrete);

    const auto &keys = executionEnvironment.getLeoPlatformKeys();
    ASSERT_EQ(2u, keys.size());
    EXPECT_FALSE(keys[0].isIntegratedDevice);
    EXPECT_EQ(IGFX_DG2, keys[0].productFamily);
    EXPECT_TRUE(keys[1].isIntegratedDevice);
    EXPECT_EQ(IGFX_ALDERLAKE_S, keys[1].productFamily);
}

TEST(ExecutionEnvironment, givenLeoPlatformKeyAddedTwiceForSameProductFamilyThenItIsRecordedOnce) {
    MockExecutionEnvironment executionEnvironment{};

    HardwareInfo hwInfo = *defaultHwInfo;
    hwInfo.platform.eProductFamily = IGFX_DG2;

    executionEnvironment.addLeoPlatformKey(hwInfo);
    executionEnvironment.addLeoPlatformKey(hwInfo);

    EXPECT_EQ(1u, executionEnvironment.getLeoPlatformKeys().size());
}

TEST(ExecutionEnvironment, givenExecutionEnvironmentWhenInitializeMemoryManagerIsCalledThenItIsInitialized) {
    MockExecutionEnvironment executionEnvironment{};
    executionEnvironment.initializeMemoryManager();
    ASSERT_NE(nullptr, executionEnvironment.memoryManager);
    EXPECT_TRUE(executionEnvironment.memoryManager->isInitialized());
    EXPECT_NE(0u, executionEnvironment.memoryManager->usmReuseInfo.getMaxAllocationsSavedForReuseSize());
}

namespace {
struct UsmReusePerfLoggerMembers {
    std::once_flag onceFlag;
    std::unique_ptr<UsmReusePerfLogger> logger;
};
} // namespace

static_assert(sizeof(ExecutionEnvironment) == sizeof(std::unique_ptr<MemoryManager>) +
                                                  sizeof(UsmReusePerfLoggerMembers) +
                                                  sizeof(std::unique_ptr<DirectSubmissionController>) +
                                                  sizeof(std::unique_ptr<UnifiedMemoryReuseCleaner>) +
                                                  sizeof(std::unique_ptr<OsEnvironment>) +
                                                  sizeof(std::vector<std::unique_ptr<RootDeviceEnvironment>>) +
                                                  sizeof(std::unordered_map<uint32_t, std::tuple<uint32_t, uint32_t, uint32_t>>) +
                                                  sizeof(std::unordered_map<std::thread::id, std::string>) +
                                                  2 * sizeof(std::mutex) +
                                                  3 * sizeof(bool) +
                                                  sizeof(std::optional<bool>) +
                                                  sizeof(DeviceHierarchyMode) +
                                                  sizeof(DebuggingMode) +
                                                  sizeof(std::unordered_map<uint32_t, uint32_t>) +
                                                  sizeof(std::mutex) +
                                                  sizeof(std::vector<std::tuple<std::string, uint32_t>>) +
                                                  sizeof(std::mutex) +
                                                  sizeof(std::vector<DeviceGroupSortKey>) +
                                                  (is64bit ? 19 : 15),
              "New members detected in ExecutionEnvironment, please ensure that destruction sequence of objects is correct");

TEST(ExecutionEnvironment, givenExecutionEnvironmentWithVariousMembersWhenItIsDestroyedThenDeleteSequenceIsSpecified) {
    uint32_t destructorId = 0u;

    struct MemoryManagerMock : public DestructorCounted<MockMemoryManager, 8> {
        MemoryManagerMock(uint32_t &destructorId, ExecutionEnvironment &executionEnvironment) : DestructorCounted(destructorId, executionEnvironment) {
            callBaseAllocateGraphicsMemoryForNonSvmHostPtr = false;
            callBasePopulateOsHandles = false;
        }
    };
    struct UnifiedMemoryReuseCleanerMock : public DestructorCounted<UnifiedMemoryReuseCleaner, 7> {
        UnifiedMemoryReuseCleanerMock(uint32_t &destructorId) : DestructorCounted(destructorId, false) {}
    };
    struct DirectSubmissionControllerMock : public DestructorCounted<DirectSubmissionController, 6> {
        DirectSubmissionControllerMock(uint32_t &destructorId) : DestructorCounted(destructorId) {}
    };
    struct GmmHelperMock : public DestructorCounted<GmmHelper, 5> {
        GmmHelperMock(uint32_t &destructorId, const RootDeviceEnvironment &rootDeviceEnvironment) : DestructorCounted(destructorId, rootDeviceEnvironment, GmmHelper::createGmmContextWrapperFunc(rootDeviceEnvironment)) {}
    };
    struct OsInterfaceMock : public DestructorCounted<OSInterface, 4> {
        OsInterfaceMock(uint32_t &destructorId) : DestructorCounted(destructorId) {}
    };
    struct MemoryOperationsHandlerMock : public DestructorCounted<MockMemoryOperationsHandler, 3> {
        MemoryOperationsHandlerMock(uint32_t &destructorId) : DestructorCounted(destructorId) {}
    };
    struct AubCenterMock : public DestructorCounted<AubCenter, 2> {
        AubCenterMock(uint32_t &destructorId, const RootDeviceEnvironment &rootDeviceEnvironment) : DestructorCounted(destructorId, rootDeviceEnvironment, false, "", CommandStreamReceiverType::aub) {}
    };
    struct CompilerInterfaceMock : public DestructorCounted<CompilerInterface, 1> {
        CompilerInterfaceMock(uint32_t &destructorId) : DestructorCounted(destructorId) {}
    };
    struct BuiltinsMock : public DestructorCounted<BuiltIns, 0> {
        BuiltinsMock(uint32_t &destructorId) : DestructorCounted(destructorId) {}
    };

    auto executionEnvironment = std::make_unique<MockExecutionEnvironment>();
    executionEnvironment->rootDeviceEnvironments[0]->gmmHelper = std::make_unique<GmmHelperMock>(destructorId, *executionEnvironment->rootDeviceEnvironments[0]);
    executionEnvironment->rootDeviceEnvironments[0]->osInterface = std::make_unique<OsInterfaceMock>(destructorId);
    executionEnvironment->rootDeviceEnvironments[0]->memoryOperationsInterface = std::make_unique<MemoryOperationsHandlerMock>(destructorId);
    executionEnvironment->memoryManager = std::make_unique<MemoryManagerMock>(destructorId, *executionEnvironment);
    executionEnvironment->rootDeviceEnvironments[0]->aubCenter = std::make_unique<AubCenterMock>(destructorId, *executionEnvironment->rootDeviceEnvironments[0]);
    executionEnvironment->rootDeviceEnvironments[0]->builtins = std::make_unique<BuiltinsMock>(destructorId);
    executionEnvironment->rootDeviceEnvironments[0]->compilerInterface = std::make_unique<CompilerInterfaceMock>(destructorId);
    executionEnvironment->directSubmissionController = std::make_unique<DirectSubmissionControllerMock>(destructorId);
    executionEnvironment->unifiedMemoryReuseCleaner = std::make_unique<UnifiedMemoryReuseCleanerMock>(destructorId);

    executionEnvironment.reset(nullptr);
    EXPECT_EQ(9u, destructorId);
}

TEST(ExecutionEnvironment, givenMultipleRootDevicesWhenTheyAreCreatedThenReuseMemoryManager) {
    ExecutionEnvironment executionEnvironment{};
    executionEnvironment.incRefInternal();
    executionEnvironment.prepareRootDeviceEnvironments(2);
    for (auto i = 0u; i < executionEnvironment.rootDeviceEnvironments.size(); i++) {
        executionEnvironment.rootDeviceEnvironments[i]->setHwInfoAndInitHelpers(defaultHwInfo.get());
        executionEnvironment.rootDeviceEnvironments[i]->initGmm();
    }
    executionEnvironment.calculateMaxOsContextCount();

    std::unique_ptr<MockDevice> device(Device::create<MockDevice>(&executionEnvironment, 0u));
    auto &commandStreamReceiver = device->getGpgpuCommandStreamReceiver();
    auto memoryManager = device->getMemoryManager();

    std::unique_ptr<MockDevice> device2(Device::create<MockDevice>(&executionEnvironment, 1u));
    EXPECT_NE(&commandStreamReceiver, &device2->getGpgpuCommandStreamReceiver());
    EXPECT_EQ(memoryManager, device2->getMemoryManager());
}

uint32_t isDriverAvailableCounter = 0u;

class DefaultDriverModelMock : public MockDriverModel {
  public:
    DefaultDriverModelMock(DriverModelType driverModelType) : MockDriverModel(driverModelType) {
    }

    bool isDriverAvailable() override {
        isDriverAvailableCounter++;
        return true;
    }
    void setGmmInputArgs(void *args) override {
    }

    uint32_t getDeviceHandle() const override {
        return 0;
    }

    PhysicalDevicePciBusInfo getPciBusInfo() const override {
        return {};
    }
    PhysicalDevicePciSpeedInfo getPciSpeedInfo() const override {
        return {};
    }

    bool skipResourceCleanup() const {
        return skipResourceCleanupVar;
    }

    bool isGpuHangDetected(OsContext &osContext) override {
        return false;
    }
};

TEST(ExecutionEnvironment, givenRootDeviceWhenPrepareForCleanupThenIsDriverAvailableIsCalled) {
    VariableBackup<uint32_t> varBackup{&isDriverAvailableCounter, 0u};
    ExecutionEnvironment executionEnvironment{};

    std::unique_ptr<OSInterface> osInterface = std::make_unique<OSInterface>();
    osInterface->setDriverModel(std::make_unique<DefaultDriverModelMock>(DriverModelType::unknown));

    executionEnvironment.prepareRootDeviceEnvironments(1);
    executionEnvironment.rootDeviceEnvironments[0]->osInterface = std::move(osInterface);

    executionEnvironment.prepareForCleanup();

    EXPECT_EQ(1u, isDriverAvailableCounter);

    executionEnvironment.rootDeviceEnvironments[0]->osInterface->setDriverModel(std::make_unique<DefaultDriverModelMock>(DriverModelType::unknown));
}

TEST(ExecutionEnvironment, givenUnproperSetCsrFlagValueWhenInitializingMemoryManagerThenCreateDefaultMemoryManager) {
    DebugManagerStateRestore restorer;
    debugManager.flags.SetCommandStreamReceiver.set(10);

    auto executionEnvironment = std::make_unique<MockExecutionEnvironment>(defaultHwInfo.get());
    executionEnvironment->initializeMemoryManager();
    EXPECT_NE(nullptr, executionEnvironment->memoryManager);
}

TEST(ExecutionEnvironment, whenCalculateMaxOsContexCountThenGlobalVariableHasProperValue) {
    DebugManagerStateRestore restore;
    debugManager.flags.ContextGroupSize.set(0);
    VariableBackup<uint32_t> osContextCountBackup(&MemoryManager::maxOsContextCount, 0);
    uint32_t numRootDevices = 17u;
    uint32_t expectedOsContextCount = 0u;
    uint32_t expectedOsContextCountForCcs = 0u;

    {
        MockExecutionEnvironment executionEnvironment(nullptr, true, numRootDevices);

        for (const auto &rootDeviceEnvironment : executionEnvironment.rootDeviceEnvironments) {
            auto hwInfo = rootDeviceEnvironment->getHardwareInfo();
            auto &gfxCoreHelper = rootDeviceEnvironment->getHelper<GfxCoreHelper>();
            auto osContextCount = gfxCoreHelper.getGpgpuEngineInstances(*rootDeviceEnvironment).size();
            auto subDevicesCount = GfxCoreHelper::getSubDevicesCount(hwInfo);
            bool hasRootCsr = subDevicesCount > 1;
            auto ccsCount = hwInfo->gtSystemInfo.CCSInfo.NumberOfCCSEnabled;

            expectedOsContextCount += static_cast<uint32_t>(osContextCount * subDevicesCount + hasRootCsr);

            if (ccsCount > 1) {
                expectedOsContextCountForCcs += ccsCount * subDevicesCount;
            }
        }

        EXPECT_EQ(expectedOsContextCount, MemoryManager::maxOsContextCount);
    }

    {
        MockExecutionEnvironment executionEnvironment(nullptr, true, numRootDevices);

        EXPECT_EQ(expectedOsContextCount + expectedOsContextCountForCcs, MemoryManager::maxOsContextCount);
    }
}

TEST(ExecutionEnvironment, givenCorrectZeAffinityMaskWithFlatOrCombinedHierarchyThenMapOfSubDeviceIndicesIsSet) {
    DebugManagerStateRestore restore;

    debugManager.flags.CreateMultipleSubDevices.set(4);
    debugManager.flags.ZE_AFFINITY_MASK.set("3");
    debugManager.flags.SetCommandStreamReceiver.set(1);

    auto hwInfo = *defaultHwInfo;

    DeviceHierarchyMode deviceHierarchyModes[] = {DeviceHierarchyMode::flat, DeviceHierarchyMode::combined};
    for (auto deviceHierarchyMode : deviceHierarchyModes) {
        MockExecutionEnvironment executionEnvironment(&hwInfo);
        executionEnvironment.incRefInternal();
        executionEnvironment.setDeviceHierarchyMode(deviceHierarchyMode);

        DeviceFactory::createDevices(executionEnvironment);

        EXPECT_FALSE(executionEnvironment.mapOfSubDeviceIndices.empty());
    }
}

TEST(ExecutionEnvironment, givenIncorrectZeAffinityMaskWithFlatOrCombinedHierarchyThenMapOfSubDeviceIndicesIsEmpty) {
    DebugManagerStateRestore restore;

    debugManager.flags.CreateMultipleSubDevices.set(4);
    debugManager.flags.ZE_AFFINITY_MASK.set("4");
    debugManager.flags.SetCommandStreamReceiver.set(1);

    auto hwInfo = *defaultHwInfo;

    DeviceHierarchyMode deviceHierarchyModes[] = {DeviceHierarchyMode::flat, DeviceHierarchyMode::combined};
    for (auto deviceHierarchyMode : deviceHierarchyModes) {
        MockExecutionEnvironment executionEnvironment(&hwInfo);
        executionEnvironment.incRefInternal();
        executionEnvironment.setDeviceHierarchyMode(deviceHierarchyMode);

        DeviceFactory::createDevices(executionEnvironment);

        EXPECT_TRUE(executionEnvironment.mapOfSubDeviceIndices.empty());
    }
}

TEST(ExecutionEnvironment, givenZeAffinityMaskWithInvalidEntriesWhenParsingAffinityMaskThenOnlyValidEntriesSelectDevices) {
    DebugManagerStateRestore restore;
    debugManager.flags.CreateMultipleSubDevices.set(2);

    struct TestCase {
        const char *mask;
        size_t expectedRootDevicesComposite;
        size_t expectedRootDevicesFlat;
    };
    const TestCase testCases[] = {
        {"a,1", 1u, 1u},
        {"0,,1", 2u, 1u},
        {"99999999999999999999,1", 1u, 1u},
        {"4294967296,1", 1u, 1u},
        {"0x1", 1u, 1u},
        {"0.a,1", 1u, 1u},
        {"0.4294967296,1", 1u, 1u},
        {"0.0.0.0,1", 1u, 1u},
    };

    for (const auto &testCase : testCases) {
        debugManager.flags.ZE_AFFINITY_MASK.set(testCase.mask);
        for (auto deviceHierarchyMode : {DeviceHierarchyMode::composite, DeviceHierarchyMode::flat}) {
            MockExecutionEnvironment executionEnvironment(defaultHwInfo.get(), true, 2u);
            executionEnvironment.setDeviceHierarchyMode(deviceHierarchyMode);

            executionEnvironment.parseAffinityMask();

            auto expectedRootDevices = deviceHierarchyMode == DeviceHierarchyMode::composite ? testCase.expectedRootDevicesComposite : testCase.expectedRootDevicesFlat;
            EXPECT_EQ(expectedRootDevices, executionEnvironment.rootDeviceEnvironments.size()) << "Failed for mask: " << testCase.mask << ", hierarchy: " << static_cast<int>(deviceHierarchyMode);
        }
    }
}

TEST(ExecutionEnvironment, givenZeAffinityMaskWithInvalidEntriesWhenParsingAffinityMaskThenErrorIsPrintedForEachInvalidEntryOnlyWithPrintDebugMessages) {
    DebugManagerStateRestore restore;
    debugManager.flags.CreateMultipleSubDevices.set(2);
    debugManager.flags.ZE_AFFINITY_MASK.set("a,,0.b,99.a,0.0.0,0.9.0.0,99999999999999999999,0.99999999999999999999,4294967296,99,0.1,1");
    const std::string message = "Error: Invalid ZE_AFFINITY_MASK format - ";

    for (auto deviceHierarchyMode : {DeviceHierarchyMode::composite, DeviceHierarchyMode::flat}) {
        for (bool printDebugMessages : {false, true}) {
            debugManager.flags.PrintDebugMessages.set(printDebugMessages);
            MockExecutionEnvironment executionEnvironment(defaultHwInfo.get(), true, 2u);
            executionEnvironment.setDeviceHierarchyMode(deviceHierarchyMode);

            StreamCapture capture;
            capture.captureStderr();
            executionEnvironment.parseAffinityMask();
            std::string output = capture.getCapturedStderr();

            if (!printDebugMessages) {
                EXPECT_EQ(std::string::npos, output.find(message));
                continue;
            }
            for (const char *invalidEntry : {"a", "", "0.b", "99.a", "0.0.0", "0.9.0.0", "99999999999999999999", "0.99999999999999999999", "4294967296"}) {
                EXPECT_NE(std::string::npos, output.find(message + invalidEntry + "\n")) << "Missing message for: " << invalidEntry << ", hierarchy: " << static_cast<int>(deviceHierarchyMode);
            }
            for (const char *acceptedEntry : {"99", "0.1", "1"}) {
                EXPECT_EQ(std::string::npos, output.find(message + acceptedEntry + "\n")) << "Unexpected message for: " << acceptedEntry << ", hierarchy: " << static_cast<int>(deviceHierarchyMode);
            }
        }
    }
}

TEST(ExecutionEnvironment, givenBuiltinsSetWhenRootDeviceEnvironmentIsReleasedThenBuiltinsIsReset) {
    auto hwInfo = *defaultHwInfo;
    MockExecutionEnvironment executionEnvironment(&hwInfo);
    executionEnvironment.prepareRootDeviceEnvironments(1);
    executionEnvironment.rootDeviceEnvironments[0]->builtins.reset(new BuiltIns);
    executionEnvironment.releaseRootDeviceEnvironmentResources(executionEnvironment.rootDeviceEnvironments[0].get());
    EXPECT_EQ(nullptr, executionEnvironment.rootDeviceEnvironments[0]->builtins);
}

struct ExecutionEnvironmentTeardownTest : public ::testing::Test {
    struct GmmMock : public DestructorCounted<MockGmm, 0> {
        GmmMock(uint32_t &destructorId, GmmHelper *gmmHelper) : DestructorCounted(destructorId, gmmHelper) {}
    };
    struct GmmHelperMock : public DestructorCounted<GmmHelper, 1> {
        GmmHelperMock(uint32_t &destructorId, const RootDeviceEnvironment &rootDeviceEnvironment) : DestructorCounted(destructorId, rootDeviceEnvironment, GmmHelper::createGmmContextWrapperFunc(rootDeviceEnvironment)) {}
    };

    void SetUp() override {
        this->executionEnvironment = std::make_unique<MockExecutionEnvironment>();
        auto &rootDeviceEnvironment = *this->executionEnvironment->rootDeviceEnvironments[0];
        rootDeviceEnvironment.gmmHelper = std::make_unique<GmmHelperMock>(this->destructorId, rootDeviceEnvironment);
        this->memoryManager = new MockMemoryManager(*this->executionEnvironment);
        this->executionEnvironment->memoryManager.reset(this->memoryManager);
        this->allocation = this->memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{0u, MemoryConstants::pageSize});
        this->allocation->setDefaultGmm(std::make_unique<GmmMock>(this->destructorId, rootDeviceEnvironment.getGmmHelper()));
    }

    uint32_t destructorId = 0u;
    std::unique_ptr<MockExecutionEnvironment> executionEnvironment;
    MockMemoryManager *memoryManager = nullptr;
    GraphicsAllocation *allocation = nullptr;
};

TEST_F(ExecutionEnvironmentTeardownTest, givenTemporaryAllocationWithGmmLeftInMemoryManagerWhenExecutionEnvironmentIsDestroyedThenGmmIsDestroyedBeforeGmmHelper) {
    this->memoryManager->storeTemporaryAllocation(std::unique_ptr<GraphicsAllocation>(this->allocation), 0u, 1u);
    this->executionEnvironment.reset();
    EXPECT_EQ(2u, this->destructorId);
}

TEST_F(ExecutionEnvironmentTeardownTest, givenMultiContextDeferredAllocationWithGmmWhenExecutionEnvironmentIsDestroyedThenGmmIsDestroyedBeforeGmmHelper) {
    this->memoryManager->multiContextResourceDestructor->deferDeletion(new DeferrableAllocationDeletion{*this->memoryManager, *this->allocation});
    this->executionEnvironment.reset();
    EXPECT_EQ(2u, this->destructorId);
}

TEST(ExecutionEnvironmentWithAILTests, whenAILConfigurationIsNullptrAndEnableAILFlagIsTrueWhenInitializingAILThenReturnFalse) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableAIL.set(true);

    MockExecutionEnvironment executionEnvironment{};
    auto rootDeviceEnvironment = static_cast<MockRootDeviceEnvironment *>(executionEnvironment.rootDeviceEnvironments[0].get());
    rootDeviceEnvironment->ailInitializationResult = {};
    rootDeviceEnvironment->ailConfiguration.reset(nullptr);

    EXPECT_FALSE(rootDeviceEnvironment->initAilConfiguration());
}

TEST(ExecutionEnvironmentWithAILTests, whenPlatformHasNoAILHelperAvailableAndEnableAILFlagIsFalseWhenInitializingAILThenReturnTrue) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableAIL.set(false);

    MockExecutionEnvironment executionEnvironment{};
    auto rootDeviceEnvironment = static_cast<MockRootDeviceEnvironment *>(executionEnvironment.rootDeviceEnvironments[0].get());
    rootDeviceEnvironment->ailInitializationResult = {};
    rootDeviceEnvironment->ailConfiguration.reset(nullptr);

    EXPECT_TRUE(rootDeviceEnvironment->initAilConfiguration());
}

TEST(ExecutionEnvironmentWithAILTests, whenAILConfigurationFailsOnInitProcessExecutableNameThenAILInitializationReturnFalse) {
    MockExecutionEnvironment executionEnvironment{};
    auto rootDeviceEnvironment = static_cast<MockRootDeviceEnvironment *>(executionEnvironment.rootDeviceEnvironments[0].get());
    rootDeviceEnvironment->ailInitializationResult = {};

    rootDeviceEnvironment->ailConfiguration.reset(new MockAILConfiguration());
    auto mockAILConfiguration = static_cast<MockAILConfiguration *>(rootDeviceEnvironment->ailConfiguration.get());
    mockAILConfiguration->initProcessExecutableNameResult = false;
    ASSERT_NE(nullptr, rootDeviceEnvironment->ailConfiguration);

    EXPECT_FALSE(rootDeviceEnvironment->initAilConfiguration());
}

TEST(ExecutionEnvironment, givenExecutionEnvironmentWhenSetErrorDescriptionIsCalledThenGetErrorDescriptionGetsStringCorrectly) {
    std::string errorString = "we manually created error";
    std::string errorString2 = "here's the next string to pass with arguments: ";
    MockExecutionEnvironment executionEnvironment;
    executionEnvironment.setErrorDescription(std::string(errorString));

    const char *pStr = nullptr;
    executionEnvironment.getErrorDescription(&pStr);
    EXPECT_EQ(0, strcmp(errorString.c_str(), pStr));

    int result = [](MockExecutionEnvironment *exeEnv, const std::string &str) {
        int res = exeEnv->setErrorDescription(std::string(str));
        return res;
    }(&executionEnvironment, errorString2);
    EXPECT_NE(0, result);
    executionEnvironment.getErrorDescription(&pStr);
    std::string expectedString = errorString2;
    EXPECT_EQ(0, strcmp(expectedString.c_str(), pStr));
}

TEST(ExecutionEnvironment, givenValidExecutionEnvironmentWhenClearErrorDescriptionIsCalledThenEmptyStringIsReturned) {
    std::string errorString = "error string";
    std::string emptyString = "";
    const char *pStr = nullptr;
    MockExecutionEnvironment executionEnvironment;

    int result = executionEnvironment.clearErrorDescription();
    EXPECT_EQ(0, result);
    executionEnvironment.getErrorDescription(&pStr);
    EXPECT_EQ(0, strcmp(emptyString.c_str(), pStr));
    executionEnvironment.setErrorDescription(errorString);
    executionEnvironment.getErrorDescription(&pStr);

    EXPECT_EQ(0, strcmp(errorString.c_str(), pStr));
    EXPECT_EQ(0, result);

    result = executionEnvironment.clearErrorDescription();
    EXPECT_EQ(0, result);
    executionEnvironment.getErrorDescription(&pStr);
    EXPECT_EQ(0, strcmp(emptyString.c_str(), pStr));
}

TEST(ExecutionEnvironment, givenExecutionEnvironmentWhenGetErrorDescriptionIsCalledThenEmptyStringIsReturned) {
    std::string errorString = "";
    MockExecutionEnvironment executionEnvironment;

    const char *pStr = nullptr;
    executionEnvironment.getErrorDescription(&pStr);
    EXPECT_EQ(0, strcmp(errorString.c_str(), pStr));

    executionEnvironment.setErrorDescription(errorString);
    executionEnvironment.getErrorDescription(&pStr);
    EXPECT_EQ(0, strcmp(errorString.c_str(), pStr));
}

TEST(ExecutionEnvironment, givenExecutionEnvironmentWhenSetDevicePermissionErrorIsCalledThenCorrectValueIsReturned) {
    MockExecutionEnvironment executionEnvironment;

    EXPECT_FALSE(executionEnvironment.isDevicePermissionError());

    executionEnvironment.setDevicePermissionError(true);
    EXPECT_TRUE(executionEnvironment.isDevicePermissionError());

    executionEnvironment.setDevicePermissionError(false);
    EXPECT_FALSE(executionEnvironment.isDevicePermissionError());
}

TEST(RootDeviceEnvironmentGmmTest, givenGmmHelperAlreadyCreatedWhenInitGmmIsCalledThenTrueIsReturnedAndGmmHelperIsKept) {
    MockExecutionEnvironment executionEnvironment;
    auto &rootDeviceEnvironment = *executionEnvironment.rootDeviceEnvironments[0];
    auto gmmHelper = rootDeviceEnvironment.getGmmHelper();
    ASSERT_NE(nullptr, gmmHelper);

    EXPECT_TRUE(rootDeviceEnvironment.initGmm());
    EXPECT_EQ(gmmHelper, rootDeviceEnvironment.getGmmHelper());
    EXPECT_FALSE(executionEnvironment.isDependencyUnavailableError());
}

TEST(RootDeviceEnvironmentGmmTest, givenNoGmmHelperWhenInitGmmIsCalledThenTrueIsReturnedAndGmmHelperIsCreated) {
    MockExecutionEnvironment executionEnvironment;
    auto &rootDeviceEnvironment = *executionEnvironment.rootDeviceEnvironments[0];
    rootDeviceEnvironment.gmmHelper.reset();

    EXPECT_TRUE(rootDeviceEnvironment.initGmm());
    EXPECT_NE(nullptr, rootDeviceEnvironment.getGmmHelper());
    EXPECT_FALSE(executionEnvironment.isDependencyUnavailableError());
}

TEST(RootDeviceEnvironmentGmmTest, givenGmmClientContextInitializationFailureWhenInitGmmIsCalledThenFalseIsReturnedAndDependencyUnavailableErrorIsSet) {
    DebugManagerStateRestore restorer;
    debugManager.flags.PrintDebugMessages.set(1);
    MockExecutionEnvironment executionEnvironment;
    auto &rootDeviceEnvironment = *executionEnvironment.rootDeviceEnvironments[0];
    rootDeviceEnvironment.gmmHelper.reset();
    VariableBackup<decltype(GmmHelper::createGmmContextWrapperFunc)> createGmmContextBackup(&GmmHelper::createGmmContextWrapperFunc, GmmClientContext::create<MockGmmClientContextWithFailingInitialize>);

    StreamCapture capture;
    capture.captureStderr();
    EXPECT_FALSE(rootDeviceEnvironment.initGmm());
    auto output = capture.getCapturedStderr();

    EXPECT_EQ(nullptr, rootDeviceEnvironment.getGmmHelper());
    EXPECT_TRUE(executionEnvironment.isDependencyUnavailableError());
    EXPECT_EQ("Failed to initialize gmmlib.\n", output);
}

TEST(ExecutionEnvironment, givenExecutionEnvironmentWhenSetResourceDecompressionEnabledIsCalledThenCorrectValueIsReturned) {
    MockExecutionEnvironment executionEnvironment;

    EXPECT_FALSE(executionEnvironment.isResourceDecompressionEnabled());

    executionEnvironment.setResourceDecompressionEnabled(true);
    EXPECT_TRUE(executionEnvironment.isResourceDecompressionEnabled());

    executionEnvironment.setResourceDecompressionEnabled(false);
    EXPECT_FALSE(executionEnvironment.isResourceDecompressionEnabled());
}

TEST(ExecutionEnvironment, givenNoAffinityMaskWhenParsingAffinityMaskThenRootDevicesAreNotReportedAsHidden) {
    MockExecutionEnvironment executionEnvironment(defaultHwInfo.get(), true, 2u);

    executionEnvironment.parseAffinityMask();

    EXPECT_EQ(2u, executionEnvironment.rootDeviceEnvironments.size());
    EXPECT_FALSE(executionEnvironment.areRootDevicesHiddenByAffinityMask());
}

TEST(ExecutionEnvironment, givenAffinityMaskSelectingAllRootDevicesWhenParsingAffinityMaskThenRootDevicesAreNotReportedAsHidden) {
    DebugManagerStateRestore restore;
    debugManager.flags.ZE_AFFINITY_MASK.set("0,1");
    MockExecutionEnvironment executionEnvironment(defaultHwInfo.get(), true, 2u);

    executionEnvironment.parseAffinityMask();

    EXPECT_EQ(2u, executionEnvironment.rootDeviceEnvironments.size());
    EXPECT_FALSE(executionEnvironment.areRootDevicesHiddenByAffinityMask());
}

TEST(ExecutionEnvironment, givenAffinityMaskHidingRootDeviceWhenParsingAffinityMaskThenRootDevicesAreReportedAsHidden) {
    DebugManagerStateRestore restore;
    debugManager.flags.ZE_AFFINITY_MASK.set("1");
    MockExecutionEnvironment executionEnvironment(defaultHwInfo.get(), true, 2u);

    executionEnvironment.parseAffinityMask();

    EXPECT_EQ(1u, executionEnvironment.rootDeviceEnvironments.size());
    EXPECT_TRUE(executionEnvironment.areRootDevicesHiddenByAffinityMask());
}

TEST(ExecutionEnvironment, givenAffinityMaskHidingOnlyRootDeviceOfDifferentProductFamilyWhenParsingAffinityMaskThenRootDevicesAreNotReportedAsHidden) {
    DebugManagerStateRestore restore;
    debugManager.flags.ZE_AFFINITY_MASK.set("1");
    MockExecutionEnvironment executionEnvironment(defaultHwInfo.get(), true, 2u);
    executionEnvironment.rootDeviceEnvironments[0]->getMutableHardwareInfo()->platform.eProductFamily = IGFX_UNKNOWN;

    executionEnvironment.parseAffinityMask();

    EXPECT_EQ(1u, executionEnvironment.rootDeviceEnvironments.size());
    EXPECT_FALSE(executionEnvironment.areRootDevicesHiddenByAffinityMask());
}

TEST(ExecutionEnvironment, givenAffinityMaskHidingRootDevicesOfDifferentAndSameProductFamilyWhenParsingAffinityMaskThenRootDevicesAreReportedAsHidden) {
    DebugManagerStateRestore restore;
    debugManager.flags.ZE_AFFINITY_MASK.set("2");
    MockExecutionEnvironment executionEnvironment(defaultHwInfo.get(), true, 3u);
    executionEnvironment.rootDeviceEnvironments[0]->getMutableHardwareInfo()->platform.eProductFamily = IGFX_UNKNOWN;

    executionEnvironment.parseAffinityMask();

    EXPECT_EQ(1u, executionEnvironment.rootDeviceEnvironments.size());
    EXPECT_TRUE(executionEnvironment.areRootDevicesHiddenByAffinityMask());
}

TEST(ExecutionEnvironment, givenAffinityMaskHidingOnlySubDevicesWhenParsingAffinityMaskThenRootDevicesAreNotReportedAsHidden) {
    DebugManagerStateRestore restore;
    debugManager.flags.CreateMultipleSubDevices.set(2);
    debugManager.flags.ZE_AFFINITY_MASK.set("0.0,1.1");
    MockExecutionEnvironment executionEnvironment(defaultHwInfo.get(), true, 2u);
    executionEnvironment.setDeviceHierarchyMode(DeviceHierarchyMode::composite);

    executionEnvironment.parseAffinityMask();

    EXPECT_EQ(2u, executionEnvironment.rootDeviceEnvironments.size());
    EXPECT_FALSE(executionEnvironment.areRootDevicesHiddenByAffinityMask());
}

TEST(ExecutionEnvironment, givenExecutionEnvironmentWhenCcsNumberIsValidThenAdjustCcsCountReturnsTrue) {
    {
        MockExecutionEnvironment executionEnvironment;
        auto hwInfo = executionEnvironment.rootDeviceEnvironments[0]->getMutableHardwareInfo();
        hwInfo->gtSystemInfo.CCSInfo.NumberOfCCSEnabled = 4;
        executionEnvironment.addToRootDeviceNumCcsMap(0, 1);

        EXPECT_TRUE(executionEnvironment.adjustCcsCount(0));
    }
    {
        MockExecutionEnvironment executionEnvironment;
        auto hwInfo = executionEnvironment.rootDeviceEnvironments[0]->getMutableHardwareInfo();
        hwInfo->gtSystemInfo.CCSInfo.NumberOfCCSEnabled = 1;
        executionEnvironment.addToRootDeviceNumCcsMap(0, 1);

        EXPECT_TRUE(executionEnvironment.adjustCcsCount(0));
    }
}

TEST(ExecutionEnvironment, givenExecutionEnvironmentWhenCcsNumberIsZeroThenAdjustCcsCountReturnsFalse) {
    {
        DebugManagerStateRestore restorer;
        MockExecutionEnvironment executionEnvironment;
        debugManager.flags.ZEX_NUMBER_OF_CCS.set("0");

        EXPECT_FALSE(executionEnvironment.adjustCcsCount());
    }
    {
        DebugManagerStateRestore restorer;
        MockExecutionEnvironment executionEnvironment;
        debugManager.flags.ZEX_NUMBER_OF_CCS.set("0:0");

        EXPECT_FALSE(executionEnvironment.adjustCcsCount());
    }
    {
        MockExecutionEnvironment executionEnvironment;
        auto hwInfo = executionEnvironment.rootDeviceEnvironments[0]->getMutableHardwareInfo();
        hwInfo->gtSystemInfo.CCSInfo.NumberOfCCSEnabled = 1;
        executionEnvironment.addToRootDeviceNumCcsMap(0, 0);

        EXPECT_FALSE(executionEnvironment.adjustCcsCount(0));
    }
}

void ExecutionEnvironmentSortTests::SetUp() {
    executionEnvironment.prepareRootDeviceEnvironments(numRootDevices);
    for (uint32_t rootDeviceIndex = 0; rootDeviceIndex < numRootDevices; rootDeviceIndex++) {
        setupOsSpecifcEnvironment(rootDeviceIndex);
        executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->getMutableHardwareInfo()->capabilityTable.isIntegratedDevice = false;
    }
    executionEnvironment.rootDeviceEnvironments[1]->getMutableHardwareInfo()->capabilityTable.isIntegratedDevice = true; // {0,0,2,0}
    executionEnvironment.rootDeviceEnvironments[3]->getMutableHardwareInfo()->capabilityTable.isIntegratedDevice = true; // {0,1,2,1}
}
TEST_F(ExecutionEnvironmentSortTests, givenEnabledPciIdDeviceOrderFlagWhenSortingDevicesThenRootDeviceEnvironmentsAreSortedByPciId) {
    debugManager.flags.ZE_ENABLE_PCI_ID_DEVICE_ORDER.set(1);

    NEO::PhysicalDevicePciBusInfo expectedBusInfos[numRootDevices] = {{0, 0, 2, 0}, {0, 0, 2, 1}, {0, 1, 2, 1}, {0, 1, 3, 0}, {3, 1, 2, 0}, {3, 1, 2, 1}};

    executionEnvironment.sortNeoDevices();

    for (uint32_t rootDeviceIndex = 0; rootDeviceIndex < numRootDevices; rootDeviceIndex++) {
        auto pciBusInfo = executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->osInterface->getDriverModel()->getPciBusInfo();
        EXPECT_EQ(expectedBusInfos[rootDeviceIndex].pciDomain, pciBusInfo.pciDomain);
        EXPECT_EQ(expectedBusInfos[rootDeviceIndex].pciBus, pciBusInfo.pciBus);
        EXPECT_EQ(expectedBusInfos[rootDeviceIndex].pciDevice, pciBusInfo.pciDevice);
        EXPECT_EQ(expectedBusInfos[rootDeviceIndex].pciFunction, pciBusInfo.pciFunction);
    }
}

TEST_F(ExecutionEnvironmentSortTests, givenDisabledPciIdDeviceOrderFlagWhenSortingDevicesThenRootDeviceEnvironmentsAreSortedByTypeThenByPciOrder) {
    debugManager.flags.ZE_ENABLE_PCI_ID_DEVICE_ORDER.set(0);
    NEO::PhysicalDevicePciBusInfo expectedBusInfos[numRootDevices] = {{0, 0, 2, 1}, {0, 1, 3, 0}, {3, 1, 2, 0}, {3, 1, 2, 1}, {0, 0, 2, 0}, {0, 1, 2, 1}};

    executionEnvironment.sortNeoDevices();

    for (uint32_t rootDeviceIndex = 0; rootDeviceIndex < numRootDevices; rootDeviceIndex++) {
        auto pciBusInfo = executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->osInterface->getDriverModel()->getPciBusInfo();
        EXPECT_EQ(expectedBusInfos[rootDeviceIndex].pciDomain, pciBusInfo.pciDomain);
        EXPECT_EQ(expectedBusInfos[rootDeviceIndex].pciBus, pciBusInfo.pciBus);
        EXPECT_EQ(expectedBusInfos[rootDeviceIndex].pciDevice, pciBusInfo.pciDevice);
        EXPECT_EQ(expectedBusInfos[rootDeviceIndex].pciFunction, pciBusInfo.pciFunction);
    }
}

TEST(RootDeviceEnvironment, givenInjectedSipExternalLibWhenGettingSipExternalLibInterfaceThenInjectedLibIsReturned) {
    DebugManagerStateRestore restorer;
    debugManager.flags.GetSipBinaryFromExternalLib.set(1);
    MockExecutionEnvironment executionEnvironment;
    auto &rootDeviceEnvironment = *executionEnvironment.rootDeviceEnvironments[0];
    auto sipExternalLib = std::make_unique<MockSipExternalLib>();
    auto injectedSipExternalLib = sipExternalLib.get();
    rootDeviceEnvironment.sipExternalLib = std::move(sipExternalLib);

    EXPECT_EQ(injectedSipExternalLib, rootDeviceEnvironment.getSipExternalLibInterface());
    EXPECT_EQ(injectedSipExternalLib, rootDeviceEnvironment.getSipExternalLibInterface());
}

HWTEST_F(RootDeviceEnvironmentSipExternalLibTest, givenSipExternalLibNotRequiredWhenGettingSipExternalLibInterfaceThenLookupIsNotDone) {
    MockExecutionEnvironment executionEnvironment;
    auto &rootDeviceEnvironment = *executionEnvironment.rootDeviceEnvironments[0];
    RAIIGfxCoreHelperFactory<MockGfxCoreHelperHw<FamilyType>> gfxCoreHelperBackup{rootDeviceEnvironment};

    EXPECT_EQ(nullptr, rootDeviceEnvironment.getSipExternalLibInterface());
    EXPECT_FALSE(rootDeviceEnvironment.sipExternalLibLookupDone);
}
