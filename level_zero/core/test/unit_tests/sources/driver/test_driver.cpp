/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/device/sub_device.h"
#include "shared/source/gmm_helper/gmm.h"
#include "shared/source/gmm_helper/gmm_helper.h"
#include "shared/source/gmm_helper/gmm_resource_usage_type.h"
#include "shared/source/memory_manager/allocation_properties.h"
#include "shared/source/memory_manager/external_memory_type.h"
#include "shared/source/memory_manager/memory_allocation.h"
#include "shared/source/memory_manager/os_agnostic_memory_manager.h"
#include "shared/source/memory_manager/unified_memory_manager.h"
#include "shared/source/os_interface/os_inc_base.h"
#include "shared/source/os_interface/product_helper.h"
#include "shared/source/utilities/kernel_dispatch_stats.h"
#include "shared/source/utilities/logger.h"
#include "shared/source/utilities/stackvec.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/helpers/memory_management.h"
#include "shared/test/common/helpers/mock_file_io.h"
#include "shared/test/common/helpers/ult_hw_config.h"
#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/mocks/mock_compilers.h"
#include "shared/test/common/mocks/mock_device.h"
#include "shared/test/common/mocks/mock_driver_model.h"
#include "shared/test/common/mocks/mock_execution_environment.h"
#include "shared/test/common/mocks/mock_gmm_client_context.h"
#include "shared/test/common/mocks/mock_os_library.h"
#include "shared/test/common/mocks/mock_product_helper.h"
#include "shared/test/common/mocks/mock_sip.h"
#include "shared/test/common/mocks/ult_device_factory.h"
#include "shared/test/common/test_macros/hw_test_family_macros.h"
#include "shared/test/common/utilities/logger_tests.h"

#include "level_zero/api/core/ze_graph_api_entrypoints.h"
#include "level_zero/api/internal/l0_internal.h"
#include "level_zero/core/source/builtin/builtin_functions_lib_impl.h"
#include "level_zero/core/source/device/device.h"
#include "level_zero/core/source/driver/driver.h"
#include "level_zero/core/source/driver/driver_handle.h"
#include "level_zero/core/source/driver/extension_injector.h"
#include "level_zero/core/source/driver/kernel_dispatch_stats_reporter.h"
#include "level_zero/core/source/gfx_core_helpers/l0_gfx_core_helper.h"
#include "level_zero/core/source/helpers/properties_parser.h"
#include "level_zero/core/test/unit_tests/fixtures/device_fixture_extended.h"
#include "level_zero/core/test/unit_tests/fixtures/host_pointer_manager_fixture.h"
#include "level_zero/core/test/unit_tests/mocks/mock_builtin_functions_lib_impl.h"
#include "level_zero/core/test/unit_tests/mocks/mock_context.h"
#include "level_zero/core/test/unit_tests/mocks/mock_driver.h"
#include "level_zero/core/test/unit_tests/mocks/mock_driver_handle.h"
#include "level_zero/ddi/ze_ddi_tables.h"
#include "level_zero/driver_experimental/mcl_ext/zex_mutable_cmdlist_ext.h"
#include "level_zero/driver_experimental/zex_cmdlist.h"
#include "level_zero/driver_experimental/zex_context.h"
#include "level_zero/driver_experimental/zex_driver.h"
#include "level_zero/driver_experimental/zex_event.h"
#include "level_zero/driver_experimental/zex_memory.h"
#include "level_zero/driver_experimental/zex_module.h"
#include "level_zero/ze_intel_gpu.h"

#include "driver_version.h"
#include "neo_igfxfmid.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <new>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace L0 {
namespace ult {

TEST(zeInit, whenCallingZeInitThenInitializeOnDriverIsCalled) {
    Mock<Driver> driver;

    auto result = zeInit(ZE_INIT_FLAG_GPU_ONLY);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(1u, driver.initCalledCount);
}

TEST(zeInit, whenCallingZeInitThenLevelZeroDriverInitializedIsSetToTrue) {
    Mock<Driver> driver;

    auto result = zeInit(ZE_INIT_FLAG_GPU_ONLY);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_TRUE(levelZeroDriverInitialized);
    EXPECT_EQ(1u, driver.initCalledCount);
}

TEST(zeInit, whenCallingZeInitWithFailureInIinitThenLevelZeroDriverInitializedIsSetToFalse) {
    Mock<Driver> driver;
    driver.failInitDriver = true;

    auto result = zeInit(ZE_INIT_FLAG_GPU_ONLY);
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, result);
    EXPECT_FALSE(levelZeroDriverInitialized);
}

TEST(zeInit, whenCallingZeInitWithVpuOnlyThenLevelZeroDriverInitializedIsSetToFalse) {
    Mock<Driver> driver;

    auto result = zeInit(ZE_INIT_FLAG_VPU_ONLY);
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, result);
    EXPECT_FALSE(levelZeroDriverInitialized);
}

struct DriverInitByLoaderTests : public ::testing::Test {
    void SetUp() override {
        ASSERT_EQ(ZE_RESULT_SUCCESS, ::zeGetGlobalProcAddrTable(ZE_API_VERSION_CURRENT, &loaderGlobalDdiTable));
    }

    VariableBackup<bool> initializedBackup{&levelZeroDriverInitialized, false};
    VariableBackup<bool> initializedByLoaderBackup{&levelZeroDriverInitializedByLoader, false};
    Mock<Driver> driver;
    ze_global_dditable_t loaderGlobalDdiTable = {};
    ze_init_driver_type_desc_t desc = {ZE_STRUCTURE_TYPE_INIT_DRIVER_TYPE_DESC, nullptr, ZE_INIT_DRIVER_TYPE_FLAG_GPU};
    uint32_t driverCount = 0;
};

TEST_F(DriverInitByLoaderTests, givenGlobalDdiTableWhenInitIsCalledThroughItThenDriverIsMarkedAsInitializedByLoader) {
    EXPECT_EQ(ZE_RESULT_SUCCESS, loaderGlobalDdiTable.pfnInit(ZE_INIT_FLAG_GPU_ONLY));
    EXPECT_TRUE(levelZeroDriverInitialized);
    EXPECT_TRUE(levelZeroDriverInitializedByLoader);
}

TEST_F(DriverInitByLoaderTests, givenGlobalDdiTableWhenInitDriversIsCalledThroughItThenDriverIsMarkedAsInitializedByLoader) {
    EXPECT_EQ(ZE_RESULT_SUCCESS, loaderGlobalDdiTable.pfnInitDrivers(&driverCount, nullptr, &desc));
    EXPECT_TRUE(levelZeroDriverInitialized);
    EXPECT_TRUE(levelZeroDriverInitializedByLoader);
}

TEST_F(DriverInitByLoaderTests, givenGlobalDdiTableWhenInitWithVpuOnlyFlagIsCalledThroughItThenDriverIsNotMarkedAsInitializedByLoader) {
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, loaderGlobalDdiTable.pfnInit(ZE_INIT_FLAG_VPU_ONLY));
    EXPECT_FALSE(levelZeroDriverInitializedByLoader);
}

TEST_F(DriverInitByLoaderTests, givenGlobalDdiTableWhenInitDriversForNpuIsCalledThroughItThenDriverIsNotMarkedAsInitializedByLoader) {
    desc.flags = ZE_INIT_DRIVER_TYPE_FLAG_NPU;
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, loaderGlobalDdiTable.pfnInitDrivers(&driverCount, nullptr, &desc));
    EXPECT_FALSE(levelZeroDriverInitializedByLoader);
}

TEST_F(DriverInitByLoaderTests, givenGlobalDdiTableWhenDriverInitFailsThroughItThenDriverIsNotMarkedAsInitializedByLoader) {
    driver.failInitDriver = true;
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, loaderGlobalDdiTable.pfnInit(ZE_INIT_FLAG_GPU_ONLY));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, loaderGlobalDdiTable.pfnInitDrivers(&driverCount, nullptr, &desc));
    EXPECT_FALSE(levelZeroDriverInitializedByLoader);
}

TEST_F(DriverInitByLoaderTests, givenExportedInitFunctionsWhenCalledDirectlyThenDriverIsInitializedButNotMarkedAsInitializedByLoader) {
    EXPECT_EQ(ZE_RESULT_SUCCESS, ::zeInit(ZE_INIT_FLAG_GPU_ONLY));
    EXPECT_EQ(ZE_RESULT_SUCCESS, ::zeInitDrivers(&driverCount, nullptr, &desc));
    EXPECT_TRUE(levelZeroDriverInitialized);
    EXPECT_FALSE(levelZeroDriverInitializedByLoader);
}

TEST(zeInit, whenCallingZeInitWithNoFlagsThenInitializeOnDriverIsCalled) {
    Mock<Driver> driver;

    auto result = zeInit(0);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(1u, driver.initCalledCount);
}

TEST(zeInit, whenCallingZeInitWithoutGpuOnlyFlagThenInitializeOnDriverIsNotCalled) {
    Mock<Driver> driver;

    auto result = zeInit(ZE_INIT_FLAG_VPU_ONLY);
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, result);
    EXPECT_EQ(0u, driver.initCalledCount);
}

TEST(zeInit, givenZeInitCalledWhenCallingZeInitInForkedProcessThenNewDriverIsInitialized) {
    Mock<Driver> driver;

    driver.pid = NEO::SysCalls::getCurrentProcessId();

    auto result = zeInit(ZE_INIT_FLAG_GPU_ONLY);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    // change pid in driver
    driver.pid = NEO::SysCalls::getCurrentProcessId() - 1;

    result = zeInit(ZE_INIT_FLAG_GPU_ONLY);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    EXPECT_TRUE(levelZeroDriverInitialized);
    EXPECT_EQ(2u, driver.initCalledCount);

    // pid updated to current pid
    auto expectedPid = NEO::SysCalls::getCurrentProcessId();
    EXPECT_EQ(expectedPid, driver.pid);
}

using DriverHandleTest = Test<DeviceFixture>;
TEST_F(DriverHandleTest, givenDriverImpWhenCallingupdateRootDeviceBitFieldsThendeviceBitfieldsAreUpdatedInAccordanceWithNeoDevice) {
    auto hwInfo = *NEO::defaultHwInfo;
    auto newNeoDevice = std::unique_ptr<NEO::Device>(NEO::MockDevice::createWithNewExecutionEnvironment<NEO::MockDevice>(&hwInfo, 0));
    driverHandle->updateRootDeviceBitFields(newNeoDevice);
    const auto rootDeviceIndex = neoDevice->getRootDeviceIndex();
    auto entry = driverHandle->deviceBitfields.find(rootDeviceIndex);
    EXPECT_EQ(newNeoDevice->getDeviceBitfield(), entry->second);
}

TEST_F(DriverHandleTest, givenDriverWhenFindAllocationDataForRangeWithDifferentAllocationsThenReturnFailure) {
    DebugManagerStateRestore restorer;
    NEO::debugManager.flags.EnableDeviceUsmAllocationPool.set(0);
    ze_device_mem_alloc_desc_t devDesc = {};
    devDesc.stype = ZE_STRUCTURE_TYPE_DEVICE_MEM_ALLOC_DESC;
    void *ptr1 = nullptr;
    void *ptr2 = nullptr;
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->allocDeviceMem(device, &devDesc, 100, 1, &ptr1));
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->allocDeviceMem(device, &devDesc, 100, 1, &ptr2));
    NEO::SvmAllocationData *allocData{nullptr};
    auto uintPtr1 = castToUint64(ptr1);
    auto uintPtr2 = castToUint64(ptr2);
    bool ret = true;
    if (uintPtr1 > uintPtr2) {
        auto diff = ptrDiff(ptr1, ptr2) + 1;
        ret = driverHandle->findAllocationDataForRange(ptr2, diff, allocData);
    } else {
        auto diff = ptrDiff(ptr2, ptr1) + 1;
        ret = driverHandle->findAllocationDataForRange(ptr1, diff, allocData);
    }
    EXPECT_FALSE(ret);
    context->freeMem(ptr1);
    context->freeMem(ptr2);
}

using DriverVersionTest = Test<DeviceFixture>;
TEST_F(DriverVersionTest, givenCallToGetExtensionPropertiesThenSupportedExtensionsAreReturned) {
    const auto &rootDeviceEnvironment = device->getNEODevice()->getRootDeviceEnvironmentRef();
    const auto &productHelper = device->getProductHelper();
    auto &hwInfo = *rootDeviceEnvironment.getMutableHardwareInfo();

    std::vector<std::pair<std::string, uint32_t>> additionalExtensions;

    if (device->getL0GfxCoreHelper().synchronizedDispatchSupported() && device->isImplicitScalingCapable()) {
        additionalExtensions.emplace_back(ZE_SYNCHRONIZED_DISPATCH_EXP_NAME, ZE_SYNCHRONIZED_DISPATCH_EXP_VERSION_CURRENT);
    }

    if (rootDeviceEnvironment.getBindlessHeapsHelper()) {
        additionalExtensions.emplace_back(ZE_BINDLESS_IMAGE_EXP_NAME, ZE_BINDLESS_IMAGE_EXP_VERSION_CURRENT);
    }

    hwInfo.caps.bFloat16ConversionSupported = true;
    additionalExtensions.emplace_back(ZE_BFLOAT16_CONVERSIONS_EXT_NAME, ZE_BFLOAT16_CONVERSIONS_EXT_VERSION_CURRENT);

    if (productHelper.isInterruptSupported(rootDeviceEnvironment)) {
        additionalExtensions.emplace_back(ZEX_INTEL_EVENT_SYNC_MODE_EXP_NAME, ZEX_INTEL_EVENT_SYNC_MODE_EXP_VERSION_CURRENT);
    }

    ExtensionInjectorHelper::addAdditionalExtensions(additionalExtensions, device);

    auto expectedExtensions = driverHandle->standardExtensions;
    expectedExtensions.insert(expectedExtensions.end(), driverHandle->experimentalExtensions.begin(), driverHandle->experimentalExtensions.end());
    expectedExtensions.insert(expectedExtensions.end(), additionalExtensions.begin(), additionalExtensions.end());

    uint32_t count = 0;
    ze_result_t res = driverHandle->getExtensionProperties(&count, nullptr);
    EXPECT_EQ(count, static_cast<uint32_t>(expectedExtensions.size()));
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_driver_extension_properties_t *extensionProperties = new ze_driver_extension_properties_t[count];
    count++;
    res = driverHandle->getExtensionProperties(&count, extensionProperties);
    EXPECT_EQ(count, static_cast<uint32_t>(expectedExtensions.size()));
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    for (uint32_t i = 0; i < count; i++) {
        auto expected = std::find_if(expectedExtensions.begin(), expectedExtensions.end(), [&](const auto &extension) { return extension.first == extensionProperties[i].name; });
        ASSERT_NE(expectedExtensions.end(), expected) << extensionProperties[i].name;
        EXPECT_EQ(expected->second, extensionProperties[i].version);
    }

    delete[] extensionProperties;
}

using DriverExtensionsTest = Test<ExtensionFixture>;

TEST_F(DriverExtensionsTest, whenAskingForExtensionsThenReturnCacheReservationExtBasedOnOs) {
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(new NEO::OSInterface());
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::make_unique<NEO::MockDriverModelDRM>());

    auto mockProductHelper = new MockProductHelper;
    mockProductHelper->isInterruptSupportedResult = true;
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->productHelper.reset(mockProductHelper);

    uint32_t count = 0;
    ze_result_t res = driverHandle->getExtensionProperties(&count, nullptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    extensionProperties.clear();
    extensionProperties.resize(count);
    res = driverHandle->getExtensionProperties(&count, extensionProperties.data());
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    verifyExtensionDefinition(ZE_CACHE_RESERVATION_EXT_NAME, ZE_CACHE_RESERVATION_EXT_VERSION_CURRENT);

    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(new NEO::OSInterface());
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::make_unique<NEO::MockDriverModelWDDM>());

    count = 0;
    res = driverHandle->getExtensionProperties(&count, nullptr);
    extensionProperties.clear();
    extensionProperties.resize(count);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = driverHandle->getExtensionProperties(&count, extensionProperties.data());
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    auto it = std::find_if(extensionProperties.begin(), extensionProperties.end(), [](const auto &extension) { return (strcmp(extension.name, ZE_CACHE_RESERVATION_EXT_NAME) == 0); });
    EXPECT_EQ(it, extensionProperties.end());

    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset();

    count = 0;
    res = driverHandle->getExtensionProperties(&count, nullptr);
    extensionProperties.clear();
    extensionProperties.resize(count);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    res = driverHandle->getExtensionProperties(&count, extensionProperties.data());
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    it = std::find_if(extensionProperties.begin(), extensionProperties.end(), [](const auto &extension) { return (strcmp(extension.name, ZE_CACHE_RESERVATION_EXT_NAME) == 0); });
    EXPECT_EQ(it, extensionProperties.end());
}

TEST_F(DriverExtensionsTest, whenAskingForExtensionsThenIpcMemHandleRangeExtIsReturnedForDrmOnly) {
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->productHelper.reset(new MockProductHelper);

    auto queryContainsIpcRange = [&]() {
        uint32_t count = 0;
        EXPECT_EQ(ZE_RESULT_SUCCESS, driverHandle->getExtensionProperties(&count, nullptr));
        std::vector<ze_driver_extension_properties_t> extensionProperties(count);
        EXPECT_EQ(ZE_RESULT_SUCCESS, driverHandle->getExtensionProperties(&count, extensionProperties.data()));
        return std::find_if(extensionProperties.begin(), extensionProperties.end(), [](const auto &extension) {
                   return (strcmp(extension.name, ZE_IPC_PHYS_MEM_HANDLE_RANGE_EXT_NAME) == 0);
               }) != extensionProperties.end();
    };

    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(new NEO::OSInterface());
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::make_unique<NEO::MockDriverModelDRM>());
    EXPECT_TRUE(queryContainsIpcRange());

    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(new NEO::OSInterface());
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::make_unique<NEO::MockDriverModelWDDM>());
    EXPECT_FALSE(queryContainsIpcRange());

    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset();
    EXPECT_FALSE(queryContainsIpcRange());
}

TEST_F(DriverExtensionsTest, whenQueryingExtensionCountOnlyThenIpcRangeExtensionIsGatedByDriverModelType) {
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->productHelper.reset(new MockProductHelper);

    uint32_t countWithDrm = 0u;
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(new NEO::OSInterface());
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::make_unique<NEO::MockDriverModelDRM>());
    EXPECT_EQ(ZE_RESULT_SUCCESS, driverHandle->getExtensionProperties(&countWithDrm, nullptr));

    uint32_t countWithWddm = 0u;
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(new NEO::OSInterface());
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::make_unique<NEO::MockDriverModelWDDM>());
    EXPECT_EQ(ZE_RESULT_SUCCESS, driverHandle->getExtensionProperties(&countWithWddm, nullptr));

    uint32_t countWithoutDriverModel = 0u;
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset();
    EXPECT_EQ(ZE_RESULT_SUCCESS, driverHandle->getExtensionProperties(&countWithoutDriverModel, nullptr));

    EXPECT_GE(countWithDrm, countWithoutDriverModel);
    EXPECT_GE(countWithWddm, countWithoutDriverModel);
}

