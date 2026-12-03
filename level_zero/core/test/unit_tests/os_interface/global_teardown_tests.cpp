/*
 * Copyright (C) 2023-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/core/test/unit_tests/os_interface/global_teardown_tests.h"

#include "shared/source/helpers/string.h"
#include "shared/source/memory_manager/memory_manager.h"
#include "shared/source/os_interface/os_library.h"
#include "shared/source/page_fault_manager/cpu_page_fault_manager.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/libult/ult_command_stream_receiver.h"
#include "shared/test/common/mocks/mock_device.h"
#include "shared/test/common/mocks/mock_os_library.h"
#include "shared/test/common/test_macros/hw_test.h"
#include "shared/test/common/test_macros/test.h"

#include "level_zero/api/opencl/source/platform/leo_platform.h"
#include "level_zero/api/opencl/source/sharings/leo_sharing_factory.h"
#include "level_zero/core/source/driver/driver.h"
#include "level_zero/core/source/driver/driver_handle.h"
#include "level_zero/core/source/global_teardown.h"
#include "level_zero/core/test/unit_tests/fixtures/device_fixture.h"
#include "level_zero/core/test/unit_tests/fixtures/device_fixture_extended.h"
#include "level_zero/ddi/ze_ddi_tables.h"
#include "level_zero/sysman/source/driver/sysman_driver_handle_imp.h"

namespace L0 {
namespace ult {

namespace {
uint32_t leoSharingBuilderDestructorCount = 0u;

struct MockLeoSharingBuilderFactory : public NEO::LEO::SharingBuilderFactory {
    ~MockLeoSharingBuilderFactory() override { leoSharingBuilderDestructorCount++; }
    std::unique_ptr<NEO::LEO::SharingContextBuilder> createContextBuilder() override { return nullptr; }
    std::string getExtensions(NEO::LEO::DriverInfo *) override { return {}; }
    void *getExtensionFunctionAddress(const std::string &) override { return nullptr; }
};

class LeoSharingFactoryStateRestore : public NEO::LEO::SharingFactory {
  public:
    using NEO::LEO::SharingFactory::sharingContextBuilder;

    LeoSharingFactoryStateRestore() {
        memcpy_s(savedState, sizeof(savedState), sharingContextBuilder, sizeof(sharingContextBuilder));
        for (auto &builder : sharingContextBuilder) {
            builder = nullptr;
        }
    }
    ~LeoSharingFactoryStateRestore() {
        memcpy_s(sharingContextBuilder, sizeof(sharingContextBuilder), savedState, sizeof(savedState));
    }

  protected:
    decltype(NEO::LEO::SharingFactory::sharingContextBuilder) savedState;
};
} // namespace

struct GlobalTearDownTests : public ::testing::Test {
    VariableBackup<decltype(globalDriverHandles)> globalDriverHandlesBackup{&globalDriverHandles, nullptr};
    VariableBackup<decltype(NEO::LEO::platformsImpl)> platformsImplBackup{&NEO::LEO::platformsImpl, nullptr};
    VariableBackup<bool> initializedByLoaderBackup{&levelZeroDriverInitializedByLoader, false};
    VariableBackup<bool> initializedByLeoBackup{&levelZeroDriverInitializedByLeo, false};
    LeoSharingFactoryStateRestore leoSharingStateRestore;
};

uint32_t loaderTearDownCalled = 0;

ze_result_t loaderTearDown() {
    loaderTearDownCalled++;
    return ZE_RESULT_ERROR_UNKNOWN;
};

struct GlobalTearDownWithLoaderTests : public GlobalTearDownTests {
    void SetUp() override {
        auto loaderLibrary = new MockOsLibraryCustom(nullptr, true);
        loaderLibrary->procMap["zelSetDriverTeardown"] = reinterpret_cast<void *>(&loaderTearDown);
        MockOsLibrary::loadLibraryNewObject = loaderLibrary;
    }

    void TearDown() override {
        delete MockOsLibrary::loadLibraryNewObject;
    }

    VariableBackup<decltype(loaderTearDownCalled)> loaderTeardownCalledBackup{&loaderTearDownCalled, 0};
    VariableBackup<decltype(levelZeroDriverInitialized)> driverInitializeBackup{&levelZeroDriverInitialized, true};
    VariableBackup<decltype(setDriverTeardownFunc)> teardownFuncBackup{&setDriverTeardownFunc, nullptr};
    VariableBackup<decltype(NEO::OsLibrary::loadFunc)> loadFuncBackup{&NEO::OsLibrary::loadFunc, MockOsLibraryCustom::load};
    VariableBackup<decltype(MockOsLibrary::loadLibraryNewObject)> mockLibraryBackup{&MockOsLibrary::loadLibraryNewObject, nullptr};
};

TEST_F(GlobalTearDownWithLoaderTests, givenDriverInitializedOnlyByLeoWhenCallingGlobalDriverTeardownThenLoaderTeardownIsNotCalled) {
    levelZeroDriverInitializedByLeo = true;
    levelZeroDriverInitializedByLoader = false;

    globalDriverTeardown();

    EXPECT_EQ(nullptr, setDriverTeardownFunc);
    EXPECT_EQ(0u, loaderTearDownCalled);
}

TEST_F(GlobalTearDownWithLoaderTests, givenDriverInitializedByLeoAndByLoaderWhenCallingGlobalDriverTeardownThenLoaderTeardownIsCalled) {
    levelZeroDriverInitializedByLeo = true;
    levelZeroDriverInitializedByLoader = true;

    globalDriverTeardown();

    EXPECT_EQ(&loaderTearDown, reinterpret_cast<void *>(setDriverTeardownFunc));
    EXPECT_EQ(1u, loaderTearDownCalled);
}

TEST_F(GlobalTearDownWithLoaderTests, givenDriverInitializedOnlyByLoaderWhenCallingGlobalDriverTeardownThenLoaderTeardownIsCalled) {
    levelZeroDriverInitializedByLeo = false;
    levelZeroDriverInitializedByLoader = true;

    globalDriverTeardown();

    EXPECT_EQ(&loaderTearDown, reinterpret_cast<void *>(setDriverTeardownFunc));
    EXPECT_EQ(1u, loaderTearDownCalled);
}

TEST_F(GlobalTearDownTests, givenInitializedDriverWhenCallingGlobalDriverTeardownThenLoaderFunctionForTeardownIsLoadedAndCalledIfAvailable) {

    VariableBackup<decltype(loaderTearDownCalled)> loaderTeardownCalledBackup{&loaderTearDownCalled, 0};
    VariableBackup<decltype(levelZeroDriverInitialized)> driverInitializeBackup{&levelZeroDriverInitialized, true};
    VariableBackup<decltype(setDriverTeardownFunc)> teardownFuncBackup{&setDriverTeardownFunc, nullptr};
    VariableBackup<decltype(NEO::OsLibrary::loadFunc)> loadFuncBackup{&NEO::OsLibrary::loadFunc, MockOsLibraryCustom::load};
    VariableBackup<decltype(MockOsLibrary::loadLibraryNewObject)> mockLibraryBackup{&MockOsLibrary::loadLibraryNewObject, nullptr};

    MockOsLibrary::loadLibraryNewObject = nullptr;
    globalDriverTeardown();

    EXPECT_EQ(nullptr, setDriverTeardownFunc);
    EXPECT_EQ(0u, loaderTearDownCalled);

    MockOsLibrary::loadLibraryNewObject = new MockOsLibraryCustom(nullptr, true);
    globalDriverTeardown();

    EXPECT_EQ(nullptr, setDriverTeardownFunc);
    EXPECT_EQ(0u, loaderTearDownCalled);

    MockOsLibrary::loadLibraryNewObject = new MockOsLibraryCustom(nullptr, true);
    auto osLibrary = static_cast<MockOsLibraryCustom *>(MockOsLibrary::loadLibraryNewObject);
    osLibrary->procMap["zelSetDriverTeardown"] = reinterpret_cast<void *>(&loaderTearDown);
    globalDriverTeardown();

    EXPECT_EQ(&loaderTearDown, reinterpret_cast<void *>(setDriverTeardownFunc));
    EXPECT_EQ(1u, loaderTearDownCalled);

    MockOsLibrary::loadLibraryNewObject = new MockOsLibraryCustom(nullptr, true);
    globalDriverTeardown();

    EXPECT_EQ(nullptr, setDriverTeardownFunc);
    EXPECT_EQ(1u, loaderTearDownCalled);
}

TEST_F(GlobalTearDownTests, givenInitializedDriverAndNoTeardownFunctionIsAvailableWhenCallGlobalTeardownThenDontCrash) {
    VariableBackup<bool> initializedBackup{&levelZeroDriverInitialized};
    VariableBackup<decltype(setDriverTeardownFunc)> teardownFuncBackup{&setDriverTeardownFunc};

    levelZeroDriverInitialized = true;
    setDriverTeardownFunc = nullptr;
    EXPECT_NO_THROW(globalDriverTeardown());
}

TEST_F(GlobalTearDownTests, givenNotInitializedDriverAndTeardownFunctionIsAvailableWhenCallGlobalTeardownThenDontCallTeardownFunc) {
    VariableBackup<bool> initializedBackup{&levelZeroDriverInitialized};
    VariableBackup<decltype(setDriverTeardownFunc)> teardownFuncBackup{&setDriverTeardownFunc};

    levelZeroDriverInitialized = false;
    setDriverTeardownFunc = []() -> ze_result_t {
        EXPECT_TRUE(false);
        return ZE_RESULT_SUCCESS;
    };
    EXPECT_NO_THROW(globalDriverTeardown());
}

TEST_F(GlobalTearDownTests, givenCallToGlobalTearDownFunctionThenGlobalDriversAreNull) {
    globalDriverTeardown();
    EXPECT_EQ(globalDriverHandles, nullptr);
    EXPECT_EQ(Sysman::globalSysmanDriver, nullptr);
}
TEST_F(GlobalTearDownTests, givenCallToGlobalTearDownFunctionWithNullSysManDriverThenGlobalDriverIsNull) {
    delete Sysman::globalSysmanDriver;
    Sysman::globalSysmanDriver = nullptr;
    globalDriverTeardown();
    EXPECT_EQ(globalDriverHandles, nullptr);
    EXPECT_EQ(Sysman::globalSysmanDriver, nullptr);
}

TEST_F(GlobalTearDownTests, givenForkedProcessWhenGlobalTearDownFunctionCalledThenGlobalDriverIsNotDeleted) {
    VariableBackup<decltype(globalDriverHandles)> globalDriverHandlesBackup{&globalDriverHandles, nullptr};

    globalDriverHandles = new std::vector<_ze_driver_handle_t *>;

    ze_result_t result = ZE_RESULT_ERROR_UNINITIALIZED;
    Driver driver;
    driver.initialize(&result);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(1u, globalDriverHandles->size());

    auto tempDriver = static_cast<L0::DriverHandle *>(DriverHandle::fromHandle((*globalDriverHandles)[0]));
    EXPECT_NE(tempDriver, nullptr);

    // change pid in driver
    tempDriver->pid = tempDriver->pid + 5;

    globalDriverTeardown();
    EXPECT_EQ(globalDriverHandles, nullptr);
    EXPECT_EQ(Sysman::globalSysmanDriver, nullptr);

    delete tempDriver;
}

TEST_F(GlobalTearDownTests, givenGlobalDriverDispatchWhenGlobalSetupAndTeardownAreCalledThenPerApiValidFlagsAreChanged) {
    VariableBackup<DriverDispatch> globalDispatchBackup{&globalDriverDispatch};

    globalDriverSetup();

    EXPECT_TRUE(globalDriverDispatch.core.isValidFlag);
    EXPECT_TRUE(globalDriverDispatch.tools.isValidFlag);
    EXPECT_TRUE(globalDriverDispatch.sysman.isValidFlag);
    EXPECT_TRUE(globalDriverDispatch.runtime.isValidFlag);

    globalDriverTeardown();
    EXPECT_FALSE(globalDriverDispatch.core.isValidFlag);
    EXPECT_FALSE(globalDriverDispatch.tools.isValidFlag);
    EXPECT_FALSE(globalDriverDispatch.sysman.isValidFlag);
    EXPECT_FALSE(globalDriverDispatch.runtime.isValidFlag);
}

TEST_F(GlobalTearDownTests, givenLeoSharingBuildersRegisteredWhenGlobalDriverTeardownCalledThenAllBuildersAreCleared) {
    leoSharingBuilderDestructorCount = 0u;
    leoSharingStateRestore.sharingContextBuilder[NEO::LEO::SharingType::CLGL_SHARING] = new MockLeoSharingBuilderFactory();
    leoSharingStateRestore.sharingContextBuilder[NEO::LEO::SharingType::UNIFIED_SHARING] = new MockLeoSharingBuilderFactory();

    globalDriverTeardown();

    EXPECT_EQ(2u, leoSharingBuilderDestructorCount);
    EXPECT_EQ(nullptr, leoSharingStateRestore.sharingContextBuilder[NEO::LEO::SharingType::CLGL_SHARING]);
    EXPECT_EQ(nullptr, leoSharingStateRestore.sharingContextBuilder[NEO::LEO::SharingType::UNIFIED_SHARING]);
}

TEST_F(GlobalTearDownTests, givenGlobalDriverDispatchWhenTerminationThenPageFaultHandlerIsRemoved) {
    VariableBackup<decltype(globalDriverHandles)> globalDriverHandlesBackup{&globalDriverHandles, nullptr};

    globalDriverHandles = new std::vector<_ze_driver_handle_t *>;

    ze_result_t result = ZE_RESULT_ERROR_UNINITIALIZED;
    Driver driver;
    driver.initialize(&result);
    auto tempDriver = static_cast<L0::DriverHandle *>(DriverHandle::fromHandle((*globalDriverHandles)[0]));
    tempDriver->getMemoryManager()->initPageFaultManager();
    EXPECT_NE(tempDriver->getMemoryManager()->getPageFaultManager(), nullptr);
    removePageFaultManagerAtTermination();
    EXPECT_EQ(tempDriver->getMemoryManager()->getPageFaultManager(), nullptr);
    globalDriverTeardown();
}

TEST_F(GlobalTearDownTests, givenNoGlobalDriverHandlesWhenStoppingDirectSubmissionAtTerminationThenNoCrash) {
    EXPECT_EQ(nullptr, globalDriverHandles);
    EXPECT_NO_THROW(stopDirectSubmissionAtTermination());
}

using GlobalTearDownDeviceTests = Test<DeviceFixture>;

HWTEST_F(GlobalTearDownDeviceTests, givenGlobalDriverHandlesWhenStoppingDirectSubmissionAtTerminationThenEachDeviceStopsDirectSubmissionWithoutWaiting) {
    std::vector<_ze_driver_handle_t *> driverHandles{nullptr, driverHandle->toHandle()};
    VariableBackup<decltype(globalDriverHandles)> globalDriverHandlesBackup{&globalDriverHandles, &driverHandles};

    auto &csr = neoDevice->getUltCommandStreamReceiver<FamilyType>();
    csr.callBaseStopDirectSubmission = false;
    csr.stopDirectSubmissionCalledBlocking = true;
    csr.stopDirectSubmissionCalledNeedsLock = true;

    stopDirectSubmissionAtTermination();
    EXPECT_TRUE(csr.stopDirectSubmissionCalled);
    EXPECT_FALSE(csr.stopDirectSubmissionCalledBlocking);
    EXPECT_FALSE(csr.stopDirectSubmissionCalledNeedsLock);
}

struct GlobalTearDownContextGroupFixture : public DeviceFixture {
    void setUp() {
        debugManager.flags.ContextGroupSize.set(8);
        DeviceFixture::setUp();
    }

    DebugManagerStateRestore restorer;
};

using GlobalTearDownContextGroupTests = Test<GlobalTearDownContextGroupFixture>;

HWTEST_F(GlobalTearDownContextGroupTests, givenSecondaryCsrsWhenStoppingDirectSubmissionWithoutWaitThenSecondaryCsrsStopDirectSubmissionWithoutWaiting) {
    auto &secondaryCsrs = neoDevice->getSecondaryCsrs();
    for (auto &secondaryCsr : secondaryCsrs) {
        auto csr = static_cast<UltCommandStreamReceiver<FamilyType> *>(secondaryCsr.get());
        csr->callBaseStopDirectSubmission = false;
        csr->stopDirectSubmissionCalledBlocking = true;
        csr->stopDirectSubmissionCalledNeedsLock = true;
    }

    stopDirectSubmissionWithoutWait(*neoDevice);

    for (auto &secondaryCsr : secondaryCsrs) {
        auto csr = static_cast<UltCommandStreamReceiver<FamilyType> *>(secondaryCsr.get());
        EXPECT_TRUE(csr->stopDirectSubmissionCalled);
        EXPECT_FALSE(csr->stopDirectSubmissionCalledBlocking);
        EXPECT_FALSE(csr->stopDirectSubmissionCalledNeedsLock);
    }
}

using GlobalTearDownMultiSubDeviceTests = Test<MultiSubDeviceFixture<true, -1, -1>>;

HWTEST_F(GlobalTearDownMultiSubDeviceTests, givenSubDevicesWhenStoppingDirectSubmissionAtTerminationThenSubDeviceEnginesStopDirectSubmissionWithoutWaiting) {
    std::vector<_ze_driver_handle_t *> driverHandles{driverHandle->toHandle()};
    VariableBackup<decltype(globalDriverHandles)> globalDriverHandlesBackup{&globalDriverHandles, &driverHandles};

    auto subDeviceCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(subDevice->getDefaultEngine().commandStreamReceiver);
    subDeviceCsr->callBaseStopDirectSubmission = false;
    subDeviceCsr->stopDirectSubmissionCalledBlocking = true;
    subDeviceCsr->stopDirectSubmissionCalledNeedsLock = true;

    stopDirectSubmissionAtTermination();
    EXPECT_TRUE(subDeviceCsr->stopDirectSubmissionCalled);
    EXPECT_FALSE(subDeviceCsr->stopDirectSubmissionCalledBlocking);
    EXPECT_FALSE(subDeviceCsr->stopDirectSubmissionCalledNeedsLock);
}
HWTEST_F(GlobalTearDownMultiSubDeviceTests, givenMissingSubDeviceWhenStoppingDirectSubmissionAtTerminationThenRemainingSubDevicesStopDirectSubmission) {
    std::vector<_ze_driver_handle_t *> driverHandles{driverHandle->toHandle()};
    VariableBackup<decltype(globalDriverHandles)> globalDriverHandlesBackup{&globalDriverHandles, &driverHandles};
    VariableBackup<NEO::SubDevice *> missingSubDeviceBackup{&neoDevice->subdevices[1], nullptr};

    auto subDeviceCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(subDevice->getDefaultEngine().commandStreamReceiver);
    subDeviceCsr->callBaseStopDirectSubmission = false;

    stopDirectSubmissionAtTermination();
    EXPECT_TRUE(subDeviceCsr->stopDirectSubmissionCalled);
}
} // namespace ult
} // namespace L0