TEST_F(DriverExtensionsTest, givenDriverModelNeitherDrmNorWddmWhenAskingForExtensionsThenIpcMemHandleRangeExtIsNotReturned) {
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->productHelper.reset(new MockProductHelper);
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(new NEO::OSInterface());
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::make_unique<NEO::MockDriverModel>());

    uint32_t count = 0;
    EXPECT_EQ(ZE_RESULT_SUCCESS, driverHandle->getExtensionProperties(&count, nullptr));
    std::vector<ze_driver_extension_properties_t> extensionProperties(count);
    EXPECT_EQ(ZE_RESULT_SUCCESS, driverHandle->getExtensionProperties(&count, extensionProperties.data()));

    auto it = std::find_if(extensionProperties.begin(), extensionProperties.end(), [](const auto &extension) {
        return (strcmp(extension.name, ZE_IPC_PHYS_MEM_HANDLE_RANGE_EXT_NAME) == 0);
    });
    EXPECT_EQ(it, extensionProperties.end());
}

TEST_F(DriverVersionTest, givenExternalAllocatorWhenCallingGetExtensionPropertiesThenBindlessImageExtensionIsReturned) {
    DebugManagerStateRestore restorer;
    NEO::debugManager.flags.UseBindlessMode.set(1);
    NEO::debugManager.flags.UseExternalAllocatorForSshAndDsh.set(1);
    NEO::debugManager.flags.EnableDeviceUsmAllocationPool.set(0);
    NEO::debugManager.flags.EnableHostUsmAllocationPool.set(0);

    auto hwInfo = *NEO::defaultHwInfo;
    NEO::MockDevice *neoDevice = NEO::MockDevice::createWithNewExecutionEnvironment<NEO::MockDevice>(&hwInfo);
    NEO::DeviceVector devices;
    devices.push_back(std::unique_ptr<NEO::Device>(neoDevice));
    NEO::MockDevice *neoDevice2 = NEO::MockDevice::createWithNewExecutionEnvironment<NEO::MockDevice>(&hwInfo);

    NEO::debugManager.flags.UseBindlessMode.set(0);
    NEO::debugManager.flags.UseExternalAllocatorForSshAndDsh.set(0);
    NEO::MockDevice *neoDevice3 = NEO::MockDevice::createWithNewExecutionEnvironment<NEO::MockDevice>(&hwInfo);
    devices.push_back(std::unique_ptr<NEO::Device>(neoDevice3));
    devices.push_back(std::unique_ptr<NEO::Device>(neoDevice2));

    ze_result_t res;
    auto driverHandle = DriverHandle::create(std::move(devices), &res);

    uint32_t count = 0;
    res = driverHandle->getExtensionProperties(&count, nullptr);
    EXPECT_GT(count, static_cast<uint32_t>(driverHandle->standardExtensions.size() + driverHandle->experimentalExtensions.size()));
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    ze_driver_extension_properties_t *extensionProperties = new ze_driver_extension_properties_t[count];
    res = driverHandle->getExtensionProperties(&count, extensionProperties);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    bool extensionFound = false;
    for (uint32_t i = 0; i < count; i++) {
        auto extension = extensionProperties[i];
        if (strcmp(extension.name, ZE_BINDLESS_IMAGE_EXP_NAME) == 0) {
            EXPECT_FALSE(extensionFound);
            extensionFound = true;
        }
    }
    EXPECT_TRUE(extensionFound);

    delete[] extensionProperties;
    delete driverHandle;
}

TEST_F(DriverVersionTest, WhenGettingDriverVersionThenExpectedDriverVersionIsReturned) {
    ze_driver_properties_t properties{ZE_STRUCTURE_TYPE_DRIVER_PROPERTIES};
    ze_result_t res = driverHandle->getProperties(&properties);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    auto expectedDriverVersion = static_cast<uint32_t>(DriverHandle::initialDriverVersionValue);
    expectedDriverVersion += static_cast<uint32_t>(NEO_VERSION_BUILD);
    EXPECT_EQ(expectedDriverVersion, properties.driverVersion);
}

TEST_F(DriverVersionTest, GivenDebugOverrideWhenGettingDriverVersionThenExpectedOverrideDriverVersionIsReturned) {
    DebugManagerStateRestore restorer;
    NEO::debugManager.flags.OverrideDriverVersion.set(0);

    ze_driver_properties_t properties{ZE_STRUCTURE_TYPE_DRIVER_PROPERTIES};
    ze_result_t res = driverHandle->getProperties(&properties);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    uint32_t expectedDriverVersion = 0;
    EXPECT_EQ(expectedDriverVersion, properties.driverVersion);

    NEO::debugManager.flags.OverrideDriverVersion.set(10);

    res = driverHandle->getProperties(&properties);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    expectedDriverVersion = 10;
    EXPECT_EQ(expectedDriverVersion, properties.driverVersion);

    NEO::debugManager.flags.OverrideDriverVersion.set(DriverHandle::initialDriverVersionValue + 20);

    res = driverHandle->getProperties(&properties);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    expectedDriverVersion = DriverHandle::initialDriverVersionValue + 20;
    EXPECT_EQ(expectedDriverVersion, properties.driverVersion);
}

TEST_F(DriverVersionTest, GivenOverrideVersionBuildWhenGettingDriverVersionThenForcedVersionBuildIsUsed) {
    DebugManagerStateRestore restorer;
    uint32_t version = 20u;
    NEO::debugManager.flags.OverrideVersionBuild.set(version);

    ze_driver_properties_t properties{ZE_STRUCTURE_TYPE_DRIVER_PROPERTIES};
    ze_result_t res = driverHandle->getProperties(&properties);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    EXPECT_EQ(static_cast<uint32_t>(DriverHandle::initialDriverVersionValue) + version, properties.driverVersion);

    version = 3900u;
    NEO::debugManager.flags.OverrideVersionBuild.set(version);

    res = driverHandle->getProperties(&properties);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    EXPECT_EQ(static_cast<uint32_t>(DriverHandle::initialDriverVersionValue) + version, properties.driverVersion);
}

TEST_F(DriverVersionTest, givenCallToGetDriverPropertiesThenUuidIsSet) {

    ze_driver_properties_t properties{ZE_STRUCTURE_TYPE_DRIVER_PROPERTIES};
    ze_result_t res = driverHandle->getProperties(&properties);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    uint64_t uuid = 0u;
    memcpy_s(&uuid, sizeof(uuid), properties.uuid.id, sizeof(uuid));

    auto uniqueId = static_cast<uint32_t>((uuid & 0xFFFFFFFF00000000) >> 32);
    EXPECT_NE(0u, uniqueId);

    auto driverVersion = static_cast<uint32_t>(uuid & 0xFFFFFFFF);
    auto expectedDriverVersion = static_cast<uint32_t>(DriverHandle::initialDriverVersionValue);
    expectedDriverVersion += static_cast<uint32_t>(NEO_VERSION_BUILD);
    EXPECT_EQ(expectedDriverVersion, driverVersion);
}

TEST_F(DriverVersionTest, whenCallingGetDriverPropertiesRepeatedlyThenTheSameUuidIsReturned) {

    ze_driver_properties_t properties{ZE_STRUCTURE_TYPE_DRIVER_PROPERTIES};
    ze_result_t res = driverHandle->getProperties(&properties);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    for (uint32_t i = 0; i < 32; i++) {
        ze_driver_properties_t newProperties{ZE_STRUCTURE_TYPE_DRIVER_PROPERTIES};
        res = driverHandle->getProperties(&newProperties);
        EXPECT_EQ(ZE_RESULT_SUCCESS, res);

        EXPECT_EQ(0, memcmp(properties.uuid.id, newProperties.uuid.id, sizeof(uint64_t)));
    }
}

using ImportNTHandle = Test<DeviceFixture>;

namespace {
class MemoryManagerNTHandleMock : public NEO::OsAgnosticMemoryManager {
  public:
    MemoryManagerNTHandleMock(NEO::ExecutionEnvironment &executionEnvironment) : NEO::OsAgnosticMemoryManager(executionEnvironment) {}

    NEO::GraphicsAllocation *createGraphicsAllocationFromSharedHandle(const OsHandleData &osHandleData, const AllocationProperties &properties, bool requireSpecificBitness, bool isHostIpcAllocation, bool reuseSharedAllocation, void *mapPointer) override {
        ++importCalled;
        lastImportedHandle = osHandleData.handle;
        lastImportedSize = properties.size;
        if (failImport) {
            return nullptr;
        }
        auto graphicsAllocation = createMemoryAllocation(properties.allocationType, nullptr, reinterpret_cast<void *>(1), 1,
                                                         4096u, osHandleData.handle, MemoryPool::systemCpuInaccessible,
                                                         properties.rootDeviceIndex, false);
        graphicsAllocation->setSharedHandle(osHandleData.handle);
        graphicsAllocation->set32BitAllocation(false);
        GmmRequirements gmmRequirements{};
        gmmRequirements.allowLargePages = true;
        gmmRequirements.preferCompressed = false;
        graphicsAllocation->setDefaultGmm(std::make_unique<Gmm>(executionEnvironment.rootDeviceEnvironments[0]->getGmmHelper(), nullptr, 1, 0, GmmResourceUsageType::oclBuffer, StorageInfo{}, gmmRequirements));
        return graphicsAllocation;
    }

    NEO::GraphicsAllocation *createGraphicsAllocationFromSharedName(const void *name, ExternalMemoryType type, const OsHandleData &osHandleData, const AllocationProperties &properties, bool reuseSharedAllocation, AllocationStatus &status) override {
        ++sharedNameCalled;
        lastSharedName = name;
        lastExternalMemoryType = type;
        if (failSharedName) {
            status = AllocationStatus::InvalidName;
            return nullptr;
        }
        auto allocation = createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, reuseSharedAllocation, nullptr);
        status = allocation != nullptr ? AllocationStatus::Success : AllocationStatus::Error;
        return allocation;
    }

    uint32_t importCalled = 0u;
    NEO::osHandle lastImportedHandle = 0u;
    size_t lastImportedSize = 0u;
    uint32_t sharedNameCalled = 0u;
    const void *lastSharedName = nullptr;
    NEO::ExternalMemoryType lastExternalMemoryType = NEO::ExternalMemoryType::opaqueFd;
    bool failSharedName = false;
    bool failImport = false;
};
} // namespace

using ImportNTHandleWithMockMemoryManager = Test<DeviceFixtureWithCustomMemoryManager<MemoryManagerNTHandleMock>>;

HWTEST_F(ImportNTHandleWithMockMemoryManager, givenCallToImportNTHandleWithHostBufferMemoryAllocationTypeThenHostUnifiedMemoryIsSetInImportedAllocDataAndAllocationIsNotRegisteredInSvmManager) {
    delete driverHandle->svmAllocsManager;
    driverHandle->setMemoryManager(execEnv->memoryManager.get());
    driverHandle->svmAllocsManager = new NEO::SVMAllocsManager(execEnv->memoryManager.get());

    uint64_t imageHandle = 0x1;
    NEO::AllocationType allocationType = NEO::AllocationType::bufferHostMemory;
    NEO::SvmAllocationData importedAllocData(device->getRootDeviceIndex());
    auto imported = driverHandle->importNTHandle(device->toHandle(), {.ntHandle = &imageHandle}, 0u, allocationType, true, 0u, false, 0u, importedAllocData);
    ASSERT_NE(nullptr, imported.first);
    EXPECT_NE(nullptr, imported.second);

    EXPECT_EQ(nullptr, driverHandle->svmAllocsManager->getSVMAlloc(imported.second));
    EXPECT_EQ(InternalMemoryType::hostUnifiedMemory, importedAllocData.memoryType);
    EXPECT_TRUE(importedAllocData.isImportedAllocation);
    EXPECT_EQ(imported.first, importedAllocData.gpuAllocations.getDefaultGraphicsAllocation());

    driverHandle->getMemoryManager()->freeGraphicsMemory(imported.first);
}

HWTEST_F(ImportNTHandleWithMockMemoryManager, givenCallToImportNTHandleWithBufferMemoryAllocationTypeThenDeviceUnifiedMemoryIsSetInImportedAllocDataAndAllocationIsNotRegisteredInSvmManager) {
    delete driverHandle->svmAllocsManager;
    driverHandle->setMemoryManager(execEnv->memoryManager.get());
    driverHandle->svmAllocsManager = new NEO::SVMAllocsManager(execEnv->memoryManager.get());

    uint64_t imageHandle = 0x1;
    NEO::AllocationType allocationType = NEO::AllocationType::buffer;
    NEO::SvmAllocationData importedAllocData(device->getRootDeviceIndex());
    auto imported = driverHandle->importNTHandle(device->toHandle(), {.ntHandle = &imageHandle}, 0u, allocationType, false, 0u, false, 0u, importedAllocData);
    ASSERT_NE(nullptr, imported.first);
    EXPECT_NE(nullptr, imported.second);

    EXPECT_EQ(nullptr, driverHandle->svmAllocsManager->getSVMAlloc(imported.second));
    EXPECT_EQ(InternalMemoryType::deviceUnifiedMemory, importedAllocData.memoryType);
    EXPECT_TRUE(importedAllocData.isImportedAllocation);
    EXPECT_EQ(imported.first, importedAllocData.gpuAllocations.getDefaultGraphicsAllocation());

    driverHandle->getMemoryManager()->freeGraphicsMemory(imported.first);
}

HWTEST_F(ImportNTHandleWithMockMemoryManager, givenNTHandleWhenCreatingDeviceMemoryThenSuccessIsReturned) {
    ze_device_mem_alloc_desc_t devDesc = {};
    devDesc.stype = ZE_STRUCTURE_TYPE_DEVICE_MEM_ALLOC_DESC;

    uint64_t imageHandle = 0x1;
    ze_external_memory_import_win32_handle_t importNTHandle = {};
    importNTHandle.handle = &imageHandle;
    importNTHandle.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_OPAQUE_WIN32;
    importNTHandle.stype = ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMPORT_WIN32;
    devDesc.pNext = &importNTHandle;

    delete driverHandle->svmAllocsManager;
    driverHandle->setMemoryManager(execEnv->memoryManager.get());
    driverHandle->svmAllocsManager = new NEO::SVMAllocsManager(execEnv->memoryManager.get());

    void *ptr;
    auto result = context->allocDeviceMem(device, &devDesc, 100, 1, &ptr);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
    auto alloc = driverHandle->getSvmAllocsManager()->getSVMAlloc(ptr);
    ASSERT_EQ(alloc->gpuAllocations.getGraphicsAllocation(device->getRootDeviceIndex())->peekSharedHandle(), NEO::toOsHandle(importNTHandle.handle));
    EXPECT_EQ(100u, memoryManager->lastImportedSize);
    result = context->freeMem(ptr);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
}

HWTEST_F(ImportNTHandleWithMockMemoryManager, givenNTHandleWhenCreatingHostMemoryThenSuccessIsReturned) {
    ze_host_mem_alloc_desc_t hostDesc = {};
    hostDesc.stype = ZE_STRUCTURE_TYPE_HOST_MEM_ALLOC_DESC;

    uint64_t imageHandle = 0x1;
    ze_external_memory_import_win32_handle_t importNTHandle = {};
    importNTHandle.handle = &imageHandle;
    importNTHandle.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_OPAQUE_WIN32;
    importNTHandle.stype = ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMPORT_WIN32;
    hostDesc.pNext = &importNTHandle;

    delete driverHandle->svmAllocsManager;
    driverHandle->setMemoryManager(execEnv->memoryManager.get());
    driverHandle->svmAllocsManager = new NEO::SVMAllocsManager(execEnv->memoryManager.get());

    void *ptr = nullptr;
    auto result = context->allocHostMem(&hostDesc, 100, 1, &ptr);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
    auto alloc = driverHandle->getSvmAllocsManager()->getSVMAlloc(ptr);
    ASSERT_EQ(alloc->gpuAllocations.getGraphicsAllocation(device->getRootDeviceIndex())->peekSharedHandle(), NEO::toOsHandle(importNTHandle.handle));
    EXPECT_EQ(100u, memoryManager->lastImportedSize);
    result = context->freeMem(ptr);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
}

TEST_F(ImportNTHandleWithMockMemoryManager, givenNamedNTHandleWhenCreatingDeviceMemoryThenAllocationIsCreatedFromSharedNameAndSuccessIsReturned) {
    const char16_t name[] = u"caf\u00e9";
    ze_external_memory_import_win32_handle_t importNTHandle = {};
    importNTHandle.stype = ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMPORT_WIN32;
    importNTHandle.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_D3D12_RESOURCE;
    importNTHandle.name = name;
    ze_device_mem_alloc_desc_t devDesc = {};
    devDesc.stype = ZE_STRUCTURE_TYPE_DEVICE_MEM_ALLOC_DESC;
    devDesc.pNext = &importNTHandle;

    void *ptr = nullptr;
    auto result = context->allocDeviceMem(device, &devDesc, 100, 1, &ptr);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
    EXPECT_NE(ptr, nullptr);
    EXPECT_EQ(1u, memoryManager->sharedNameCalled);
    EXPECT_EQ(static_cast<const void *>(name), memoryManager->lastSharedName);
    EXPECT_EQ(NEO::ExternalMemoryType::d3d12Resource, memoryManager->lastExternalMemoryType);
    EXPECT_EQ(1u, memoryManager->importCalled);
    EXPECT_EQ(100u, memoryManager->lastImportedSize);
    auto allocData = driverHandle->getSvmAllocsManager()->getSVMAlloc(ptr);
    ASSERT_NE(allocData, nullptr);
    EXPECT_EQ(allocData->memoryType, InternalMemoryType::deviceUnifiedMemory);

    result = context->freeMem(ptr);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
}

TEST_F(ImportNTHandleWithMockMemoryManager, givenNamedOpaqueWin32HandleWhenCreatingDeviceMemoryThenOpaqueWin32TypeIsPassed) {
    const char16_t name[] = u"myMemory";
    ze_external_memory_import_win32_handle_t importNTHandle = {};
    importNTHandle.stype = ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMPORT_WIN32;
    importNTHandle.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_OPAQUE_WIN32;
    importNTHandle.name = name;
    ze_device_mem_alloc_desc_t devDesc = {};
    devDesc.stype = ZE_STRUCTURE_TYPE_DEVICE_MEM_ALLOC_DESC;
    devDesc.pNext = &importNTHandle;

    void *ptr = nullptr;
    auto result = context->allocDeviceMem(device, &devDesc, 100, 1, &ptr);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
    EXPECT_EQ(1u, memoryManager->sharedNameCalled);
    EXPECT_EQ(NEO::ExternalMemoryType::opaqueWin32, memoryManager->lastExternalMemoryType);

    result = context->freeMem(ptr);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
}

TEST_F(ImportNTHandleWithMockMemoryManager, givenNamedD3D12ResourceWhenCreatingHostMemoryThenD3D12ResourceTypeIsPassed) {
    const char16_t name[] = u"myMemory";
    ze_external_memory_import_win32_handle_t importNTHandle = {};
    importNTHandle.stype = ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMPORT_WIN32;
    importNTHandle.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_D3D12_RESOURCE;
    importNTHandle.name = name;
    ze_host_mem_alloc_desc_t hostDesc = {};
    hostDesc.stype = ZE_STRUCTURE_TYPE_HOST_MEM_ALLOC_DESC;
    hostDesc.pNext = &importNTHandle;

    void *ptr = nullptr;
    auto result = context->allocHostMem(&hostDesc, 100, 1, &ptr);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
    EXPECT_EQ(1u, memoryManager->sharedNameCalled);
    EXPECT_EQ(NEO::ExternalMemoryType::d3d12Resource, memoryManager->lastExternalMemoryType);

    result = context->freeMem(ptr);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
}

TEST_F(ImportNTHandleWithMockMemoryManager, givenNamedNTHandleWhenCreatingHostMemoryThenAllocationIsCreatedFromSharedNameAndSuccessIsReturned) {
    const char16_t name[] = u"myMemory";
    ze_external_memory_import_win32_handle_t importNTHandle = {};
    importNTHandle.stype = ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMPORT_WIN32;
    importNTHandle.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_OPAQUE_WIN32;
    importNTHandle.name = name;
    ze_host_mem_alloc_desc_t hostDesc = {};
    hostDesc.stype = ZE_STRUCTURE_TYPE_HOST_MEM_ALLOC_DESC;
    hostDesc.pNext = &importNTHandle;

    void *ptr = nullptr;
    auto result = context->allocHostMem(&hostDesc, 100, 1, &ptr);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
    EXPECT_NE(ptr, nullptr);
    EXPECT_EQ(1u, memoryManager->sharedNameCalled);
    EXPECT_EQ(static_cast<const void *>(name), memoryManager->lastSharedName);
    EXPECT_EQ(NEO::ExternalMemoryType::opaqueWin32, memoryManager->lastExternalMemoryType);
    EXPECT_EQ(1u, memoryManager->importCalled);
    EXPECT_EQ(100u, memoryManager->lastImportedSize);
    auto allocData = driverHandle->getSvmAllocsManager()->getSVMAlloc(ptr);
    ASSERT_NE(allocData, nullptr);
    EXPECT_EQ(allocData->memoryType, InternalMemoryType::hostUnifiedMemory);

    result = context->freeMem(ptr);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
}

TEST_F(ImportNTHandleWithMockMemoryManager, givenBothNTHandleAndNameWhenCreatingDeviceOrHostMemoryThenInvalidArgumentIsReturnedAndNothingIsImported) {
    uint64_t ntHandle = 0x1;
    const char16_t name[] = u"myMemory";
    ze_external_memory_import_win32_handle_t importNTHandle = {};
    importNTHandle.stype = ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMPORT_WIN32;
    importNTHandle.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_OPAQUE_WIN32;
    importNTHandle.handle = &ntHandle;
    importNTHandle.name = name;

    ze_device_mem_alloc_desc_t devDesc = {};
    devDesc.stype = ZE_STRUCTURE_TYPE_DEVICE_MEM_ALLOC_DESC;
    devDesc.pNext = &importNTHandle;
    void *ptr = nullptr;
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, context->allocDeviceMem(device, &devDesc, 100, 1, &ptr));

    ze_host_mem_alloc_desc_t hostDesc = {};
    hostDesc.stype = ZE_STRUCTURE_TYPE_HOST_MEM_ALLOC_DESC;
    hostDesc.pNext = &importNTHandle;
    ptr = nullptr;
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, context->allocHostMem(&hostDesc, 100, 1, &ptr));

    EXPECT_EQ(0u, memoryManager->sharedNameCalled);
    EXPECT_EQ(0u, memoryManager->importCalled);
}

TEST_F(ImportNTHandleWithMockMemoryManager, givenNameThatCannotBeOpenedWhenCreatingDeviceOrHostMemoryThenInvalidArgumentIsReturned) {
    memoryManager->failSharedName = true;
    const char16_t name[] = u"myMemory";
    ze_external_memory_import_win32_handle_t importNTHandle = {};
    importNTHandle.stype = ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMPORT_WIN32;
    importNTHandle.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_OPAQUE_WIN32;
    importNTHandle.name = name;

    ze_device_mem_alloc_desc_t devDesc = {};
    devDesc.stype = ZE_STRUCTURE_TYPE_DEVICE_MEM_ALLOC_DESC;
    devDesc.pNext = &importNTHandle;
    void *ptr = nullptr;
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, context->allocDeviceMem(device, &devDesc, 100, 1, &ptr));
    EXPECT_EQ(nullptr, ptr);

    ze_host_mem_alloc_desc_t hostDesc = {};
    hostDesc.stype = ZE_STRUCTURE_TYPE_HOST_MEM_ALLOC_DESC;
    hostDesc.pNext = &importNTHandle;
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, context->allocHostMem(&hostDesc, 100, 1, &ptr));
    EXPECT_EQ(nullptr, ptr);

    EXPECT_EQ(2u, memoryManager->sharedNameCalled);
    EXPECT_EQ(0u, memoryManager->importCalled);
}

TEST_F(ImportNTHandleWithMockMemoryManager, givenNameAndImportFailsWhenCreatingDeviceOrHostMemoryThenInvalidArgumentIsReturned) {
    memoryManager->failImport = true;
    const char16_t name[] = u"myMemory";
    ze_external_memory_import_win32_handle_t importNTHandle = {};
    importNTHandle.stype = ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMPORT_WIN32;
    importNTHandle.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_OPAQUE_WIN32;
    importNTHandle.name = name;

    ze_device_mem_alloc_desc_t devDesc = {};
    devDesc.stype = ZE_STRUCTURE_TYPE_DEVICE_MEM_ALLOC_DESC;
    devDesc.pNext = &importNTHandle;
    void *ptr = nullptr;
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, context->allocDeviceMem(device, &devDesc, 100, 1, &ptr));
    EXPECT_EQ(nullptr, ptr);

    ze_host_mem_alloc_desc_t hostDesc = {};
    hostDesc.stype = ZE_STRUCTURE_TYPE_HOST_MEM_ALLOC_DESC;
    hostDesc.pNext = &importNTHandle;
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, context->allocHostMem(&hostDesc, 100, 1, &ptr));
    EXPECT_EQ(nullptr, ptr);

    EXPECT_EQ(2u, memoryManager->sharedNameCalled);
    EXPECT_EQ(2u, memoryManager->importCalled);
}

TEST_F(ImportNTHandleWithMockMemoryManager, givenNTHandleWithoutNameWhenCreatingDeviceMemoryThenAllocationIsCreatedFromSharedHandle) {
    uint64_t handle = 0x1;
    ze_external_memory_import_win32_handle_t importNTHandle = {};
    importNTHandle.stype = ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMPORT_WIN32;
    importNTHandle.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_OPAQUE_WIN32;
    importNTHandle.handle = &handle;
    ze_device_mem_alloc_desc_t devDesc = {};
    devDesc.stype = ZE_STRUCTURE_TYPE_DEVICE_MEM_ALLOC_DESC;
    devDesc.pNext = &importNTHandle;

    void *ptr = nullptr;
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->allocDeviceMem(device, &devDesc, 100, 1, &ptr));
    EXPECT_NE(nullptr, ptr);
    EXPECT_EQ(NEO::toOsHandle(&handle), memoryManager->lastImportedHandle);
    EXPECT_EQ(0u, memoryManager->sharedNameCalled);

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(ptr));
}

HWTEST_F(ImportNTHandleWithMockMemoryManager, whenCallingCreateGraphicsAllocationFromMultipleSharedHandlesFromOsAgnosticMemoryManagerThenNullptrIsReturned) {
    delete driverHandle->svmAllocsManager;
    driverHandle->setMemoryManager(execEnv->memoryManager.get());
    driverHandle->svmAllocsManager = new NEO::SVMAllocsManager(execEnv->memoryManager.get());

    std::vector<osHandle> handles{6, 7};
    AllocationProperties properties = {device->getRootDeviceIndex(),
                                       true,
                                       MemoryConstants::pageSize,
                                       AllocationType::buffer,
                                       false,
                                       device->getNEODevice()->getDeviceBitfield()};
    bool requireSpecificBitness{};
    bool isHostIpcAllocation{};
    auto ptr = execEnv->memoryManager->createGraphicsAllocationFromMultipleSharedHandles(handles, properties, requireSpecificBitness, isHostIpcAllocation, true, nullptr);
    EXPECT_EQ(nullptr, ptr);
}

constexpr size_t invalidHandle = 0xffffffff;

HWTEST_F(ImportNTHandle, givenNotExistingNTHandleWhenCreatingDeviceMemoryThenErrorIsReturned) {
    ze_device_mem_alloc_desc_t devDesc = {};
    devDesc.stype = ZE_STRUCTURE_TYPE_DEVICE_MEM_ALLOC_DESC;

    ze_external_memory_import_win32_handle_t importNTHandle = {};
    importNTHandle.handle = reinterpret_cast<void *>(invalidHandle);
    importNTHandle.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_OPAQUE_WIN32;
    importNTHandle.stype = ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMPORT_WIN32;
    devDesc.pNext = &importNTHandle;

    void *ptr = nullptr;

    auto result = context->allocDeviceMem(device, &devDesc, 100, 1, &ptr);

    EXPECT_EQ(result, ZE_RESULT_ERROR_INVALID_ARGUMENT);
}

HWTEST_F(ImportNTHandle, givenNotExistingNTHandleWhenCreatingHostMemoryThenErrorIsReturned) {
    ze_host_mem_alloc_desc_t hostDesc = {};
    hostDesc.stype = ZE_STRUCTURE_TYPE_HOST_MEM_ALLOC_DESC;

    ze_external_memory_import_win32_handle_t importNTHandle = {};
    importNTHandle.handle = reinterpret_cast<void *>(invalidHandle);
    importNTHandle.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_OPAQUE_WIN32;
    importNTHandle.stype = ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMPORT_WIN32;
    hostDesc.pNext = &importNTHandle;

    void *ptr = nullptr;
    auto result = context->allocHostMem(&hostDesc, 100, 1, &ptr);

    EXPECT_EQ(result, ZE_RESULT_ERROR_INVALID_ARGUMENT);
}

TEST(DriverTestFamilySupport, whenInitializingDriverOnSupportedFamilyThenDriverIsCreated) {

    ze_result_t returnValue;
    NEO::HardwareInfo hwInfo = *NEO::defaultHwInfo.get();

    NEO::MockDevice *neoDevice = NEO::MockDevice::createWithNewExecutionEnvironment<NEO::MockDevice>(&hwInfo);
    NEO::DeviceVector devices;
    devices.push_back(std::unique_ptr<NEO::Device>(neoDevice));

    auto driverHandle = DriverHandle::create(std::move(devices), &returnValue);
    EXPECT_NE(nullptr, driverHandle);
    delete driverHandle;
}

TEST(DriverTest, givenDriverHandleWhenInitializingThenSvmAllocsManagerIsSetBeforeDeviceCreate) {
    ze_result_t returnValue = ZE_RESULT_SUCCESS;
    NEO::HardwareInfo hwInfo = *NEO::defaultHwInfo.get();
    NEO::MockDevice *neoDevice = NEO::MockDevice::createWithNewExecutionEnvironment<NEO::MockDevice>(&hwInfo);
    NEO::DeviceVector devices;
    devices.push_back(std::unique_ptr<NEO::Device>(neoDevice));

    auto driverHandle = whiteboxCast(static_cast<::L0::DriverHandle *>(DriverHandle::create(std::move(devices), &returnValue)));
    ASSERT_NE(nullptr, driverHandle);

    auto builtinsLib = static_cast<MockBuiltInKernelLibImpl *>(driverHandle->devices[0]->getBuiltinFunctionsLib());
    if (builtinsLib) {
        EXPECT_NE(nullptr, builtinsLib->svmAllocsManagerAtCreation);
    }

    delete driverHandle;
}

TEST(DriverTest, givenNullEnvVariableWhenCreatingDriverThenEnableProgramDebuggingIsFalse) {
    DebugManagerStateRestore restorer;
    NEO::debugManager.flags.ZET_ENABLE_PROGRAM_DEBUGGING.set(0);

    ze_result_t returnValue;
    NEO::HardwareInfo hwInfo = *NEO::defaultHwInfo.get();

    NEO::MockDevice *neoDevice = NEO::MockDevice::createWithNewExecutionEnvironment<NEO::MockDevice>(&hwInfo);
    NEO::DeviceVector devices;
    devices.push_back(std::unique_ptr<NEO::Device>(neoDevice));

    auto driverHandle = whiteboxCast(static_cast<::L0::DriverHandle *>(DriverHandle::create(std::move(devices), &returnValue)));
    EXPECT_NE(nullptr, driverHandle);

    EXPECT_EQ(NEO::DebuggingMode::disabled, driverHandle->enableProgramDebugging);

    delete driverHandle;
}

using DriverImpTest = ::testing::Test;

TEST_F(DriverImpTest, givenDriverImpWhenInitializedThenEnvVariablesAreRead) {
    ze_result_t result = ZE_RESULT_ERROR_UNINITIALIZED;
    Driver driver;
    driver.initialize(&result);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    auto driverHandle = static_cast<L0::DriverHandle *>((*globalDriverHandles)[0]);

    delete driverHandle;
    globalDriverHandles->clear();
}

TEST_F(DriverImpTest, givenLogKernelDispatchStatsAndStaleReportWhenDriverImpIsInitializedThenStaleReportIsOverwritten) {
    DebugManagerStateRestore restorer;
    NEO::debugManager.flags.LogKernelDispatchStats.set(true);
    const auto reportFileName = NEO::getKernelDispatchStatsFileName();
    NEO::writeDataToFile(reportFileName.c_str(), "staleReport", false);

    ze_result_t result = ZE_RESULT_ERROR_UNINITIALIZED;
    Driver driver;
    driver.initialize(&result);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    ASSERT_FALSE(globalDriverHandles->empty());
    auto driverHandle = static_cast<L0::DriverHandle *>((*globalDriverHandles)[0]);
    delete driverHandle;
    globalDriverHandles->clear();

    ASSERT_TRUE(virtualFileExists(reportFileName));
    const auto report = NEO::virtualFileList[reportFileName].str();
    removeVirtualFile(reportFileName);
    if (NEO::FileLogger<globalDebugFunctionalityLevel>::enabled()) {
        EXPECT_TRUE(report.starts_with("kernelName,"));
    } else {
        EXPECT_EQ(std::string("staleReport"), report);
    }
}

TEST_F(DriverImpTest, givenLogKernelDispatchStatsAndTrackedDispatchesWhenDriverImpIsInitializedThenTrackedDispatchesAreCleared) {
    DebugManagerStateRestore restorer;
    NEO::debugManager.flags.LogKernelDispatchStats.set(true);
    auto &trackedDispatches = kernelDispatchStatsReporter().getKernelDispatchStats();
    NEO::KernelDispatchStats stats{};
    stats.kernelName = "inheritedKernel";
    trackedDispatches.trackDispatch(stats);

    ze_result_t result = ZE_RESULT_ERROR_UNINITIALIZED;
    Driver driver;
    driver.initialize(&result);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    ASSERT_FALSE(globalDriverHandles->empty());
    auto driverHandle = static_cast<L0::DriverHandle *>((*globalDriverHandles)[0]);
    delete driverHandle;
    globalDriverHandles->clear();

    EXPECT_TRUE(trackedDispatches.isEmpty());
    removeVirtualFile(NEO::getKernelDispatchStatsFileName());
}

TEST_F(DriverImpTest, givenLogKernelDispatchStatsDisabledWhenDriverImpIsInitializedThenReportIsNotWritten) {
    DebugManagerStateRestore restorer;
    NEO::debugManager.flags.LogKernelDispatchStats.set(false);
    const auto reportFileName = NEO::getKernelDispatchStatsFileName();
    removeVirtualFile(reportFileName);

    ze_result_t result = ZE_RESULT_ERROR_UNINITIALIZED;
    Driver driver;
    driver.initialize(&result);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    ASSERT_FALSE(globalDriverHandles->empty());
    auto driverHandle = static_cast<L0::DriverHandle *>((*globalDriverHandles)[0]);
    delete driverHandle;
    globalDriverHandles->clear();

    EXPECT_FALSE(virtualFileExists(reportFileName));
}

TEST(KernelDispatchStatsReporterTest, givenTrackedDispatchesWhenReporterIsDestroyedThenReportWithTrackedDispatchesIsWritten) {
    const auto reportFileName = NEO::getKernelDispatchStatsFileName();
    removeVirtualFile(reportFileName);
    TestFileLogger<globalDebugFunctionalityLevel> fileLogger(std::string("testfile"));

    {
        KernelDispatchStatsReporter reporter(fileLogger);
        NEO::KernelDispatchStats stats{};
        stats.kernelName = "reportedKernel";
        reporter.getKernelDispatchStats().trackDispatch(stats);
    }

    if (NEO::FileLogger<globalDebugFunctionalityLevel>::enabled()) {
        ASSERT_TRUE(virtualFileExists(reportFileName));
        const auto report = NEO::virtualFileList[reportFileName].str();
        EXPECT_TRUE(report.starts_with("kernelName,"));
        EXPECT_NE(std::string::npos, report.find("\"reportedKernel\","));
    } else {
        EXPECT_FALSE(virtualFileExists(reportFileName));
    }
    removeVirtualFile(reportFileName);
}

TEST_F(DriverImpTest, givenMissingMetricApiDependenciesWhenInitializingDriverImpThenGlobalDriverHandleIsNull) {

    NEO::HardwareInfo hwInfo = *NEO::defaultHwInfo.get();

    NEO::MockExecutionEnvironment mockExecutionEnvironment;
    const auto &productHelper = mockExecutionEnvironment.rootDeviceEnvironments[0]->getHelper<NEO::ProductHelper>();

    if (productHelper.isIpSamplingSupported(hwInfo)) {
        GTEST_SKIP();
    }

    DebugManagerStateRestore restorer;
    NEO::debugManager.flags.ZET_ENABLE_METRICS.set(true);

    ze_result_t result = ZE_RESULT_ERROR_UNINITIALIZED;
    Driver driver;
    driver.initialize(&result);
    EXPECT_NE(ZE_RESULT_SUCCESS, result);
    EXPECT_TRUE(globalDriverHandles->empty());
}

TEST_F(DriverImpTest, givenEnabledProgramDebuggingWhenCreatingExecutionEnvironmentThenDebuggingEnabledIsTrue) {

    DebugManagerStateRestore restorer;
    NEO::debugManager.flags.ZET_ENABLE_PROGRAM_DEBUGGING.set(1);

    ze_result_t result = ZE_RESULT_ERROR_UNINITIALIZED;
    Driver driver;
    driver.initialize(&result);

    ASSERT_FALSE(globalDriverHandles->empty());
    auto driverHandle = static_cast<L0::DriverHandle *>((*globalDriverHandles)[0]);
    EXPECT_TRUE(driverHandle->devices[0]->getNEODevice()->getExecutionEnvironment()->isDebuggingEnabled());

    delete driverHandle;
    globalDriverHandles->clear();
}

TEST_F(DriverImpTest, givenEnableProgramDebuggingWithValue2WhenCreatingExecutionEnvironmentThenDebuggingEnabledIsTrue) {

    DebugManagerStateRestore restorer;
    NEO::debugManager.flags.ZET_ENABLE_PROGRAM_DEBUGGING.set(2);

    ze_result_t result = ZE_RESULT_ERROR_UNINITIALIZED;
    Driver driver;
    driver.initialize(&result);

    ASSERT_FALSE(globalDriverHandles->empty());
    auto driverHandle = static_cast<L0::DriverHandle *>((*globalDriverHandles)[0]);
    EXPECT_TRUE(driverHandle->devices[0]->getNEODevice()->getExecutionEnvironment()->isDebuggingEnabled());

    delete driverHandle;
    globalDriverHandles->clear();
}

TEST_F(DriverImpTest, givenEnabledProgramDebuggingAndEnabledExperimentalOpenCLWhenCreatingExecutionEnvironmentThenDebuggingEnabledIsFalse) {
    DebugManagerStateRestore restorer;
    NEO::debugManager.flags.ExperimentalEnableL0DebuggerForOpenCL.set(true);
    NEO::debugManager.flags.ZET_ENABLE_PROGRAM_DEBUGGING.set(1);

    ze_result_t result = ZE_RESULT_ERROR_UNINITIALIZED;
    Driver driver;
    driver.initialize(&result);

    ASSERT_FALSE(globalDriverHandles->empty());
    auto driverHandle = static_cast<L0::DriverHandle *>((*globalDriverHandles)[0]);
    EXPECT_FALSE(driverHandle->devices[0]->getNEODevice()->getExecutionEnvironment()->isDebuggingEnabled());

    delete driverHandle;
    globalDriverHandles->clear();
}

TEST_F(DriverImpTest, givenEnableProgramDebuggingWithValue2AndEnabledExperimentalOpenCLWhenCreatingExecutionEnvironmentThenDebuggingEnabledIsFalse) {
    DebugManagerStateRestore restorer;
    NEO::debugManager.flags.ExperimentalEnableL0DebuggerForOpenCL.set(true);
    NEO::debugManager.flags.ZET_ENABLE_PROGRAM_DEBUGGING.set(2);

    ze_result_t result = ZE_RESULT_ERROR_UNINITIALIZED;
    Driver driver;
    driver.initialize(&result);

    ASSERT_FALSE(globalDriverHandles->empty());
    auto driverHandle = static_cast<L0::DriverHandle *>((*globalDriverHandles)[0]);
    EXPECT_FALSE(driverHandle->devices[0]->getNEODevice()->getExecutionEnvironment()->isDebuggingEnabled());

    delete driverHandle;
    globalDriverHandles->clear();
}

TEST_F(DriverImpTest, givenNoProgramDebuggingEnvVarWhenCreatingExecutionEnvironmentThenDebuggingEnabledIsFalse) {
    ze_result_t result = ZE_RESULT_ERROR_UNINITIALIZED;
    Driver driver;
    driver.initialize(&result);

    ASSERT_FALSE(globalDriverHandles->empty());

    auto driverHandle = static_cast<L0::DriverHandle *>((*globalDriverHandles)[0]);
    EXPECT_FALSE(driverHandle->devices[0]->getNEODevice()->getExecutionEnvironment()->isDebuggingEnabled());

    delete driverHandle;
    globalDriverHandles->clear();
}

TEST(DriverTest, givenProgramDebuggingEnvVarValue1WhenCreatingDriverThenEnableProgramDebuggingIsSetToTrue) {

    ze_result_t returnValue;
    NEO::HardwareInfo hwInfo = *NEO::defaultHwInfo.get();

    NEO::MockDevice *neoDevice = NEO::MockDevice::createWithNewExecutionEnvironment<NEO::MockDevice>(&hwInfo);
    NEO::DeviceVector devices;
    devices.push_back(std::unique_ptr<NEO::Device>(neoDevice));

    DebugManagerStateRestore restorer;
    NEO::debugManager.flags.ZET_ENABLE_PROGRAM_DEBUGGING.set(1);

    auto driverHandle = whiteboxCast(static_cast<::L0::DriverHandle *>(DriverHandle::create(std::move(devices), &returnValue)));
    EXPECT_NE(nullptr, driverHandle);

    EXPECT_TRUE(driverHandle->enableProgramDebugging == NEO::DebuggingMode::online);

    delete driverHandle;
}

TEST(DriverTest, givenProgramDebuggingEnvVarValue2WhenCreatingDriverThenEnableProgramDebuggingIsSetToTrue) {

    ze_result_t returnValue;
    NEO::HardwareInfo hwInfo = *NEO::defaultHwInfo.get();

    NEO::MockDevice *neoDevice = NEO::MockDevice::createWithNewExecutionEnvironment<NEO::MockDevice>(&hwInfo);
    NEO::DeviceVector devices;
    devices.push_back(std::unique_ptr<NEO::Device>(neoDevice));

    DebugManagerStateRestore restorer;
    NEO::debugManager.flags.ZET_ENABLE_PROGRAM_DEBUGGING.set(2);

    auto driverHandle = whiteboxCast(static_cast<::L0::DriverHandle *>(DriverHandle::create(std::move(devices), &returnValue)));
    EXPECT_NE(nullptr, driverHandle);

    EXPECT_TRUE(driverHandle->enableProgramDebugging == NEO::DebuggingMode::offline);

    delete driverHandle;
}

TEST(DriverTest, whenCreatingDriverThenDefaultContextWithAllDevicesIsCreated) {

    ze_result_t returnValue;
    NEO::HardwareInfo hwInfo = *NEO::defaultHwInfo.get();

    NEO::MockDevice *neoDevice = NEO::MockDevice::createWithNewExecutionEnvironment<NEO::MockDevice>(&hwInfo);
    NEO::DeviceVector devices;
    devices.push_back(std::unique_ptr<NEO::Device>(neoDevice));

    auto driverHandle = whiteboxCast(static_cast<::L0::DriverHandle *>(DriverHandle::create(std::move(devices), &returnValue)));
    EXPECT_NE(nullptr, driverHandle);

    auto defaultContext = driverHandle->getDefaultContext();
    ASSERT_NE(nullptr, defaultContext);

    auto context = static_cast<WhiteBox<::L0::Context> *>(defaultContext);

    EXPECT_NE(0u, context->numDevices);
    EXPECT_EQ(context->numDevices, context->devices.size());
    EXPECT_EQ(context->devices.size(), driverHandle->devices.size());
    for (auto i = 0u; i < context->numDevices; i++) {
        EXPECT_EQ(context->devices[i], driverHandle->devices[i]);
    }

    delete driverHandle;
}

TEST(DriverTest, givenDriverWhenGetDefaultContextApiIsCalledThenProperHandleIsReturned) {

    ze_result_t returnValue;
    NEO::HardwareInfo hwInfo = *NEO::defaultHwInfo.get();

    NEO::MockDevice *neoDevice = NEO::MockDevice::createWithNewExecutionEnvironment<NEO::MockDevice>(&hwInfo);
    NEO::DeviceVector devices;
    devices.push_back(std::unique_ptr<NEO::Device>(neoDevice));

    auto driverHandle = whiteboxCast(static_cast<::L0::DriverHandle *>(DriverHandle::create(std::move(devices), &returnValue)));
    EXPECT_NE(nullptr, driverHandle);

    auto defaultContext = ::zeDriverGetDefaultContext(driverHandle);

    EXPECT_NE(nullptr, defaultContext);

    EXPECT_EQ(defaultContext, driverHandle->getDefaultContext());

    delete driverHandle;
}

TEST(DriverTest, givenInvalidCompilerEnvironmentThenDependencyUnavailableErrorIsReturned) {
    VariableBackup<bool> backupUseMockSip{&MockSipData::useMockSip};
    DebugManagerStateRestore restorer;
    NEO::debugManager.flags.ZET_ENABLE_PROGRAM_DEBUGGING.set(1);
    NEO::debugManager.flags.DeferStateInitSubmissionToFirstRegularUsage.set(1);
    backupUseMockSip = true;

    ze_result_t result = ZE_RESULT_ERROR_UNINITIALIZED;
    Driver driver;
    auto oldFclDllName = Os::frontEndDllName;
    Os::frontEndDllName = "_invalidFCL";
    auto igcNameGuard = NEO::pushIgcDllName("_invalidIGC");
    driver.initialize(&result);
    EXPECT_EQ(result, ZE_RESULT_ERROR_DEPENDENCY_UNAVAILABLE);

    Os::frontEndDllName = oldFclDllName;

    ASSERT_TRUE(globalDriverHandles->empty());
}

TEST(DriverTest, givenGmmInitializationFailureWhenInitializingDriverThenDependencyUnavailableErrorIsReturned) {
    VariableBackup<UltHwConfig> backupUltHwConfig(&ultHwConfig);
    ultHwConfig.useMockedPrepareDeviceEnvironmentsFunc = false;
    VariableBackup<decltype(NEO::GmmHelper::createGmmContextWrapperFunc)> createGmmContextBackup(&NEO::GmmHelper::createGmmContextWrapperFunc, NEO::GmmClientContext::create<NEO::MockGmmClientContextWithFailingInitialize>);

    ze_result_t result = ZE_RESULT_ERROR_UNINITIALIZED;
    Driver driver;
    driver.initialize(&result);

    EXPECT_EQ(ZE_RESULT_ERROR_DEPENDENCY_UNAVAILABLE, result);
    EXPECT_TRUE(globalDriverHandles->empty());
}

TEST(DriverTest, givenInvalidCompilerEnvironmentAndEnableProgramDebuggingWithValue2ThenDependencyUnavailableErrorIsReturned) {
    VariableBackup<bool> backupUseMockSip{&MockSipData::useMockSip};
    DebugManagerStateRestore restorer;
    NEO::debugManager.flags.ZET_ENABLE_PROGRAM_DEBUGGING.set(2);
    NEO::debugManager.flags.DeferStateInitSubmissionToFirstRegularUsage.set(1);
    backupUseMockSip = true;

    ze_result_t result = ZE_RESULT_ERROR_UNINITIALIZED;
    Driver driver;
    auto oldFclDllName = Os::frontEndDllName;
    Os::frontEndDllName = "_invalidFCL";
    auto igcNameGuard = NEO::pushIgcDllName("_invalidIGC");
    driver.initialize(&result);
    EXPECT_EQ(result, ZE_RESULT_ERROR_DEPENDENCY_UNAVAILABLE);

    Os::frontEndDllName = oldFclDllName;

    ASSERT_TRUE(globalDriverHandles->empty());
}

TEST(MultiRootDeviceDriverTest, whenInitializingDriverHandleWithMultipleDevicesThenOrderInRootDeviceIndicesMatchesOrderInDeviceVector) {
    Mock<DriverHandle> driverHandle;
    for (auto &device : driverHandle.devices) {
        delete device;
    }
    driverHandle.devices.clear();

    UltDeviceFactory deviceFactory{3, 0};
    NEO::DeviceVector inputDevices;
    inputDevices.push_back(std::unique_ptr<NEO::Device>(deviceFactory.rootDevices[2]));
    inputDevices.push_back(std::unique_ptr<NEO::Device>(deviceFactory.rootDevices[0]));
    inputDevices.push_back(std::unique_ptr<NEO::Device>(deviceFactory.rootDevices[1]));

    EXPECT_EQ(ZE_RESULT_SUCCESS, driverHandle.initialize(std::move(inputDevices)));

    EXPECT_EQ(3u, driverHandle.devices.size());
    EXPECT_EQ(3u, driverHandle.rootDeviceIndices.size());
    EXPECT_EQ(2u, driverHandle.rootDeviceIndices[0]);
    EXPECT_EQ(0u, driverHandle.rootDeviceIndices[1]);
    EXPECT_EQ(1u, driverHandle.rootDeviceIndices[2]);
}

TEST(MultiSubDeviceDriverTest, whenInitializingDriverHandleWithMultipleDevicesWithSameRootDeviceIndexThenIndicesInRootDeviceIndicesAreNotDuplicated) {
    Mock<DriverHandle> driverHandle;
    for (auto &device : driverHandle.devices) {
        delete device;
    }
    driverHandle.devices.clear();

    UltDeviceFactory deviceFactory{1, 3};
    NEO::DeviceVector inputDevices;
    inputDevices.push_back(std::unique_ptr<NEO::Device>(deviceFactory.subDevices[2]));
    inputDevices.push_back(std::unique_ptr<NEO::Device>(deviceFactory.subDevices[0]));
    inputDevices.push_back(std::unique_ptr<NEO::Device>(deviceFactory.subDevices[1]));

    EXPECT_EQ(ZE_RESULT_SUCCESS, driverHandle.initialize(std::move(inputDevices)));
    EXPECT_EQ(3u, driverHandle.devices.size());
    EXPECT_EQ(1u, driverHandle.rootDeviceIndices.size());
    EXPECT_EQ(0u, driverHandle.rootDeviceIndices[0]);
}

struct MaskArray {
    const std::string masks[4] = {"0", "1", "2", "3"}; // fixture has 4 subDevices
};

struct DriverHandleZeInitTest : public ::testing::Test {
    void SetUp() override {
        NEO::debugManager.flags.ZET_ENABLE_PROGRAM_DEBUGGING.set(1);
        globalDriverHandles = new std::vector<_ze_driver_handle_t *>;

        ze_result_t returnValue;
        NEO::HardwareInfo hwInfo = *NEO::defaultHwInfo.get();

        NEO::MockDevice *neoDevice = NEO::MockDevice::createWithNewExecutionEnvironment<NEO::MockDevice>(&hwInfo);
        NEO::DeviceVector devices;
        devices.push_back(std::unique_ptr<NEO::Device>(neoDevice));

        driverHandle = whiteboxCast(L0::DriverHandle::create(std::move(devices), &returnValue));
        globalDriverHandles->push_back(driverHandle);
    }
    void TearDown() override {
        delete driverHandle;
        delete globalDriverHandles;
    }
    DebugManagerStateRestore restorer;
    L0::DriverHandle *driverHandle;
    VariableBackup<decltype(globalDriverHandles)> globalDriverHandleBackup{&globalDriverHandles, nullptr};
};

TEST(DriverHandleNegativeTest, givenNotInitializedDriverWhenZeDriverGetIsCalledThenReturnZeroCount) {
    uint32_t count = 0u;
    auto result = zeDriverGet(&count, nullptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(0U, count);
}

TEST_F(DriverHandleZeInitTest, givenInitializedDriverWhenZeDriverGetIsCalledThenDriverHandleCountIsObtained) {
    uint32_t count = 0;
    auto result = zeDriverGet(&count, nullptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(1U, count);
}

TEST_F(DriverHandleZeInitTest,
       givenInitializedDriverWhenZeDriverGetIsCalledWithGreaterThanCountAvailableThenCorrectCountIsReturned) {
    uint32_t count = 0;
    ze_result_t result = zeDriverGet(&count, nullptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(1U, count);

    count++;
    ze_driver_handle_t driverHandle = {};
    result = zeDriverGet(&count, &driverHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(1U, count);
    EXPECT_NE(nullptr, driverHandle);
}

TEST_F(DriverHandleZeInitTest,
       givenInitializedDriverWhenZerGetDefaultContextIsCalledThenDefaultContextFromFirstDriverHandleIsReturned) {
    globalDriverHandles->push_back(nullptr);
    auto defaultContext = zerGetDefaultContext();

    EXPECT_EQ(defaultContext, driverHandle->getDefaultContext());
}

TEST_F(DriverHandleZeInitTest,
       whenTranslatingNullptrDeviceHandleToIdentifierThenErrorIsPropagated) {
    auto identifier = zerTranslateDeviceHandleToIdentifier(nullptr);

    EXPECT_EQ(std::numeric_limits<uint32_t>::max(), identifier);

    const char *expectedError = "Invalid device handle";
    const char *errorDescription = nullptr;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetLastErrorDescription(driverHandle->toHandle(), &errorDescription));

    EXPECT_EQ(0, strcmp(expectedError, errorDescription)) << errorDescription;

    errorDescription = nullptr;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zerGetLastErrorDescription(&errorDescription));
    EXPECT_EQ(0, strcmp(expectedError, errorDescription)) << errorDescription;
}

TEST_F(DriverHandleZeInitTest,
       whenTranslatingIncorrectIdentifierToDeviceHandleThenErrorIsPropagated) {

    uint32_t invalidIdentifier = std::numeric_limits<uint32_t>::max();
    EXPECT_EQ(nullptr, zerTranslateIdentifierToDeviceHandle(invalidIdentifier));

    const char *expectedError = "Invalid device identifier";

    const char *errorDescription = nullptr;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetLastErrorDescription(driverHandle->toHandle(), &errorDescription));
    EXPECT_EQ(0, strcmp(expectedError, errorDescription)) << errorDescription;

    errorDescription = nullptr;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zerGetLastErrorDescription(&errorDescription));
    EXPECT_EQ(0, strcmp(expectedError, errorDescription)) << errorDescription;
}

TEST_F(DriverHandleZeInitTest,
       givenInitializedDriverWhenZeDriverGetIsCalledWithGreaterThanZeroCountAndNullDriverHandleThenInvalidNullPointerIsReturned) {
    uint32_t count = 0;
    ze_result_t result = zeDriverGet(&count, nullptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(1U, count);

    result = zeDriverGet(&count, nullptr);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_NULL_POINTER, result);
}

TEST_F(DriverHandleZeInitTest, givenInitializedDriverWhenZeDriverGetIsCalledThenDriverHandleIsObtained) {
    ze_result_t result = ZE_RESULT_SUCCESS;
    uint32_t count = 0;
    result = zeDriverGet(&count, nullptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(1U, count);

    ze_driver_handle_t *phDriverHandles = new ze_driver_handle_t[count];

    result = zeDriverGet(&count, phDriverHandles);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(driverHandle->toHandle(), phDriverHandles[0]);
    delete[] phDriverHandles;
}

TEST_F(DriverHandleZeInitTest, givenInitializedDriverWhenZeDriverGetIsCalledThenGlobalDriverHandleIsObtained) {
    ze_result_t result = ZE_RESULT_SUCCESS;

    uint32_t count = 1;
    ze_driver_handle_t hDriverHandle = reinterpret_cast<ze_driver_handle_t>(&hDriverHandle);

    result = zeDriverGet(&count, &hDriverHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_NE(nullptr, hDriverHandle);
    auto expectedDriverHandle = (*globalDriverHandles)[0];
    EXPECT_EQ(hDriverHandle, expectedDriverHandle);
}

TEST_F(DriverHandleZeInitTest, givenInitializedDriverWhenGetDeviceIsCalledThenOneDeviceIsObtained) {
    ze_result_t result = ZE_RESULT_SUCCESS;
    uint32_t count = 1;

    ze_device_handle_t device;
    result = driverHandle->getDevice(&count, &device);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_NE(nullptr, &device);
}

TEST_F(DriverHandleZeInitTest, givenInitializedDriverWithTwoDevicesWhenGetDeviceIsCalledWithLessCountThenOnlySpecifiedNumberOfDevicesAreObtainedAndCountIsNotUpdated) {
    auto hwInfo = *NEO::defaultHwInfo;
    NEO::MockDevice *testNeoDevice = NEO::MockDevice::createWithNewExecutionEnvironment<NEO::MockDevice>(&hwInfo);
    ze_result_t result = ZE_RESULT_SUCCESS;
    auto newNeoDevice = L0::Device::create(driverHandle, std::move(testNeoDevice), false, &result);
    driverHandle->devices.push_back(newNeoDevice);
    driverHandle->numDevices++;
    driverHandle->setupDevicesToExpose();

    uint32_t count = 0U;
    result = driverHandle->getDevice(&count, nullptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(2U, count);

    count = 1U;
    std::vector<ze_device_handle_t> devices(2, nullptr);
    result = driverHandle->getDevice(&count, devices.data());
    EXPECT_EQ(1U, count);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_NE(nullptr, devices[0]);
    EXPECT_EQ(nullptr, devices[1]);
}

TEST_F(DriverHandleZeInitTest, givenInitializedDriverWhenGetDeviceIsCalledThenOneDeviceIsObtainedAndCountIsUpdated) {
    ze_result_t result = ZE_RESULT_SUCCESS;
    uint32_t count = 3;

    ze_device_handle_t device;
    result = driverHandle->getDevice(&count, &device);
    EXPECT_EQ(1U, count);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_NE(nullptr, &device);
}

TEST_F(DriverHandleZeInitTest, whenQueryingForApiVersionThenExpectedVersionIsReturned) {
    ze_api_version_t version = {};
    ze_result_t result = driverHandle->getApiVersion(&version);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(ZE_API_VERSION_1_18, version);
}

TEST_F(DriverHandleZeInitTest, whenQueryingForDevicesWithCountGreaterThanZeroAndNullDevicePointerThenNullHandleIsReturned) {
    uint32_t count = 1;
    ze_result_t result = driverHandle->getDevice(&count, nullptr);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_NULL_HANDLE, result);
}

TEST_F(DriverHandleZeInitTest, givenValidDriverHandleWhenGetSvmAllocManagerIsCalledThenSvmAllocsManagerIsObtained) {
    auto svmAllocsManager = driverHandle->getSvmAllocsManager();
    EXPECT_NE(nullptr, svmAllocsManager);
}

TEST_F(DriverHandleZeInitTest, givenValidDriverHandleWhenSetErrorDescriptionIsCalledThenGetErrorDecriptionGetsStringCorrectly) {
    const char *errorString = "we manually created error";
    std::string errorString2 = "here's the next string to pass with arguments: ";
    ze_result_t result = ZE_RESULT_SUCCESS;
    driverHandle->setErrorDescription(std::string(errorString));

    const char *pStr = nullptr;
    result = zeDriverGetLastErrorDescription(driverHandle->toHandle(), &pStr);
    EXPECT_EQ(0, strcmp(errorString, pStr));
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    std::string expectedString = errorString2;
    driverHandle->setErrorDescription(errorString2);
    result = zeDriverGetLastErrorDescription(driverHandle->toHandle(), &pStr);
    EXPECT_EQ(0, strcmp(expectedString.c_str(), pStr));
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
}

TEST_F(DriverHandleZeInitTest, givenValidDriverHandleWhenGetErrorDescriptionIsCalledThenEmptyStringIsReturned) {
    const char *errorString = "";
    ze_result_t result = ZE_RESULT_SUCCESS;

    const char *pStr = nullptr;
    result = zeDriverGetLastErrorDescription(driverHandle->toHandle(), &pStr);
    EXPECT_EQ(0, strcmp(errorString, pStr));
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    driverHandle->setErrorDescription(std::string(errorString));
    result = zeDriverGetLastErrorDescription(driverHandle->toHandle(), &pStr);
    EXPECT_EQ(0, strcmp(errorString, pStr));
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
}

TEST_F(DriverHandleZeInitTest, givenValidDriverHandleWhenClearErrorDescriptionIsCalledThenEmptyStringIsReturned) {
    const char *errorString = "error string";
    std::string emptyString = "";
    const char *pStr = nullptr;
    ze_result_t result = ZE_RESULT_SUCCESS;
    driverHandle->setErrorDescription(std::string(errorString));
    result = zeDriverGetLastErrorDescription(driverHandle->toHandle(), &pStr);
    EXPECT_EQ(0, strcmp(errorString, pStr));
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = driverHandle->clearErrorDescription();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    result = zeDriverGetLastErrorDescription(driverHandle->toHandle(), &pStr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(0, strcmp(emptyString.c_str(), pStr));
}

TEST(zeDriverHandleGetProperties, whenZeDriverGetPropertiesIsCalledThenGetPropertiesIsCalled) {
    ze_result_t result = ZE_RESULT_SUCCESS;
    Mock<DriverHandle> driverHandle;
    ze_driver_properties_t properties{ZE_STRUCTURE_TYPE_DRIVER_PROPERTIES};
    ze_result_t expectedResult = ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS;

    driverHandle.getPropertiesResult = expectedResult;
    result = zeDriverGetProperties(driverHandle.toHandle(), &properties);
    EXPECT_EQ(expectedResult, result);
    EXPECT_EQ(1u, driverHandle.getPropertiesCalled);
}

using GetDriverPropertiesTest = Test<DeviceFixture>;

TEST_F(GetDriverPropertiesTest, whenGettingDdiHandlesExtensionPropertiesThenSupportCanBeDisabledViaDebugKey) {
    DebugManagerStateRestore restorer;

    ze_driver_properties_t driverProperties = {ZE_STRUCTURE_TYPE_DRIVER_PROPERTIES};
    ze_driver_ddi_handles_ext_properties_t ddiHandlesExtProperties = {ZE_STRUCTURE_TYPE_DRIVER_DDI_HANDLES_EXT_PROPERTIES};
    driverProperties.pNext = &ddiHandlesExtProperties;

    ze_result_t result = driverHandle->getProperties(&driverProperties);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(ze_driver_ddi_handle_ext_flag_t::ZE_DRIVER_DDI_HANDLE_EXT_FLAG_DDI_HANDLE_EXT_SUPPORTED, ddiHandlesExtProperties.flags);

    ddiHandlesExtProperties = {ZE_STRUCTURE_TYPE_DRIVER_DDI_HANDLES_EXT_PROPERTIES};
    NEO::debugManager.flags.EnableDdiHandlesExtension.set(0);
    result = driverHandle->getProperties(&driverProperties);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(0u, ddiHandlesExtProperties.flags);

    ddiHandlesExtProperties = {ZE_STRUCTURE_TYPE_DRIVER_DDI_HANDLES_EXT_PROPERTIES};
    NEO::debugManager.flags.EnableDdiHandlesExtension.set(1);
    result = driverHandle->getProperties(&driverProperties);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(ze_driver_ddi_handle_ext_flag_t::ZE_DRIVER_DDI_HANDLE_EXT_FLAG_DDI_HANDLE_EXT_SUPPORTED, ddiHandlesExtProperties.flags);
}

TEST_F(GetDriverPropertiesTest, givenBaseStructStypeNotSetWhenGettingDdiHandlesExtensionPropertiesThenSupportIsNotExposedEvenIfDebugKeyIsSet) {
    DebugManagerStateRestore restorer;

    ze_driver_properties_t driverProperties{};
    ze_driver_ddi_handles_ext_properties_t ddiHandlesExtProperties = {ZE_STRUCTURE_TYPE_DRIVER_DDI_HANDLES_EXT_PROPERTIES};
    driverProperties.pNext = &ddiHandlesExtProperties;

    ze_result_t result = driverHandle->getProperties(&driverProperties);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(0u, ddiHandlesExtProperties.flags);

    ddiHandlesExtProperties = {ZE_STRUCTURE_TYPE_DRIVER_DDI_HANDLES_EXT_PROPERTIES};
    NEO::debugManager.flags.EnableDdiHandlesExtension.set(0);
    result = driverHandle->getProperties(&driverProperties);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(0u, ddiHandlesExtProperties.flags);

    ddiHandlesExtProperties = {ZE_STRUCTURE_TYPE_DRIVER_DDI_HANDLES_EXT_PROPERTIES};
    NEO::debugManager.flags.EnableDdiHandlesExtension.set(1);
    result = driverHandle->getProperties(&driverProperties);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(0u, ddiHandlesExtProperties.flags);
}

TEST(zeDriverHandleGetApiVersion, whenZeDriverGetApiIsCalledThenGetApiVersionIsCalled) {
    ze_result_t result = ZE_RESULT_SUCCESS;
    Mock<DriverHandle> driverHandle;
    ze_api_version_t version;
    ze_result_t expectedResult = ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS;

    driverHandle.getApiVersionResult = expectedResult;
    result = zeDriverGetApiVersion(driverHandle.toHandle(), &version);
    EXPECT_EQ(expectedResult, result);
    EXPECT_EQ(1u, driverHandle.getApiVersionCalled);
}

TEST(zeDriverGetIpcProperties, whenZeDriverGetIpcPropertiesIsCalledThenGetIPCPropertiesIsCalled) {
    ze_result_t result = ZE_RESULT_SUCCESS;
    Mock<DriverHandle> driverHandle;
    ze_driver_ipc_properties_t ipcProperties;
    ze_result_t expectedResult = ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS;

    driverHandle.getIPCPropertiesResult = expectedResult;
    result = zeDriverGetIpcProperties(driverHandle.toHandle(), &ipcProperties);
    EXPECT_EQ(expectedResult, result);
    EXPECT_EQ(1u, driverHandle.getIPCPropertiesCalled);
}

TEST(zeDriverGetIpcProperties, whenZeDriverGetIpcPropertiesSucceedsThenExpectedFlagsAreReturned) {
    ze_result_t result = ZE_RESULT_SUCCESS;
    Mock<DriverHandle> driverHandle;
    driverHandle.callRealGetIPCProperties = true;
    ze_driver_ipc_properties_t ipcProperties = {};

    result = zeDriverGetIpcProperties(driverHandle.toHandle(), &ipcProperties);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(1u, driverHandle.getIPCPropertiesCalled);
    EXPECT_EQ(static_cast<uint32_t>(ZE_IPC_PROPERTY_FLAG_MEMORY | ZE_IPC_PROPERTY_FLAG_EVENT_POOL), ipcProperties.flags);
}

TEST(zeDriverGetIpcProperties, givenEnableIpcHandleSharingDisabledWhenGetIpcPropertiesIsCalledThenExpectedFlagsAreReturned) {
    ze_result_t result = ZE_RESULT_SUCCESS;
    Mock<DriverHandle> driverHandle;
    driverHandle.callRealGetIPCProperties = true;
    driverHandle.enableIpcHandleSharingByDefault = false;
    ze_driver_ipc_properties_t ipcProperties = {};

    result = zeDriverGetIpcProperties(driverHandle.toHandle(), &ipcProperties);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(1u, driverHandle.getIPCPropertiesCalled);
    EXPECT_EQ(static_cast<uint32_t>(ZE_IPC_PROPERTY_FLAG_MEMORY | ZE_IPC_PROPERTY_FLAG_EVENT_POOL), ipcProperties.flags);
}

TEST(zeDriverGetIpcProperties, givenEnableIpcHandleSharingEnabledWhenGetIpcPropertiesIsCalledThenExpectedFlagsAreReturned) {
    ze_result_t result = ZE_RESULT_SUCCESS;
    Mock<DriverHandle> driverHandle;
    driverHandle.callRealGetIPCProperties = true;
    driverHandle.enableIpcHandleSharingByDefault = true;
    ze_driver_ipc_properties_t ipcProperties = {};

    result = zeDriverGetIpcProperties(driverHandle.toHandle(), &ipcProperties);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(1u, driverHandle.getIPCPropertiesCalled);
    EXPECT_EQ(static_cast<uint32_t>(ZE_IPC_PROPERTY_FLAG_MEMORY | ZE_IPC_PROPERTY_FLAG_EVENT_POOL), ipcProperties.flags);
}

using DriverHandleGetIPCPropertiesTest = Test<DeviceFixture>;
TEST_F(DriverHandleGetIPCPropertiesTest, givenDeviceFixtureInitializedWhenGetIPCPropertiesCalledThenExpectedFlagsReturned) {
    ze_driver_ipc_properties_t ipcProperties = {};
    ze_result_t result = driverHandle->getIPCProperties(&ipcProperties);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(static_cast<uint32_t>(ZE_IPC_PROPERTY_FLAG_MEMORY | ZE_IPC_PROPERTY_FLAG_EVENT_POOL),
              ipcProperties.flags);
}

TEST_F(DriverHandleGetIPCPropertiesTest, givenEnableIpcHandleSharingExplicitlyDisabledWhenGetIPCPropertiesCalledThenFlagsAreSet) {
    driverHandle->enableIpcHandleSharingByDefault = false;

    ze_driver_ipc_properties_t ipcProperties = {};
    ze_result_t result = driverHandle->getIPCProperties(&ipcProperties);

    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(static_cast<uint32_t>(ZE_IPC_PROPERTY_FLAG_MEMORY | ZE_IPC_PROPERTY_FLAG_EVENT_POOL),
              ipcProperties.flags);
}

TEST_F(DriverHandleGetIPCPropertiesTest, givenEnableIpcHandleSharingExplicitlyEnabledWhenGetIPCPropertiesCalledThenFlagsAreSet) {
    driverHandle->enableIpcHandleSharingByDefault = true;

    ze_driver_ipc_properties_t ipcProperties = {};
    ze_result_t result = driverHandle->getIPCProperties(&ipcProperties);

    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(static_cast<uint32_t>(ZE_IPC_PROPERTY_FLAG_MEMORY | ZE_IPC_PROPERTY_FLAG_EVENT_POOL),
              ipcProperties.flags);
}

struct MockFabricAccessDriverHandle : public L0::ult::DriverHandle {
    bool fabricSupported = false;
    bool isFabricAccessSupported() override { return fabricSupported; }
    ze_result_t getExtensionFunctionAddress(const char *pFuncName, void **pfunc) override {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }
};

TEST(DriverHandleFabricAccessIPCPropertiesTest, givenNoFabricSupportWhenGetIPCPropertiesCalledThenFabricAccessibleFlagNotSet) {
    MockFabricAccessDriverHandle driverHandle;
    driverHandle.enableIpcHandleSharingByDefault = true;

    ze_driver_ipc_properties_t ipcProperties = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, driverHandle.getIPCProperties(&ipcProperties));
    EXPECT_EQ(0u, ipcProperties.flags & ZE_IPC_PROPERTY_FLAG_FABRIC_ACCESSIBLE);
    EXPECT_EQ(static_cast<uint32_t>(ZE_IPC_PROPERTY_FLAG_MEMORY | ZE_IPC_PROPERTY_FLAG_EVENT_POOL),
              ipcProperties.flags);
}

TEST(DriverHandleFabricAccessIPCPropertiesTest, givenFabricSupportWhenGetIPCPropertiesCalledThenFabricAccessibleFlagSet) {
    MockFabricAccessDriverHandle driverHandle;
    driverHandle.enableIpcHandleSharingByDefault = true;
    driverHandle.fabricSupported = true;

    ze_driver_ipc_properties_t ipcProperties = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, driverHandle.getIPCProperties(&ipcProperties));
    EXPECT_NE(0u, ipcProperties.flags & ZE_IPC_PROPERTY_FLAG_FABRIC_ACCESSIBLE);
}

TEST_F(DriverHandleGetIPCPropertiesTest, givenMultipleContextsCreatedWhenGetIPCPropertiesCalledThenFlagsRemainConsistent) {
    ze_context_handle_t hContext1;
    ze_context_desc_t desc = {ZE_STRUCTURE_TYPE_CONTEXT_DESC, nullptr, 0};
    ze_result_t result = driverHandle->createContext(&desc, 0u, nullptr, &hContext1);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    ze_driver_ipc_properties_t ipcProperties1 = {};
    result = driverHandle->getIPCProperties(&ipcProperties1);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    ze_context_handle_t hContext2;
    result = driverHandle->createContext(&desc, 0u, nullptr, &hContext2);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    ze_driver_ipc_properties_t ipcProperties2 = {};
    result = driverHandle->getIPCProperties(&ipcProperties2);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    EXPECT_EQ(ipcProperties1.flags, ipcProperties2.flags);
    EXPECT_EQ(static_cast<uint32_t>(ZE_IPC_PROPERTY_FLAG_MEMORY | ZE_IPC_PROPERTY_FLAG_EVENT_POOL),
              ipcProperties2.flags);

    Context::fromHandle(hContext1)->destroy();
    Context::fromHandle(hContext2)->destroy();
}

struct HostImportApiFixture : public HostPointerManagerFixure {
    void setUp() {
        HostPointerManagerFixure::setUp();

        driverHandle = hostDriverHandle->toHandle();
    }

    void tearDown() {
        HostPointerManagerFixure::tearDown();
    }

    ze_driver_handle_t driverHandle;
};

using DriverExperimentalApiTest = Test<HostImportApiFixture>;

TEST_F(DriverExperimentalApiTest, whenRetrievingApiFunctionThenExpectProperPointer) {
    // experimental MCL API function types
    using pfnCommandListGetVariable = decltype(&zexCommandListGetVariable);
    using pfnKernelSetArgumentVariable = decltype(&zexKernelSetArgumentVariable);
    using pfnVariableSetValue = decltype(&zexVariableSetValue);
    using pfnCommandListGetLabel = decltype(&zexCommandListGetLabel);
    using pfnCommandListSetLabel = decltype(&zexCommandListSetLabel);
    using pfnCommandListAppendJump = decltype(&zexCommandListAppendJump);
    using pfnCommandListAppendLoadRegVariable = decltype(&zexCommandListAppendLoadRegVariable);
    using pfnCommandListAppendStoreRegVariable = decltype(&zexCommandListAppendStoreRegVariable);
    using pfnCommandListTempMemSetEleCount = decltype(&zexCommandListTempMemSetEleCount);
    using pfnCommandListTempMemGetSize = decltype(&zexCommandListTempMemGetSize);
    using pfnCommandListTempMemSet = decltype(&zexCommandListTempMemSet);
    using pfnCommandListGetNativeBinary = decltype(&zexCommandListGetNativeBinary);
    using pfnCommandListLoadNativeBinary = decltype(&zexCommandListLoadNativeBinary);
    using pfnCommandListAppendVariableLaunchKernel = decltype(&zexCommandListAppendVariableLaunchKernel);
    using pfnKernelSetVariableGroupSize = decltype(&zexKernelSetVariableGroupSize);
    using pfnVariableGetInfo = decltype(&zexVariableGetInfo);
    using pfnCommandListGetVariablesList = decltype(&zexCommandListGetVariablesList);
    using pfnCommandListAppendMILoadRegReg = decltype(&zexCommandListAppendMILoadRegReg);
    using pfnCommandListAppendMILoadRegMem = decltype(&zexCommandListAppendMILoadRegMem);
    using pfnCommandListAppendMILoadRegImm = decltype(&zexCommandListAppendMILoadRegImm);
    using pfnCommandListAppendMIStoreRegMem = decltype(&zexCommandListAppendMIStoreRegMem);
    using pfnCommandListAppendMIMath = decltype(&zexCommandListAppendMIMath);
    using pfnCommandListVerifyMemory = decltype(&zexCommandListVerifyMemory);

    // graph API function types
    using pfnGraphCreateExp = decltype(&zeGraphCreateExp);
    using pfnCommandListBeginGraphCaptureExp = decltype(&zeCommandListBeginGraphCaptureExp);
    using pfnCommandListBeginCaptureIntoGraphExp = decltype(&zeCommandListBeginCaptureIntoGraphExp);
    using pfnCommandListEndGraphCaptureExp = decltype(&zeCommandListEndGraphCaptureExp);
    using pfnCommandListInstantiateGraphExp = decltype(&zeCommandListInstantiateGraphExp);
    using pfnCommandListAppendGraphExp = decltype(&zeCommandListAppendGraphExp);
    using pfnGraphDestroyExp = decltype(&zeGraphDestroyExp);
    using pfnExecutableGraphDestroyExp = decltype(&zeExecutableGraphDestroyExp);
    using pfnCommandListIsGraphCaptureEnabledExp = decltype(&zeCommandListIsGraphCaptureEnabledExp);
    using pfnGraphIsEmptyExp = decltype(&zeGraphIsEmptyExp);
    using pfnGraphDumpContentsExp = decltype(&zeGraphDumpContentsExp);
    using pfnGraphVisitExt = decltype(&zeGraphVisitExt);
    using pfnCommandListGetGraphExp = decltype(&zeCommandListGetGraphExp);
    using pfnGraphSetDestructionCallbackExp = decltype(&zeGraphSetDestructionCallbackExp);
    using pfnGraphGetNodesExp = decltype(&zeGraphGetNodesExp);
    using pfnGraphNodeGetPropertiesExp = decltype(&zeGraphNodeGetPropertiesExp);
    using pfnGraphNodesUpdateExp = decltype(&zeGraphNodesUpdateExp);
    using pfnExecutableGraphNodesUpdateExp = decltype(&zeExecutableGraphNodesUpdateExp);
    using pfnExecutableGraphUpdateExp = decltype(&zeExecutableGraphUpdateExp);
    using pfnGraphPauseCaptureExt = decltype(&zeGraphPauseCaptureExt);
    using pfnGraphResumeCaptureExt = decltype(&zeGraphResumeCaptureExt);
    using pfnGraphGetIdExt = decltype(&zeGraphGetIdExt);

    // memory function types
    using pfnMemGetIpcHandles = decltype(&zexMemGetIpcHandles);
    using pfnMemOpenIpcHandles = decltype(&zexMemOpenIpcHandles);
    using pfnIntelMemMapDeviceMemToHost = decltype(&zeIntelMemMapDeviceMemToHost);
    using pfnIntelMemGetHandleForAddressRange = decltype(&zeIntelMemGetHandleForAddressRange);

    // command list function types
    using pfnCommandListSetCleanupCallback = decltype(&zexCommandListSetCleanupCallback);
    using pfnCommandListVisitExt = decltype(&zeCommandListVisitExt);

    // event function types
    using pfnEventGetCounterBasedFlags = decltype(&zeEventGetCounterBasedFlags);

    // driver function addresses
    decltype(&zexDriverImportExternalPointer) expectedImport = L0::zexDriverImportExternalPointer;
    decltype(&zexDriverReleaseImportedPointer) expectedRelease = L0::zexDriverReleaseImportedPointer;
    decltype(&zexDriverGetHostPointerBaseAddress) expectedGet = L0::zexDriverGetHostPointerBaseAddress;
    decltype(&zeIntelGetDriverVersionString) expectedIntelGetDriverVersionString = L0::zeIntelGetDriverVersionString;

    // module and kernel function addresses
    decltype(&::zexKernelGetBaseAddress) expectedKernelGetBaseAddress = L0::zexKernelGetBaseAddress;
    decltype(&::zexKernelGetArgumentSize) expectedKernelGetArgumentSize = L0::zexKernelGetArgumentSize;
    decltype(&::zexKernelGetArgumentType) expectedKernelGetArgumentType = L0::zexKernelGetArgumentType;
    decltype(&::zeIntelKernelGetBinaryExp) expectedIntelKernelGetBinaryExp = L0::zeIntelKernelGetBinaryExp;

    // context function addresses
    decltype(&zexMemFreeRegisterCallbackExt) expectedIntelMemFreeRegisterCallbackExt = L0::zexMemFreeRegisterCallbackExt;

    // events function addresses
    decltype(&zexEventGetDeviceAddress) expectedEventGetDeviceAddress = L0::zexEventGetDeviceAddress;
    decltype(&zexCounterBasedEventCreate) expectedCounterBasedEventCreate = L0::zexCounterBasedEventCreate;
    decltype(&zexCounterBasedEventCreate2) expectedCounterBasedEventCreate2 = L0::zexCounterBasedEventCreate2;
    decltype(&zexCounterBasedEventGetIpcHandle) expectedCounterBasedEventGetIpcHandle = L0::zexCounterBasedEventGetIpcHandle;
    decltype(&zexCounterBasedEventOpenIpcHandle) expectedCounterBasedEventOpenIpcHandle = L0::zexCounterBasedEventOpenIpcHandle;
    decltype(&zexCounterBasedEventCloseIpcHandle) expectedCounterBasedEventCloseIpcHandle = L0::zexCounterBasedEventCloseIpcHandle;
    decltype(&zexDeviceGetAggregatedCopyOffloadIncrementValue) expectedZexDeviceGetAggregatedCopyOffloadIncrementValueHandle = L0::zexDeviceGetAggregatedCopyOffloadIncrementValue;
    pfnEventGetCounterBasedFlags expectedEventGetCounterBasedFlags = L0::zeEventGetCounterBasedFlags;

    // memory function addresses
    pfnMemGetIpcHandles expectedMemGetIpcHandles = L0::zexMemGetIpcHandles;
    pfnMemOpenIpcHandles expectedMemOpenIpcHandles = L0::zexMemOpenIpcHandles;
    pfnIntelMemMapDeviceMemToHost expectedIntelMemMapDeviceMemToHost = L0::zeIntelMemMapDeviceMemToHost;
    pfnIntelMemGetHandleForAddressRange expectedIntelMemGetHandleForAddressRange = L0::zeIntelMemGetHandleForAddressRange;

    // command list function addresses
    decltype(&::zexCommandListAppendWaitOnMemory) expectedCommandListAppendWaitOnMemory = L0::zexCommandListAppendWaitOnMemory;
    decltype(&::zexCommandListAppendWriteToMemory) expectedCommandListAppendWriteToMemory = L0::zexCommandListAppendWriteToMemory;
    decltype(&zeCommandListAppendHostFunction) expectedCommandListAppendHostFunction = L0::zeCommandListAppendHostFunction;
    pfnCommandListSetCleanupCallback expectedCommandListSetCleanupCallback = L0::zexCommandListSetCleanupCallback;
    pfnCommandListVerifyMemory expectedCommandListVerifyMemory = L0::zexCommandListVerifyMemory;
    pfnCommandListVisitExt expectedCommandListVisitExt = L0::globalDriverDispatch.coreCommandList.pfnVisitExt;

    // mutable command list driver experimental extension function addresses
    pfnCommandListGetVariable expectedCommandListGetVariable = zexCommandListGetVariable;
    pfnKernelSetArgumentVariable expectedKernelSetArgumentVariable = zexKernelSetArgumentVariable;
    pfnVariableSetValue expectedVariableSetValue = zexVariableSetValue;
    pfnCommandListGetLabel expectedCommandListGetLabel = zexCommandListGetLabel;
    pfnCommandListSetLabel expectedCommandListSetLabel = zexCommandListSetLabel;
    pfnCommandListAppendJump expectedCommandListAppendJump = zexCommandListAppendJump;
    pfnCommandListAppendLoadRegVariable expectedCommandListAppendLoadRegVariable = zexCommandListAppendLoadRegVariable;
    pfnCommandListAppendStoreRegVariable expectedCommandListAppendStoreRegVariable = zexCommandListAppendStoreRegVariable;
    pfnCommandListTempMemSetEleCount expectedCommandListTempMemSetEleCount = zexCommandListTempMemSetEleCount;
    pfnCommandListTempMemGetSize expectedCommandListTempMemGetSize = zexCommandListTempMemGetSize;
    pfnCommandListTempMemSet expectedCommandListTempMemSet = zexCommandListTempMemSet;
    pfnCommandListGetNativeBinary expectedCommandListGetNativeBinary = zexCommandListGetNativeBinary;
    pfnCommandListLoadNativeBinary expectedCommandListLoadNativeBinary = zexCommandListLoadNativeBinary;
    pfnCommandListAppendVariableLaunchKernel expectedCommandListAppendVariableLaunchKernel = zexCommandListAppendVariableLaunchKernel;
    pfnKernelSetVariableGroupSize expectedKernelSetVariableGroupSize = zexKernelSetVariableGroupSize;
    pfnVariableGetInfo expectedVariableGetInfo = zexVariableGetInfo;
    pfnCommandListGetVariablesList expectedCommandListGetVariablesList = zexCommandListGetVariablesList;
    pfnCommandListAppendMILoadRegReg expectedCommandListAppendMILoadRegReg = zexCommandListAppendMILoadRegReg;
    pfnCommandListAppendMILoadRegMem expectedCommandListAppendMILoadRegMem = zexCommandListAppendMILoadRegMem;
    pfnCommandListAppendMILoadRegImm expectedCommandListAppendMILoadRegImm = zexCommandListAppendMILoadRegImm;
    pfnCommandListAppendMIStoreRegMem expectedCommandListAppendMIStoreRegMem = zexCommandListAppendMIStoreRegMem;
    pfnCommandListAppendMIMath expectedCommandListAppendMIMath = zexCommandListAppendMIMath;

    // graph function addresses
    pfnGraphCreateExp expectedGraphCreateExp = L0::zeGraphCreateExp;
    pfnCommandListBeginGraphCaptureExp expectedCommandListBeginGraphCaptureExp = L0::zeCommandListBeginGraphCaptureExp;
    pfnCommandListBeginCaptureIntoGraphExp expectedCommandListBeginCaptureIntoGraphExp = L0::zeCommandListBeginCaptureIntoGraphExp;
    pfnCommandListEndGraphCaptureExp expectedCommandListEndGraphCaptureExp = L0::zeCommandListEndGraphCaptureExp;
    pfnCommandListInstantiateGraphExp expectedCommandListInstantiateGraphExp = L0::zeCommandListInstantiateGraphExp;
    pfnCommandListAppendGraphExp expectedCommandListAppendGraphExp = L0::zeCommandListAppendGraphExp;
    pfnGraphDestroyExp expectedGraphDestroyExp = L0::zeGraphDestroyExp;
    pfnExecutableGraphDestroyExp expectedExecutableGraphDestroyExp = L0::zeExecutableGraphDestroyExp;
    pfnCommandListIsGraphCaptureEnabledExp expectedCommandListIsGraphCaptureEnabledExp = L0::zeCommandListIsGraphCaptureEnabledExp;
    pfnGraphIsEmptyExp expectedGraphIsEmptyExp = L0::zeGraphIsEmptyExp;
    pfnGraphDumpContentsExp expectedGraphDumpContentsExp = L0::zeGraphDumpContentsExp;
    pfnGraphVisitExt expectedGraphVisitExt = L0::globalDriverDispatch.coreGraph.pfnVisitExt;
    pfnCommandListGetGraphExp expectedCommandListGetGraphExp = L0::zeCommandListGetGraphExp;
    pfnGraphSetDestructionCallbackExp expectedGraphSetDestructionCallbackExp = L0::zeGraphSetDestructionCallbackExp;
    pfnGraphGetNodesExp expectedGraphGetNodesExp = L0::zeGraphGetNodesExp;
    pfnGraphNodeGetPropertiesExp expectedGraphNodeGetPropertiesExp = L0::zeGraphNodeGetPropertiesExp;
    pfnGraphNodesUpdateExp expectedGraphNodesUpdateExp = L0::zeGraphNodesUpdateExp;
    pfnExecutableGraphNodesUpdateExp expectedExecutableGraphNodesUpdateExp = L0::zeExecutableGraphNodesUpdateExp;
    pfnExecutableGraphUpdateExp expectedExecutableGraphUpdateExp = L0::zeExecutableGraphUpdateExp;
    pfnGraphPauseCaptureExt expectedGraphPauseCaptureExt = L0::zeGraphPauseCaptureExt;
    pfnGraphResumeCaptureExt expectedGraphResumeCaptureExt = L0::zeGraphResumeCaptureExt;
    pfnGraphGetIdExt expectedGraphGetIdExt = L0::zeGraphGetIdExt;

    // Add EXPECT_EQ tests to verify function pointers
    void *funPtr = nullptr;

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zexCommandListAppendWaitOnMemory", &funPtr));
    EXPECT_EQ(expectedCommandListAppendWaitOnMemory, reinterpret_cast<decltype(&zexCommandListAppendWaitOnMemory)>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zexCommandListAppendWriteToMemory", &funPtr));
    EXPECT_EQ(expectedCommandListAppendWriteToMemory, reinterpret_cast<decltype(&zexCommandListAppendWriteToMemory)>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zexDriverImportExternalPointer", &funPtr));
    EXPECT_EQ(expectedImport, reinterpret_cast<decltype(&zexDriverImportExternalPointer)>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zexDriverReleaseImportedPointer", &funPtr));
    EXPECT_EQ(expectedRelease, reinterpret_cast<decltype(&zexDriverReleaseImportedPointer)>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zexDriverGetHostPointerBaseAddress", &funPtr));
    EXPECT_EQ(expectedGet, reinterpret_cast<decltype(&zexDriverGetHostPointerBaseAddress)>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zexKernelGetBaseAddress", &funPtr));
    EXPECT_EQ(expectedKernelGetBaseAddress, reinterpret_cast<decltype(&zexKernelGetBaseAddress)>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zexKernelGetArgumentSize", &funPtr));
    EXPECT_EQ(expectedKernelGetArgumentSize, reinterpret_cast<decltype(&zexKernelGetArgumentSize)>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zexKernelGetArgumentType", &funPtr));
    EXPECT_EQ(expectedKernelGetArgumentType, reinterpret_cast<decltype(&zexKernelGetArgumentType)>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zeIntelKernelGetBinaryExp", &funPtr));
    EXPECT_EQ(expectedIntelKernelGetBinaryExp, reinterpret_cast<decltype(&zeIntelKernelGetBinaryExp)>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zeIntelGetDriverVersionString", &funPtr));
    EXPECT_EQ(expectedIntelGetDriverVersionString, reinterpret_cast<decltype(&zeIntelGetDriverVersionString)>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zexMemFreeRegisterCallbackExt", &funPtr));
    EXPECT_EQ(expectedIntelMemFreeRegisterCallbackExt, reinterpret_cast<decltype(&zexMemFreeRegisterCallbackExt)>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zexEventGetDeviceAddress", &funPtr));
    EXPECT_EQ(expectedEventGetDeviceAddress, reinterpret_cast<decltype(&zexEventGetDeviceAddress)>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zexCounterBasedEventCreate", &funPtr));
    EXPECT_EQ(expectedCounterBasedEventCreate, reinterpret_cast<decltype(&zexCounterBasedEventCreate)>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zexCounterBasedEventCreate2", &funPtr));
    EXPECT_EQ(expectedCounterBasedEventCreate2, reinterpret_cast<decltype(&zexCounterBasedEventCreate2)>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zexCounterBasedEventGetIpcHandle", &funPtr));
    EXPECT_EQ(expectedCounterBasedEventGetIpcHandle, reinterpret_cast<decltype(&zexCounterBasedEventGetIpcHandle)>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zexCounterBasedEventOpenIpcHandle", &funPtr));
    EXPECT_EQ(expectedCounterBasedEventOpenIpcHandle, reinterpret_cast<decltype(&zexCounterBasedEventOpenIpcHandle)>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zexCounterBasedEventCloseIpcHandle", &funPtr));
    EXPECT_EQ(expectedCounterBasedEventCloseIpcHandle, reinterpret_cast<decltype(&zexCounterBasedEventCloseIpcHandle)>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zexDeviceGetAggregatedCopyOffloadIncrementValue", &funPtr));
    EXPECT_EQ(expectedZexDeviceGetAggregatedCopyOffloadIncrementValueHandle, reinterpret_cast<decltype(&zexDeviceGetAggregatedCopyOffloadIncrementValue)>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zeCommandListAppendHostFunction", &funPtr));
    EXPECT_EQ(expectedCommandListAppendHostFunction, reinterpret_cast<decltype(&zeCommandListAppendHostFunction)>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zexCommandListSetCleanupCallback", &funPtr));
    EXPECT_EQ(expectedCommandListSetCleanupCallback, reinterpret_cast<pfnCommandListSetCleanupCallback>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zexCommandListGetVariable", &funPtr));
    EXPECT_EQ(expectedCommandListGetVariable, reinterpret_cast<pfnCommandListGetVariable>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zexKernelSetArgumentVariable", &funPtr));
    EXPECT_EQ(expectedKernelSetArgumentVariable, reinterpret_cast<pfnKernelSetArgumentVariable>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zexVariableSetValue", &funPtr));
    EXPECT_EQ(expectedVariableSetValue, reinterpret_cast<pfnVariableSetValue>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zexCommandListGetLabel", &funPtr));
    EXPECT_EQ(expectedCommandListGetLabel, reinterpret_cast<pfnCommandListGetLabel>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zexCommandListSetLabel", &funPtr));
    EXPECT_EQ(expectedCommandListSetLabel, reinterpret_cast<pfnCommandListSetLabel>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zexCommandListAppendJump", &funPtr));
    EXPECT_EQ(expectedCommandListAppendJump, reinterpret_cast<pfnCommandListAppendJump>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zexCommandListAppendLoadRegVariable", &funPtr));
    EXPECT_EQ(expectedCommandListAppendLoadRegVariable, reinterpret_cast<pfnCommandListAppendLoadRegVariable>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zexCommandListAppendStoreRegVariable", &funPtr));
    EXPECT_EQ(expectedCommandListAppendStoreRegVariable, reinterpret_cast<pfnCommandListAppendStoreRegVariable>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zexCommandListTempMemSetEleCount", &funPtr));
    EXPECT_EQ(expectedCommandListTempMemSetEleCount, reinterpret_cast<pfnCommandListTempMemSetEleCount>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zexCommandListTempMemGetSize", &funPtr));
    EXPECT_EQ(expectedCommandListTempMemGetSize, reinterpret_cast<pfnCommandListTempMemGetSize>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zexCommandListTempMemSet", &funPtr));
    EXPECT_EQ(expectedCommandListTempMemSet, reinterpret_cast<pfnCommandListTempMemSet>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zexCommandListGetNativeBinary", &funPtr));
    EXPECT_EQ(expectedCommandListGetNativeBinary, reinterpret_cast<pfnCommandListGetNativeBinary>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zexCommandListLoadNativeBinary", &funPtr));
    EXPECT_EQ(expectedCommandListLoadNativeBinary, reinterpret_cast<pfnCommandListLoadNativeBinary>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zexCommandListAppendVariableLaunchKernel", &funPtr));
    EXPECT_EQ(expectedCommandListAppendVariableLaunchKernel, reinterpret_cast<pfnCommandListAppendVariableLaunchKernel>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zexKernelSetVariableGroupSize", &funPtr));
    EXPECT_EQ(expectedKernelSetVariableGroupSize, reinterpret_cast<pfnKernelSetVariableGroupSize>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zexVariableGetInfo", &funPtr));
    EXPECT_EQ(expectedVariableGetInfo, reinterpret_cast<pfnVariableGetInfo>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zexCommandListGetVariablesList", &funPtr));
    EXPECT_EQ(expectedCommandListGetVariablesList, reinterpret_cast<pfnCommandListGetVariablesList>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zexCommandListAppendMILoadRegReg", &funPtr));
    EXPECT_EQ(expectedCommandListAppendMILoadRegReg, reinterpret_cast<pfnCommandListAppendMILoadRegReg>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zexCommandListAppendMILoadRegMem", &funPtr));
    EXPECT_EQ(expectedCommandListAppendMILoadRegMem, reinterpret_cast<pfnCommandListAppendMILoadRegMem>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zexCommandListAppendMILoadRegImm", &funPtr));
    EXPECT_EQ(expectedCommandListAppendMILoadRegImm, reinterpret_cast<pfnCommandListAppendMILoadRegImm>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zexCommandListAppendMIStoreRegMem", &funPtr));
    EXPECT_EQ(expectedCommandListAppendMIStoreRegMem, reinterpret_cast<pfnCommandListAppendMIStoreRegMem>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zexCommandListAppendMIMath", &funPtr));
    EXPECT_EQ(expectedCommandListAppendMIMath, reinterpret_cast<pfnCommandListAppendMIMath>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zexCommandListVerifyMemory", &funPtr));
    EXPECT_EQ(expectedCommandListVerifyMemory, reinterpret_cast<pfnCommandListVerifyMemory>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zeCommandListVisitExt", &funPtr));
    EXPECT_EQ(expectedCommandListVisitExt, reinterpret_cast<pfnCommandListVisitExt>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zeGraphCreateExp", &funPtr));
    EXPECT_EQ(expectedGraphCreateExp, reinterpret_cast<pfnGraphCreateExp>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zeCommandListBeginGraphCaptureExp", &funPtr));
    EXPECT_EQ(expectedCommandListBeginGraphCaptureExp, reinterpret_cast<pfnCommandListBeginGraphCaptureExp>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zeCommandListBeginCaptureIntoGraphExp", &funPtr));
    EXPECT_EQ(expectedCommandListBeginCaptureIntoGraphExp, reinterpret_cast<pfnCommandListBeginCaptureIntoGraphExp>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zeCommandListEndGraphCaptureExp", &funPtr));
    EXPECT_EQ(expectedCommandListEndGraphCaptureExp, reinterpret_cast<pfnCommandListEndGraphCaptureExp>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zeCommandListInstantiateGraphExp", &funPtr));
    EXPECT_EQ(expectedCommandListInstantiateGraphExp, reinterpret_cast<pfnCommandListInstantiateGraphExp>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zeCommandListAppendGraphExp", &funPtr));
    EXPECT_EQ(expectedCommandListAppendGraphExp, reinterpret_cast<pfnCommandListAppendGraphExp>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zeGraphDestroyExp", &funPtr));
    EXPECT_EQ(expectedGraphDestroyExp, reinterpret_cast<pfnGraphDestroyExp>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zeExecutableGraphDestroyExp", &funPtr));
    EXPECT_EQ(expectedExecutableGraphDestroyExp, reinterpret_cast<pfnExecutableGraphDestroyExp>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zeCommandListIsGraphCaptureEnabledExp", &funPtr));
    EXPECT_EQ(expectedCommandListIsGraphCaptureEnabledExp, reinterpret_cast<pfnCommandListIsGraphCaptureEnabledExp>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zeGraphIsEmptyExp", &funPtr));
    EXPECT_EQ(expectedGraphIsEmptyExp, reinterpret_cast<pfnGraphIsEmptyExp>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zeGraphDumpContentsExp", &funPtr));
    EXPECT_EQ(expectedGraphDumpContentsExp, reinterpret_cast<pfnGraphDumpContentsExp>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zeGraphVisitExt", &funPtr));
    EXPECT_EQ(expectedGraphVisitExt, reinterpret_cast<pfnGraphVisitExt>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zeCommandListGetGraphExp", &funPtr));
    EXPECT_EQ(expectedCommandListGetGraphExp, reinterpret_cast<pfnCommandListGetGraphExp>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zeGraphSetDestructionCallbackExp", &funPtr));
    EXPECT_EQ(expectedGraphSetDestructionCallbackExp, reinterpret_cast<pfnGraphSetDestructionCallbackExp>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zeGraphGetNodesExp", &funPtr));
    EXPECT_EQ(expectedGraphGetNodesExp, reinterpret_cast<pfnGraphGetNodesExp>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zeGraphNodeGetPropertiesExp", &funPtr));
    EXPECT_EQ(expectedGraphNodeGetPropertiesExp, reinterpret_cast<pfnGraphNodeGetPropertiesExp>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zeGraphNodesUpdateExp", &funPtr));
    EXPECT_EQ(expectedGraphNodesUpdateExp, reinterpret_cast<pfnGraphNodesUpdateExp>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zeExecutableGraphNodesUpdateExp", &funPtr));
    EXPECT_EQ(expectedExecutableGraphNodesUpdateExp, reinterpret_cast<pfnExecutableGraphNodesUpdateExp>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zeExecutableGraphUpdateExp", &funPtr));
    EXPECT_EQ(expectedExecutableGraphUpdateExp, reinterpret_cast<pfnExecutableGraphUpdateExp>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zeGraphPauseCaptureExt", &funPtr));
    EXPECT_EQ(expectedGraphPauseCaptureExt, reinterpret_cast<pfnGraphPauseCaptureExt>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zeGraphResumeCaptureExt", &funPtr));
    EXPECT_EQ(expectedGraphResumeCaptureExt, reinterpret_cast<pfnGraphResumeCaptureExt>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zexMemGetIpcHandles", &funPtr));
    EXPECT_EQ(expectedMemGetIpcHandles, reinterpret_cast<pfnMemGetIpcHandles>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zexMemOpenIpcHandles", &funPtr));
    EXPECT_EQ(expectedMemOpenIpcHandles, reinterpret_cast<pfnMemOpenIpcHandles>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zeIntelMemMapDeviceMemToHost", &funPtr));
    EXPECT_EQ(expectedIntelMemMapDeviceMemToHost, reinterpret_cast<pfnIntelMemMapDeviceMemToHost>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zeIntelMemGetHandleForAddressRange", &funPtr));
    EXPECT_EQ(expectedIntelMemGetHandleForAddressRange, reinterpret_cast<pfnIntelMemGetHandleForAddressRange>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zeEventGetCounterBasedFlags", &funPtr));
    EXPECT_EQ(expectedEventGetCounterBasedFlags, reinterpret_cast<pfnEventGetCounterBasedFlags>(funPtr));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDriverGetExtensionFunctionAddress(driverHandle, "zeGraphGetIdExt", &funPtr));
    EXPECT_EQ(expectedGraphGetIdExt, reinterpret_cast<pfnGraphGetIdExt>(funPtr));
}

TEST_F(DriverExperimentalApiTest, givenHostPointerApiExistWhenImportingPtrThenExpectProperBehavior) {
    void *basePtr = nullptr;
    size_t offset = 0x20u;
    size_t size = 0x100;
    void *testPtr = ptrOffset(heapPointer, offset);

    auto result = L0::zexDriverImportExternalPointer(driverHandle, testPtr, size);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    void *offsetPtr = ptrOffset(testPtr, offset);

    result = L0::zexDriverGetHostPointerBaseAddress(driverHandle, offsetPtr, &basePtr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(testPtr, basePtr);

    result = L0::zexDriverReleaseImportedPointer(driverHandle, testPtr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
}

TEST_F(DriverExperimentalApiTest, givenGetVersionStringAPIExistsThenGetCurrentVersionString) {
    size_t sizeOfDriverString = 0;
    auto result = L0::zeIntelGetDriverVersionString(driverHandle, nullptr, &sizeOfDriverString);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_NE(sizeOfDriverString, 0u);
    alignas(16) uint8_t stackBuffer[64] = {};
    ASSERT_LE(sizeOfDriverString * sizeof(char), sizeof(stackBuffer));
    char *driverVersionString = reinterpret_cast<char *>(stackBuffer);
    result = L0::zeIntelGetDriverVersionString(driverHandle, driverVersionString, &sizeOfDriverString);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_NE("", driverVersionString);
}

struct GtPinInitTest : public ::testing::Test {
    void SetUp() override {
        NEO::debugManager.flags.ZET_ENABLE_PROGRAM_INSTRUMENTATION.set(true);
        globalDriverHandles = new std::vector<_ze_driver_handle_t *>;
        gtpinInitTimesCalled = 0u;
        driver.driverInitCallBase = true;
        driver.initializeCallBase = true;

        uint32_t (*openPinHandler)(void *) = [](void *arg) -> uint32_t {
            gtpinInitTimesCalled++;
            uint32_t driverCount = 0;
            ze_driver_handle_t driverHandle{};
            auto result = zeDriverGet(&driverCount, nullptr);
            EXPECT_EQ(ZE_RESULT_SUCCESS, result);
            EXPECT_EQ(1u, driverCount);
            if (result != ZE_RESULT_SUCCESS || driverCount != 1) {
                return 1;
            }
            result = zeDriverGet(&driverCount, &driverHandle);
            EXPECT_EQ(1u, driverCount);
            if (result != ZE_RESULT_SUCCESS || driverCount != 1) {
                return 1;
            }
            auto expectedDriverHandle = (*globalDriverHandles)[0];
            EXPECT_EQ(expectedDriverHandle, driverHandle);
            if (expectedDriverHandle != driverHandle) {
                return 1;
            }

            return 0;
        };
        MockOsLibrary::loadLibraryNewObject = new MockOsLibraryCustom(nullptr, false);

        auto osLibrary = static_cast<MockOsLibraryCustom *>(MockOsLibrary::loadLibraryNewObject);

        osLibrary->procMap["OpenGTPin"] = reinterpret_cast<void *>(openPinHandler);
    }
    void TearDown() override {
        delete MockOsLibrary::loadLibraryNewObject;
        for (auto &driverHandle : *globalDriverHandles) {
            delete static_cast<BaseDriver *>(driverHandle);
        }
        delete globalDriverHandles;
        globalDriverHandles = nullptr;
        gtpinInitTimesCalled = 0u;
    }

    DebugManagerStateRestore restorer;
    Mock<Driver> driver;
    static uint32_t gtpinInitTimesCalled;
    VariableBackup<uint32_t> gtpinCounterBackup{&gtpinInitTimesCalled, 0};
    VariableBackup<decltype(NEO::OsLibrary::loadFunc)> funcBackup{&NEO::OsLibrary::loadFunc, MockOsLibrary::load};
    VariableBackup<NEO::OsLibrary *> osLibraryBackup{&MockOsLibrary::loadLibraryNewObject, nullptr};
    VariableBackup<decltype(globalDriverHandles)> globalDriverHandleBackup{&globalDriverHandles, nullptr};
};
uint32_t GtPinInitTest::gtpinInitTimesCalled = 0u;

TEST_F(GtPinInitTest, givenRequirementForGtpinWhenCallingZeInitMultipleTimesThenGtPinIsNotInitialized) {
    EXPECT_FALSE(driver.gtPinInitializationNeeded.load());
    auto result = zeInit(ZE_INIT_FLAG_GPU_ONLY);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(1u, driver.initCalledCount);
    EXPECT_EQ(1u, driver.initializeCalledCount);
    EXPECT_EQ(0u, gtpinInitTimesCalled);
    EXPECT_TRUE(driver.gtPinInitializationNeeded.load());
    driver.gtPinInitializationNeeded = false;
    result = zeInit(ZE_INIT_FLAG_GPU_ONLY);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(2u, driver.initCalledCount);
    EXPECT_EQ(1u, driver.initializeCalledCount);
    EXPECT_EQ(0u, gtpinInitTimesCalled);
    EXPECT_FALSE(driver.gtPinInitializationNeeded.load());
}

TEST_F(GtPinInitTest, givenRequirementForGtpinWhenCallingZeDriverGetMultipleTimesThenGtPinIsInitializedOnlyOnce) {
    auto result = zeInit(ZE_INIT_FLAG_GPU_ONLY);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(1u, driver.initCalledCount);
    EXPECT_EQ(1u, driver.initializeCalledCount);
    EXPECT_EQ(0u, gtpinInitTimesCalled);
    uint32_t driverCount = 0;
    ze_driver_handle_t driverHandle{};
    result = zeDriverGet(&driverCount, nullptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    ASSERT_EQ(1u, driverCount);
    result = zeDriverGet(&driverCount, &driverHandle);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);
    ASSERT_EQ(1u, driverCount);
    auto expectedDriverHandle = (*globalDriverHandles)[0];
    EXPECT_EQ(expectedDriverHandle, driverHandle);

    EXPECT_EQ(1u, driver.initCalledCount);
    EXPECT_EQ(1u, driver.initializeCalledCount);
    EXPECT_EQ(1u, gtpinInitTimesCalled);
}

TEST_F(GtPinInitTest, givenGtpinInitSkippedWhenCallingZeDriverGetThenGtPinIsInitializedOnlyAfterSkipIsCleared) {
    driver.setGtpinInitSkipped(true);
    auto result = zeInit(ZE_INIT_FLAG_GPU_ONLY);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    uint32_t driverCount = 1;
    ze_driver_handle_t driverHandle{};
    result = zeDriverGet(&driverCount, &driverHandle);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(0u, gtpinInitTimesCalled);
    EXPECT_TRUE(driver.gtPinInitializationNeeded.load());

    driver.setGtpinInitSkipped(false);
    driverCount = 1;
    result = zeDriverGet(&driverCount, &driverHandle);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(1u, gtpinInitTimesCalled);
    EXPECT_FALSE(driver.gtPinInitializationNeeded.load());
}

TEST_F(GtPinInitTest, givenFailureWhenInitializingGtpinThenTheErrorIsNotExposedInZeDriverGetFunction) {

    uint32_t (*gtPinInit)(void *) = [](void *arg) -> uint32_t {
        return 1; // failure
    };

    auto osLibrary = static_cast<MockOsLibraryCustom *>(MockOsLibrary::loadLibraryNewObject);
    osLibrary->procMap["OpenGTPin"] = reinterpret_cast<void *>(gtPinInit);
    auto result = zeInit(ZE_INIT_FLAG_GPU_ONLY);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(1u, driver.initCalledCount);
    EXPECT_EQ(1u, driver.initializeCalledCount);
    uint32_t driverCount = 0;
    ze_driver_handle_t driverHandle{};
    result = zeDriverGet(&driverCount, nullptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    ASSERT_EQ(1u, driverCount);
    result = zeDriverGet(&driverCount, &driverHandle);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);
    ASSERT_EQ(1u, driverCount);
    auto expectedDriverHandle = (*globalDriverHandles)[0];
    EXPECT_EQ(expectedDriverHandle, driverHandle);
}

TEST_F(GtPinInitTest, givenRequirementForGtpinWhenCallingZeInitDriversWithoutDriverHandlesRequestedMultipleTimesThenGtPinIsNotInitialized) {
    ze_init_driver_type_desc_t desc = {ZE_STRUCTURE_TYPE_INIT_DRIVER_TYPE_DESC};
    desc.flags = ZE_INIT_DRIVER_TYPE_FLAG_GPU;
    desc.pNext = nullptr;
    uint32_t driverCount = 0;
    EXPECT_FALSE(driver.gtPinInitializationNeeded.load());
    auto result = zeInitDrivers(&driverCount, nullptr, &desc);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(1u, driver.initCalledCount);
    EXPECT_EQ(1u, driver.initializeCalledCount);
    EXPECT_EQ(0u, gtpinInitTimesCalled);
    EXPECT_TRUE(driver.gtPinInitializationNeeded.load());
    driver.gtPinInitializationNeeded = false;
    driverCount = 0;
    result = zeInitDrivers(&driverCount, nullptr, &desc);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(2u, driver.initCalledCount);
    EXPECT_EQ(1u, driver.initializeCalledCount);
    EXPECT_EQ(0u, gtpinInitTimesCalled);
    EXPECT_FALSE(driver.gtPinInitializationNeeded.load());
}

TEST_F(GtPinInitTest, givenRequirementForGtpinWhenCallingZeInitDriversWithoutDriverHandlesRequestedAndCountZeroMultipleTimesThenGtPinIsNotInitialized) {
    ze_init_driver_type_desc_t desc = {ZE_STRUCTURE_TYPE_INIT_DRIVER_TYPE_DESC};
    desc.flags = ZE_INIT_DRIVER_TYPE_FLAG_GPU;
    desc.pNext = nullptr;
    uint32_t driverCount = 0;
    EXPECT_FALSE(driver.gtPinInitializationNeeded.load());
    auto result = zeInitDrivers(&driverCount, nullptr, &desc);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(1u, driver.initCalledCount);
    EXPECT_EQ(1u, driver.initializeCalledCount);
    EXPECT_EQ(0u, gtpinInitTimesCalled);
    EXPECT_TRUE(driver.gtPinInitializationNeeded.load());
    driver.gtPinInitializationNeeded = false;
    driverCount = 0;
    ze_driver_handle_t driverHandle{};
    result = zeInitDrivers(&driverCount, &driverHandle, &desc);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(2u, driver.initCalledCount);
    EXPECT_EQ(1u, driver.initializeCalledCount);
    EXPECT_EQ(0u, gtpinInitTimesCalled);
    EXPECT_FALSE(driver.gtPinInitializationNeeded.load());
}

TEST_F(GtPinInitTest, givenRequirementForGtpinWhenCallingZeInitDriversMultipleTimesThenGtPinIsInitializedOnlyOnce) {
    ze_init_driver_type_desc_t desc = {ZE_STRUCTURE_TYPE_INIT_DRIVER_TYPE_DESC};
    desc.flags = ZE_INIT_DRIVER_TYPE_FLAG_GPU;
    desc.pNext = nullptr;
    uint32_t driverCount = 0;
    ze_driver_handle_t driverHandle{};
    auto result = zeInitDrivers(&driverCount, nullptr, &desc);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(1u, driver.initCalledCount);
    EXPECT_EQ(1u, driver.initializeCalledCount);
    EXPECT_EQ(0u, gtpinInitTimesCalled);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    ASSERT_EQ(1u, driverCount);
    result = zeInitDrivers(&driverCount, &driverHandle, &desc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);
    ASSERT_EQ(1u, driverCount);
    auto expectedDriverHandle = (*globalDriverHandles)[0];
    EXPECT_EQ(expectedDriverHandle, driverHandle);

    EXPECT_EQ(2u, driver.initCalledCount);
    EXPECT_EQ(1u, driver.initializeCalledCount);
    EXPECT_EQ(1u, gtpinInitTimesCalled);
}

TEST_F(GtPinInitTest, givenFailureWhenInitializingGtpinThenTheErrorIsNotExposedInZeInitDriversFunction) {

    uint32_t (*gtPinInit)(void *) = [](void *arg) -> uint32_t {
        return 1; // failure
    };

    auto osLibrary = static_cast<MockOsLibraryCustom *>(MockOsLibrary::loadLibraryNewObject);
    osLibrary->procMap["OpenGTPin"] = reinterpret_cast<void *>(gtPinInit);
    ze_init_driver_type_desc_t desc = {ZE_STRUCTURE_TYPE_INIT_DRIVER_TYPE_DESC};
    desc.flags = ZE_INIT_DRIVER_TYPE_FLAG_GPU;
    desc.pNext = nullptr;
    uint32_t driverCount = 0;
    ze_driver_handle_t driverHandle{};
    auto result = zeInitDrivers(&driverCount, nullptr, &desc);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(1u, driver.initCalledCount);
    EXPECT_EQ(1u, driver.initializeCalledCount);
    ASSERT_EQ(1u, driverCount);
    result = zeInitDrivers(&driverCount, &driverHandle, &desc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);
    ASSERT_EQ(1u, driverCount);
    auto expectedDriverHandle = (*globalDriverHandles)[0];
    EXPECT_EQ(expectedDriverHandle, driverHandle);
}

TEST(InitDriversTest, givenZeInitDriversCalledWhenCallingZeInitDriversInForkedProcessThenNewDriverIsInitialized) {
    Mock<Driver> driver;
    uint32_t driverCount = 0;
    ze_init_driver_type_desc_t desc = {ZE_STRUCTURE_TYPE_INIT_DRIVER_TYPE_DESC};
    desc.flags = ZE_INIT_DRIVER_TYPE_FLAG_GPU;
    desc.pNext = nullptr;
    driver.pid = NEO::SysCalls::getCurrentProcessId();

    ze_result_t result = zeInitDrivers(&driverCount, nullptr, &desc);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    // change pid in driver
    driver.pid = NEO::SysCalls::getCurrentProcessId() - 1;

    result = zeInitDrivers(&driverCount, nullptr, &desc);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    EXPECT_TRUE(levelZeroDriverInitialized);
    EXPECT_EQ(2u, driver.initCalledCount);

    // pid updated to current pid
    auto expectedPid = NEO::SysCalls::getCurrentProcessId();
    EXPECT_EQ(expectedPid, driver.pid);
}

TEST(InitDriversTest, givenNullDriverHandlePointerWhenInitDriversIsCalledWithACountThenErrorInvalidNullPointerIsReturned) {
    Mock<Driver> driver;
    driver.driverGetCallBase = false;
    ze_init_driver_type_desc_t desc = {ZE_STRUCTURE_TYPE_INIT_DRIVER_TYPE_DESC};
    desc.flags = ZE_INIT_DRIVER_TYPE_FLAG_GPU;
    desc.pNext = nullptr;
    uint32_t driverCount = 0;
    auto result = zeInitDrivers(&driverCount, nullptr, &desc);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(1u, driver.initCalledCount);
    ASSERT_EQ(1u, driverCount);
    result = zeInitDrivers(&driverCount, nullptr, &desc);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_NULL_POINTER, result);
}

TEST(InitDriversTest, givennInitDriversIsCalledWhenDriverinitFailsThenUninitializedDriverIsReturned) {
    Mock<Driver> driver;
    driver.failInitDriver = true;
    ze_init_driver_type_desc_t desc = {ZE_STRUCTURE_TYPE_INIT_DRIVER_TYPE_DESC};
    desc.flags = ZE_INIT_DRIVER_TYPE_FLAG_GPU;
    desc.pNext = nullptr;
    uint32_t driverCount = 0;
    auto result = zeInitDrivers(&driverCount, nullptr, &desc);
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, result);
}

TEST(InitDriversTest, givenAllPossibleFlagCombinationsWhenInitDriversIsCalledThenCorrectResultsAreReturned) {
    struct TestCase {
        uint32_t flags;
        ze_result_t expectedResult;
        bool expectDriverHandle;
    };

    std::vector<TestCase> testCases = {
        {0, ZE_RESULT_ERROR_UNINITIALIZED, false},
        {ZE_INIT_DRIVER_TYPE_FLAG_GPU, ZE_RESULT_SUCCESS, true},
        {ZE_INIT_DRIVER_TYPE_FLAG_GPU | ZE_INIT_DRIVER_TYPE_FLAG_NPU, ZE_RESULT_SUCCESS, true},
        {UINT32_MAX, ZE_RESULT_SUCCESS, true},
        {ZE_INIT_DRIVER_TYPE_FLAG_NPU, ZE_RESULT_ERROR_UNINITIALIZED, false},
        {UINT32_MAX & !ZE_INIT_DRIVER_TYPE_FLAG_GPU, ZE_RESULT_ERROR_UNINITIALIZED, false}};

    for (const auto &testCase : testCases) {
        Mock<Driver> driver;
        driver.driverGetCallBase = false;
        uint32_t count = 0;
        ze_driver_handle_t driverHandle = nullptr;
        ze_init_driver_type_desc_t desc = {ZE_STRUCTURE_TYPE_INIT_DRIVER_TYPE_DESC};
        desc.flags = testCase.flags;
        desc.pNext = nullptr;

        ze_result_t result = zeInitDrivers(&count, nullptr, &desc);
        EXPECT_EQ(testCase.expectedResult, result);
        if (testCase.expectDriverHandle) {
            EXPECT_GT(count, 0u);
            result = zeInitDrivers(&count, &driverHandle, &desc);
            EXPECT_EQ(testCase.expectedResult, result);
            EXPECT_NE(nullptr, driverHandle);
            EXPECT_TRUE(levelZeroDriverInitialized);
        } else {
            EXPECT_EQ(0U, count);
            EXPECT_EQ(nullptr, driverHandle);
        }
    }
}

TEST(MultiDriverHandleTest, givenMultiplesDifferentDevicesWhenGetDriverHandleThenSeparateDriverHandleIsReturnedPerEachProductFamily) {
    if (!NEO::hardwareInfoSetup[IGFX_LUNARLAKE] ||
        !NEO::hardwareInfoSetup[IGFX_BMG] ||
        !NEO::hardwareInfoSetup[IGFX_PTL]) {
        GTEST_SKIP();
    }

    VariableBackup<UltHwConfig> backup(&ultHwConfig);
    const size_t numRootDevices = 5u;
    MockExecutionEnvironment executionEnvironment(defaultHwInfo.get(), true, numRootDevices);

    executionEnvironment.rootDeviceEnvironments[0]->getMutableHardwareInfo()->platform.eProductFamily = IGFX_LUNARLAKE;
    executionEnvironment.rootDeviceEnvironments[0]->getMutableHardwareInfo()->capabilityTable.isIntegratedDevice = true;
    executionEnvironment.rootDeviceEnvironments[1]->getMutableHardwareInfo()->platform.eProductFamily = IGFX_BMG;
    executionEnvironment.rootDeviceEnvironments[1]->getMutableHardwareInfo()->capabilityTable.isIntegratedDevice = false;
    executionEnvironment.rootDeviceEnvironments[2]->getMutableHardwareInfo()->platform.eProductFamily = IGFX_LUNARLAKE;
    executionEnvironment.rootDeviceEnvironments[2]->getMutableHardwareInfo()->capabilityTable.isIntegratedDevice = true;
    executionEnvironment.rootDeviceEnvironments[3]->getMutableHardwareInfo()->platform.eProductFamily = IGFX_LUNARLAKE;
    executionEnvironment.rootDeviceEnvironments[3]->getMutableHardwareInfo()->capabilityTable.isIntegratedDevice = true;
    executionEnvironment.rootDeviceEnvironments[4]->getMutableHardwareInfo()->platform.eProductFamily = IGFX_PTL;
    executionEnvironment.rootDeviceEnvironments[4]->getMutableHardwareInfo()->capabilityTable.isIntegratedDevice = true;

    ultHwConfig.sourceExecutionEnvironment = &executionEnvironment;

    ze_result_t result = ZE_RESULT_ERROR_UNINITIALIZED;
    Driver driver;
    driver.initialize(&result);

    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    ASSERT_FALSE(globalDriverHandles->empty());
    uint32_t numDrivers = 0;
    zeDriverGet(&numDrivers, nullptr);

    ASSERT_EQ(3u, numDrivers);

    ze_driver_handle_t drivers[3];
    zeDriverGet(&numDrivers, drivers);

    auto driver0 = static_cast<L0::DriverHandle *>(drivers[0]);
    auto driver1 = static_cast<L0::DriverHandle *>(drivers[1]);
    auto driver2 = static_cast<L0::DriverHandle *>(drivers[2]);

    EXPECT_EQ(1u, driver0->devices.size());
    EXPECT_EQ(IGFX_BMG, driver0->devices[0]->getHwInfo().platform.eProductFamily);

    EXPECT_EQ(1u, driver1->devices.size());
    EXPECT_EQ(IGFX_PTL, driver1->devices[0]->getHwInfo().platform.eProductFamily);

    EXPECT_EQ(3u, driver2->devices.size());
    EXPECT_EQ(IGFX_LUNARLAKE, driver2->devices[0]->getHwInfo().platform.eProductFamily);
    EXPECT_EQ(IGFX_LUNARLAKE, driver2->devices[1]->getHwInfo().platform.eProductFamily);
    EXPECT_EQ(IGFX_LUNARLAKE, driver2->devices[2]->getHwInfo().platform.eProductFamily);

    delete driver0;
    delete driver1;
    delete driver2;

    globalDriverHandles->clear();
}

TEST_F(DriverExtensionsTest, givenEnableIgcaTargetPropertiesWhenAskingForExtensionsThenIgcaTargetExtensionIsReturnedOnlyWhenEnabled) {
    auto isExtensionReported = [](const std::vector<ze_driver_extension_properties_t> &extensions, const char *extensionName) {
        return std::any_of(extensions.begin(), extensions.end(), [extensionName](const auto &extension) { return strcmp(extension.name, extensionName) == 0; });
    };
    EXPECT_FALSE(isExtensionReported(extensionProperties, ZE_IGCA_TARGET_EXT_NAME));

    DebugManagerStateRestore restorer;
    for (const auto enableIgcaTargetProperties : {0, 1}) {
        debugManager.flags.EnableIgcaTargetProperties.set(enableIgcaTargetProperties);
        uint32_t count = 0;
        EXPECT_EQ(ZE_RESULT_SUCCESS, driverHandle->getExtensionProperties(&count, nullptr));
        extensionProperties.resize(count);
        EXPECT_EQ(ZE_RESULT_SUCCESS, driverHandle->getExtensionProperties(&count, extensionProperties.data()));

        EXPECT_EQ(enableIgcaTargetProperties == 1, isExtensionReported(extensionProperties, ZE_IGCA_TARGET_EXT_NAME));
    }
    verifyExtensionDefinition(ZE_IGCA_TARGET_EXT_NAME, ZE_IGCA_TARGET_EXT_VERSION_1_0);
}

TEST_F(DriverExtensionsTest, givenDriverHandleWhenAskingForExtensionsThenReturnCorrectVersions) {

    // Standard Core Extensions
    verifyExtensionDefinition(ZE_CACHELINE_SIZE_EXT_NAME, ZE_DEVICE_CACHE_LINE_SIZE_EXT_VERSION_CURRENT);
    verifyExtensionDefinition(ZE_CONTEXT_POWER_SAVING_HINT_EXT_NAME, ZE_POWER_SAVING_HINT_EXT_VERSION_CURRENT);
    verifyExtensionDefinition(ZE_DEVICE_COMPUTE_DOTPRODUCT_PROPERTIES_EXT_NAME, ZE_DEVICE_COMPUTE_DOTPRODUCT_PROPERTIES_EXT_VERSION_CURRENT);
    verifyExtensionDefinition(ZE_DEVICE_IP_VERSION_EXT_NAME, ZE_DEVICE_IP_VERSION_VERSION_CURRENT);
    verifyExtensionDefinition(ZE_DEVICE_LUID_EXT_NAME, ZE_DEVICE_LUID_EXT_VERSION_CURRENT);
    verifyExtensionDefinition(ZE_DEVICE_MEMORY_PROPERTIES_EXT_NAME, ZE_DEVICE_MEMORY_PROPERTIES_EXT_VERSION_CURRENT);
    verifyExtensionDefinition(ZE_DEVICE_USABLEMEM_SIZE_PROPERTIES_EXT_NAME, ZE_DEVICE_USABLEMEM_SIZE_PROPERTIES_EXT_VERSION_CURRENT);
    verifyExtensionDefinition(ZE_DEVICE_VECTOR_SIZES_EXT_NAME, ZE_DEVICE_VECTOR_SIZES_EXT_VERSION_CURRENT);
    verifyExtensionDefinition(ZE_DRIVER_DDI_HANDLES_EXT_NAME, ZE_DRIVER_DDI_HANDLES_EXT_VERSION_CURRENT);
    verifyExtensionDefinition(ZE_EU_COUNT_EXT_NAME, ZE_EU_COUNT_EXT_VERSION_CURRENT);
    verifyExtensionDefinition(ZE_EVENT_QUERY_KERNEL_TIMESTAMPS_EXT_NAME, ZE_EVENT_QUERY_KERNEL_TIMESTAMPS_EXT_VERSION_CURRENT);
    verifyExtensionDefinition(ZE_EXTERNAL_MEMORY_MAPPING_EXT_NAME, ZE_EXTERNAL_MEMMAP_SYSMEM_EXT_VERSION_CURRENT);
    verifyExtensionDefinition(ZE_EXTERNAL_SEMAPHORES_EXTENSION_NAME, ZE_EXTERNAL_SEMAPHORE_EXT_VERSION_1_0);
    verifyExtensionDefinition(ZE_FLOAT_ATOMICS_EXT_NAME, ZE_FLOAT_ATOMICS_EXT_VERSION_CURRENT);
    verifyExtensionDefinition(ZE_IMAGE_COPY_EXT_NAME, ZE_IMAGE_COPY_EXT_VERSION_CURRENT);
    verifyExtensionDefinition(ZE_IMAGE_QUERY_ALLOC_PROPERTIES_EXT_NAME, ZE_IMAGE_QUERY_ALLOC_PROPERTIES_EXT_VERSION_CURRENT);
    verifyExtensionDefinition(ZE_IMAGE_VIEW_EXT_NAME, ZE_IMAGE_VIEW_EXT_VERSION_CURRENT);
    verifyExtensionDefinition(ZE_IMAGE_VIEW_PLANAR_EXT_NAME, ZE_IMAGE_VIEW_PLANAR_EXT_VERSION_CURRENT);
    verifyExtensionDefinition(ZE_KERNEL_MAX_GROUP_SIZE_PROPERTIES_EXT_NAME, ZE_KERNEL_MAX_GROUP_SIZE_PROPERTIES_EXT_VERSION_CURRENT);
    verifyExtensionDefinition(ZE_LINKAGE_INSPECTION_EXT_NAME, ZE_LINKAGE_INSPECTION_EXT_VERSION_CURRENT);
    verifyExtensionDefinition(ZE_MEMORY_COMPRESSION_HINTS_EXT_NAME, ZE_MEMORY_COMPRESSION_HINTS_EXT_VERSION_CURRENT);
    verifyExtensionDefinition(ZE_MEMORY_FREE_POLICIES_EXT_NAME, ZE_MEMORY_FREE_POLICIES_EXT_VERSION_CURRENT);
    verifyExtensionDefinition(ZE_PCI_PROPERTIES_EXT_NAME, ZE_PCI_PROPERTIES_EXT_VERSION_CURRENT);
    verifyExtensionDefinition(ZE_RAYTRACING_EXT_NAME, ZE_RAYTRACING_EXT_VERSION_CURRENT);
    verifyExtensionDefinition(ZE_RTAS_EXT_NAME, ZE_RTAS_BUILDER_EXT_VERSION_CURRENT);
    verifyExtensionDefinition(ZE_SRGB_EXT_NAME, ZE_SRGB_EXT_VERSION_CURRENT);
    verifyExtensionDefinition(ZE_RECORD_REPLAY_GRAPH_EXT_NAME, ZE_RECORD_REPLAY_GRAPH_EXT_VERSION_1_0);
    verifyExtensionDefinition(ZE_MUTABLE_COMMAND_LIST_EXT_NAME, ZE_MUTABLE_COMMAND_LIST_EXT_VERSION_1_0);

    // Experimental extensions
    verifyExtensionDefinition(ZE_BANDWIDTH_PROPERTIES_EXP_NAME, ZE_BANDWIDTH_PROPERTIES_EXP_VERSION_CURRENT);
    verifyExtensionDefinition(ZE_CONTEXT_POWER_SAVING_HINT_EXP_NAME, ZE_POWER_SAVING_HINT_EXP_VERSION_CURRENT);
    verifyExtensionDefinition(ZE_EVENT_QUERY_TIMESTAMPS_EXP_NAME, ZE_EVENT_QUERY_TIMESTAMPS_EXP_VERSION_CURRENT);
    verifyExtensionDefinition(ZE_FABRIC_EXP_NAME, ZE_FABRIC_EXP_VERSION_CURRENT);
    verifyExtensionDefinition(ZE_GET_KERNEL_ALLOCATION_PROPERTIES_EXP_NAME, ZE_KERNEL_GET_ALLOCATION_PROPERTIES_EXP_VERSION_CURRENT);
    verifyExtensionDefinition(ZE_GET_KERNEL_BINARY_EXP_NAME, ZE_KERNEL_GET_BINARY_EXP_VERSION_CURRENT);
    verifyExtensionDefinition(ZE_GLOBAL_OFFSET_EXP_NAME, ZE_GLOBAL_OFFSET_EXP_VERSION_CURRENT);
    verifyExtensionDefinition(ZE_IMAGE_MEMORY_PROPERTIES_EXP_NAME, ZE_IMAGE_MEMORY_PROPERTIES_EXP_VERSION_CURRENT);
    verifyExtensionDefinition(ZE_IMMEDIATE_COMMAND_LIST_APPEND_EXP_NAME, ZE_IMMEDIATE_COMMAND_LIST_APPEND_EXP_VERSION_CURRENT);
    verifyExtensionDefinition(ZE_KERNEL_SCHEDULING_HINTS_EXP_NAME, ZE_SCHEDULING_HINTS_EXP_VERSION_CURRENT);
    verifyExtensionDefinition(ZE_MODULE_PROGRAM_EXP_NAME, ZE_MODULE_PROGRAM_EXP_VERSION_CURRENT);
    verifyExtensionDefinition(ZE_MUTABLE_COMMAND_LIST_EXP_NAME, ZE_MUTABLE_COMMAND_LIST_EXP_VERSION_1_1);
    verifyExtensionDefinition(ZE_RECORD_REPLAY_GRAPH_EXP_NAME, ZE_RECORD_REPLAY_GRAPH_EXP_VERSION_1_0);
    verifyExtensionDefinition(ZE_COMMAND_VISIT_EXT_NAME, ZE_COMMAND_VISIT_EXT_VERSION_CURRENT);
    verifyExtensionDefinition(ZE_RELAXED_ALLOCATION_LIMITS_EXP_NAME, ZE_RELAXED_ALLOCATION_LIMITS_EXP_VERSION_CURRENT);
    verifyExtensionDefinition(ZE_RTAS_BUILDER_EXP_NAME, ZE_RTAS_BUILDER_EXP_VERSION_CURRENT);
    verifyExtensionDefinition(ZE_SUB_ALLOCATIONS_EXP_NAME, ZE_SUB_ALLOCATIONS_EXP_VERSION_CURRENT);
    verifyExtensionDefinition(ZEX_MEMORY_FREE_CALLBACK_EXT_NAME, ZEX_MEMORY_FREE_CALLBACK_EXT_VERSION_CURRENT);
    verifyExtensionDefinition(ZEX_MEM_IPC_HANDLES_NAME, ZEX_MEM_IPC_HANDLES_VERSION_CURRENT);
    verifyExtensionDefinition(ZEX_DRIVER_IMPORT_HOST_POINTER_NAME, ZEX_DRIVER_IMPORT_HOST_POINTER_VERSION_1_0);

    // Intel specific experimental extensions
    verifyExtensionDefinition(ZE_INTEL_DEVICE_BLOCK_ARRAY_EXP_NAME, ZE_INTEL_DEVICE_BLOCK_ARRAY_EXP_PROPERTIES_VERSION_CURRENT);
    verifyExtensionDefinition(ZE_INTEL_DEVICE_MODULE_DP_PROPERTIES_EXP_NAME, ZE_INTEL_DEVICE_MODULE_DP_PROPERTIES_EXP_VERSION_CURRENT);
    verifyExtensionDefinition(ZE_INTEL_GET_DRIVER_VERSION_STRING_EXP_NAME, ZE_INTEL_GET_DRIVER_VERSION_STRING_EXP_VERSION_CURRENT);
    verifyExtensionDefinition(ZE_INTEL_IMAGE_ALLOCATION_DEVICE_EXP_NAME, ZE_INTEL_IMAGE_ALLOCATION_DEVICE_EXP_VERSION_CURRENT);
    verifyExtensionDefinition(ZE_INTEL_KERNEL_GET_PROGRAM_BINARY_EXP_NAME, ZE_INTEL_KERNEL_GET_PROGRAM_BINARY_EXP_VERSION_CURRENT);
    verifyExtensionDefinition(ZE_INTEL_MEM_GET_HANDLE_FOR_ADDRESS_RANGE_EXP_NAME, ZE_INTEL_MEM_GET_HANDLE_FOR_ADDRESS_RANGE_EXP_VERSION_CURRENT);
    verifyExtensionDefinition(ZE_INTEL_XE_DEVICE_PROPERTIES_EXP_NAME, ZE_INTEL_XE_DEVICE_EXP_PROPERTIES_VERSION_CURRENT);
    verifyExtensionDefinition(ZEX_INTEL_QUEUE_COPY_OPERATIONS_OFFLOAD_HINT_EXP_NAME, ZEX_INTEL_QUEUE_COPY_OPERATIONS_OFFLOAD_HINT_EXP_VERSION_CURRENT);
}

} // namespace ult
} // namespace L0
