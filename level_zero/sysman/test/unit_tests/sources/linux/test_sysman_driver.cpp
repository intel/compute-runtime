/*
 * Copyright (C) 2023-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/helpers/string.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/os_interface/linux/sys_calls_linux_ult.h"

#include "level_zero/core/source/driver/driver.h"
#include "level_zero/sysman/source/api/events/linux/sysman_os_events_imp.h"
#include "level_zero/sysman/source/driver/sysman_driver_handle_imp.h"
#include "level_zero/sysman/test/unit_tests/sources/linux/mock_sysman_driver.h"
#include "level_zero/sysman/test/unit_tests/sources/linux/mock_sysman_drm.h"
#include "level_zero/sysman/test/unit_tests/sources/linux/mock_sysman_fixture.h"
#include "level_zero/zes_intel_gpu_sysman.h"

#include "driver_version.h"
#include "gtest/gtest.h"

#include <cstring>

namespace L0 {
namespace Sysman {
namespace ult {

TEST(zesInit, whenCallingZesInitThenInitializeOnDriverIsCalled) {
    MockSysmanDriver driver;

    auto result = zesInit(ZE_INIT_FLAG_GPU_ONLY);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(1u, driver.initCalledCount);
}

TEST(zesInit, whenCallingZesInitWithNoFlagsThenInitializeOnDriverIsCalled) {
    MockSysmanDriver driver;

    auto result = zesInit(0);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(1u, driver.initCalledCount);
}

TEST(zesInit, whenCallingZesInitWithoutGpuOnlyFlagThenInitializeOnDriverIsNotCalled) {
    MockSysmanDriver driver;

    auto result = zesInit(ZE_INIT_FLAG_VPU_ONLY);
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, result);
    EXPECT_EQ(0u, driver.initCalledCount);
}

TEST(zesInit, whenCallingZesInitWhenDriverInitFailsThenUninitializedIsReturned) {
    MockSysmanDriver driver;
    driver.useBaseInit = false;
    driver.useBaseDriverInit = true;
    driver.sysmanInitFail = true;

    auto result = zesInit(0);
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, result);
    EXPECT_EQ(1u, driver.initCalledCount);
}

TEST(zesInit, whenCallingZesDriverGetWithoutZesInitThenZesDriverGetCallNotSucceed) {
    uint32_t count = 0;
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, zesDriverGet(&count, nullptr));
}

struct SysmanDriverTestNoDeviceCreate : public SysmanHwInfoTest {
    void SetUp() override {
        executionEnvironment = new NEO::ExecutionEnvironment();
        executionEnvironment->prepareRootDeviceEnvironments(numRootDevices);
        for (auto i = 0u; i < executionEnvironment->rootDeviceEnvironments.size(); i++) {
            initSysmanTestRootDeviceEnvironment(*executionEnvironment->rootDeviceEnvironments[i], &sysmanHwInfo);
            executionEnvironment->rootDeviceEnvironments[i]->osInterface = std::make_unique<NEO::OSInterface>();
            executionEnvironment->rootDeviceEnvironments[i]->osInterface->setDriverModel(std::make_unique<SysmanMockDrm>(*executionEnvironment->rootDeviceEnvironments[i]));
        }
    }

    NEO::ExecutionEnvironment *executionEnvironment = nullptr;
    const uint32_t numRootDevices = 3u;
};

TEST_F(SysmanDriverTestNoDeviceCreate, GivenReadLinkSysCallFailWhenInitializingSysmanDriverWithArrayOfDevicesThenSysmanDeviceCreateFailAndDriverIsNull) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsRealpath)> mockRealPath(&NEO::SysCalls::sysCallsRealpath, [](const char *path, char *buf) -> char * {
        constexpr size_t sizeofPath = sizeof("/sys/devices/pci0000:00/0000:00:02.0");
        strcpy_s(buf, sizeofPath, "/sys/devices/pci0000:00/0000:00:02.0");
        return buf;
    });

    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, [](const char *path, char *buf, size_t bufsize) -> int {
        return -1;
    });
    ze_result_t returnValue;
    this->executionEnvironment->incRefInternal();
    auto driverHandle = L0::Sysman::SysmanDriverHandle::create(*executionEnvironment, &returnValue);
    EXPECT_EQ(nullptr, driverHandle);
    EXPECT_EQ(returnValue, ZE_RESULT_ERROR_UNINITIALIZED);
    this->executionEnvironment->decRefInternal();
}

TEST_F(SysmanDriverTestNoDeviceCreate, GivenRealpathSysCallFailWhenInitializingSysmanDriverWithArrayOfDevicesThenSysmanDeviceCreateFailAndDriverIsNull) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsRealpath)> mockRealPath(&NEO::SysCalls::sysCallsRealpath, [](const char *path, char *buf) -> char * {
        return nullptr;
    });
    ze_result_t returnValue;
    this->executionEnvironment->incRefInternal();
    auto driverHandle = L0::Sysman::SysmanDriverHandle::create(*executionEnvironment, &returnValue);
    EXPECT_EQ(nullptr, driverHandle);
    EXPECT_EQ(returnValue, ZE_RESULT_ERROR_UNINITIALIZED);
    this->executionEnvironment->decRefInternal();
}

using SysmanDriverHandleCreate = SysmanHwInfoTest;
TEST_F(SysmanDriverHandleCreate, GivenOneDeviceFailureWhenInitializingSysmanDriverWithArrayOfDevicesThenDriverCreatedWithRemainingDevices) {
    const uint32_t numRootDevices = 3u;

    VariableBackup<decltype(NEO::SysCalls::sysCallsRealpath)> mockRealPath(&NEO::SysCalls::sysCallsRealpath, [](const char *path, char *buf) -> char * {
        constexpr size_t sizeofPath = sizeof("/sys/devices/pci0000:00/0000:00:02.0");
        strcpy_s(buf, sizeofPath, "/sys/devices/pci0000:00/0000:00:02.0");
        return buf;
    });

    static int readlinkPartialFailCallIndex = 0;
    readlinkPartialFailCallIndex = 0;
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, [](const char *path, char *buf, size_t bufsize) -> int {
        // Fail only the first device; let the rest succeed
        if (readlinkPartialFailCallIndex++ == 0) {
            return -1;
        }
        std::string str = "../../devices/pci0000:37/0000:37:01.0/0000:38:00.0/0000:39:01.0/0000:3a:00.0/drm/renderD128";
        std::memcpy(buf, str.c_str(), str.size());
        return static_cast<int>(str.size());
    });

    auto executionEnvironment = new NEO::ExecutionEnvironment();
    executionEnvironment->prepareRootDeviceEnvironments(numRootDevices);
    for (auto i = 0u; i < executionEnvironment->rootDeviceEnvironments.size(); i++) {
        initSysmanTestRootDeviceEnvironment(*executionEnvironment->rootDeviceEnvironments[i], &sysmanHwInfo);
        executionEnvironment->rootDeviceEnvironments[i]->osInterface = std::make_unique<NEO::OSInterface>();
        executionEnvironment->rootDeviceEnvironments[i]->osInterface->setDriverModel(std::make_unique<SysmanMockDrm>(*executionEnvironment->rootDeviceEnvironments[i]));
    }

    ze_result_t returnValue = ZE_RESULT_SUCCESS;
    executionEnvironment->incRefInternal();
    auto driverHandle = L0::Sysman::SysmanDriverHandle::create(*executionEnvironment, &returnValue);
    EXPECT_NE(nullptr, driverHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, returnValue);
    auto *driverHandleImp = static_cast<L0::Sysman::SysmanDriverHandleImp *>(driverHandle);
    EXPECT_EQ(numRootDevices - 1u, driverHandleImp->sysmanDevices.size());
    delete driverHandle;
    L0::Sysman::globalSysmanDriver = nullptr;
    executionEnvironment->decRefInternal();
}

struct SysmanDriverHandleTest : public SysmanHwInfoTest {
    void SetUp() override {
        VariableBackup<decltype(NEO::SysCalls::sysCallsRealpath)> mockRealPath(&NEO::SysCalls::sysCallsRealpath, [](const char *path, char *buf) -> char * {
            constexpr size_t sizeofPath = sizeof("/sys/devices/pci0000:00/0000:00:02.0");
            strcpy_s(buf, sizeofPath, "/sys/devices/pci0000:00/0000:00:02.0");
            return buf;
        });

        VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, [](const char *path, char *buf, size_t bufsize) -> int {
            std::string str = "../../devices/pci0000:37/0000:37:01.0/0000:38:00.0/0000:39:01.0/0000:3a:00.0/drm/renderD128";
            std::memcpy(buf, str.c_str(), str.size());
            return static_cast<int>(str.size());
        });
        ze_result_t returnValue;

        executionEnvironment = new NEO::ExecutionEnvironment();
        executionEnvironment->prepareRootDeviceEnvironments(numRootDevices);
        for (auto i = 0u; i < executionEnvironment->rootDeviceEnvironments.size(); i++) {
            initSysmanTestRootDeviceEnvironment(*executionEnvironment->rootDeviceEnvironments[i], &sysmanHwInfo);
            executionEnvironment->rootDeviceEnvironments[i]->osInterface = std::make_unique<NEO::OSInterface>();
            executionEnvironment->rootDeviceEnvironments[i]->osInterface->setDriverModel(std::make_unique<SysmanMockDrm>(*executionEnvironment->rootDeviceEnvironments[i]));
        }

        driverHandle = L0::Sysman::SysmanDriverHandle::create(*executionEnvironment, &returnValue);
        L0::Sysman::globalSysmanDriverHandle = driverHandle;
        L0::Sysman::driverCount = 1;
        L0::Sysman::sysmanOnlyInit = true;
    }
    void TearDown() override {
        if (driverHandle) {
            delete driverHandle;
        }
        L0::Sysman::globalSysmanDriver = nullptr;
        L0::Sysman::globalSysmanDriverHandle = nullptr;
        L0::Sysman::driverCount = 0;
        L0::Sysman::sysmanOnlyInit = false;
    }
    L0::Sysman::SysmanDriverHandle *driverHandle;
    NEO::ExecutionEnvironment *executionEnvironment = nullptr;
    const uint32_t numRootDevices = 3u;
};

TEST_F(SysmanDriverHandleTest, givenInitializedDriverWhenZesDriverGetIsCalledThenDriverHandleCountIsObtained) {
    uint32_t count = 0;
    auto result = zesDriverGet(&count, nullptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(1U, count);
}

TEST_F(SysmanDriverHandleTest,
       givenInitializedDriverWhenZesDriverGetIsCalledWithGreaterThanCountAvailableThenCorrectCountIsReturned) {
    uint32_t count = 0;
    ze_result_t result = zesDriverGet(&count, nullptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(1U, count);

    count++;
    ze_driver_handle_t driverHandle = {};
    result = zesDriverGet(&count, &driverHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(1U, count);
    EXPECT_NE(nullptr, driverHandle);
}

TEST_F(SysmanDriverHandleTest,
       givenInitializedDriverWhenZesDriverGetIsCalledWithGreaterThanZeroCountAndNullDriverHandleThenInvalidNullPointerIsReturned) {
    uint32_t count = 0;
    ze_result_t result = zesDriverGet(&count, nullptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(1U, count);

    result = zesDriverGet(&count, nullptr);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_NULL_POINTER, result);
}

TEST_F(SysmanDriverHandleTest, givenInitializedDriverWhenZesDriverGetIsCalledThenDriverHandleIsObtained) {
    ze_result_t result = ZE_RESULT_SUCCESS;
    uint32_t count = 0;
    result = zesDriverGet(&count, nullptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(1U, count);

    ze_driver_handle_t *phDriverHandles = new ze_driver_handle_t[count];

    result = zesDriverGet(&count, phDriverHandles);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(driverHandle->toHandle(), phDriverHandles[0]);
    delete[] phDriverHandles;
}

TEST_F(SysmanDriverHandleTest, givenInitializedDriverWhenZesDriverGetIsCalledThenGlobalSysmanDriverHandleIsObtained) {
    ze_result_t result = ZE_RESULT_SUCCESS;

    uint32_t count = 1;
    zes_driver_handle_t hDriverHandle = reinterpret_cast<zes_driver_handle_t>(&hDriverHandle);

    result = zesDriverGet(&count, &hDriverHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_NE(nullptr, hDriverHandle);
    EXPECT_EQ(hDriverHandle, L0::Sysman::globalSysmanDriver);
}

TEST_F(SysmanDriverHandleTest, givenInitializedDriverWhenGetDeviceIsCalledThenOneDeviceIsObtained) {
    ze_result_t result = ZE_RESULT_SUCCESS;
    uint32_t count = 1;

    ze_device_handle_t device;
    result = driverHandle->getDevice(&count, &device);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_NE(nullptr, &device);
}

TEST_F(SysmanDriverHandleTest, whenQueryingForDevicesWithCountGreaterThanZeroAndNullDevicePointerThenNullHandleIsReturned) {
    uint32_t count = 1;
    ze_result_t result = driverHandle->getDevice(&count, nullptr);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_NULL_HANDLE, result);
}

bool verifyExtensionDefinition(std::vector<zes_driver_extension_properties_t> &extensionsReturned, uint32_t count) {
    const std::vector<std::pair<std::string, uint32_t>> supportedExtensions = {
        {ZES_DEVICE_ECC_DEFAULT_PROPERTIES_EXT_NAME, ZES_DEVICE_ECC_DEFAULT_PROPERTIES_EXT_VERSION_CURRENT},
        {ZES_POWER_LIMITS_EXT_NAME, ZES_POWER_LIMITS_EXT_VERSION_CURRENT},
        {ZES_ENGINE_ACTIVITY_EXT_NAME, ZES_ENGINE_ACTIVITY_EXT_VERSION_CURRENT},
        {ZES_RAS_GET_STATE_EXP_NAME, ZES_RAS_STATE_EXP_VERSION_CURRENT},
        {ZES_MEM_PAGE_OFFLINE_STATE_EXP_NAME, ZES_MEM_PAGE_OFFLINE_STATE_EXP_VERSION_CURRENT},
        {ZES_MEMORY_BANDWIDTH_COUNTER_BITS_EXP_PROPERTIES_NAME, ZES_MEM_BANDWIDTH_COUNTER_BITS_EXP_VERSION_CURRENT},
        {ZES_SYSMAN_DEVICE_MAPPING_EXP_NAME, ZES_SYSMAN_DEVICE_MAPPING_EXP_VERSION_CURRENT},
        {ZES_VIRTUAL_FUNCTION_MANAGEMENT_EXP_NAME, ZES_VF_MANAGEMENT_EXP_VERSION_CURRENT},
        {ZES_PCI_LINK_SPEED_DOWNGRADE_EXT_NAME, ZES_PCI_LINK_SPEED_DOWNGRADE_EXT_VERSION_CURRENT},
        {ZES_DEVICE_EXT_STATE_NAME, ZES_DEVICE_EXT_STATE_VERSION_CURRENT},
        {ZES_OEM_SERIAL_ID_EXT_NAME, ZES_OEM_SERIAL_ID_EXT_VERSION_CURRENT},
        {ZES_DEVICE_HEALTH_EXT_NAME, ZES_DEVICE_HEALTH_EXT_VERSION_CURRENT},
        {ZES_MEMORY_VENDOR_INFO_EXT_NAME, ZES_MEMORY_VENDOR_INFO_EXT_VERSION_CURRENT},
        {ZES_INFO_LOGS_EXT_NAME, ZES_INFO_LOGS_EXT_VERSION_CURRENT},
        {ZES_DEVICE_INDEX_EXT_NAME, ZES_DEVICE_INDEX_EXT_VERSION_CURRENT},
        {ZES_DEVICE_GPU_TOPOLOGY_EXT_NAME, ZES_DEVICE_GPU_TOPOLOGY_EXT_VERSION_CURRENT},
        {ZES_DEVICE_SOC_UID_EXT_NAME, ZES_DEVICE_SOC_UID_EXT_VERSION_CURRENT},
        {ZES_DEVICE_PAGE_OFFLINE_EXT_NAME, ZES_DEVICE_PAGE_OFFLINE_EXT_VERSION_CURRENT},
        {ZES_DEVICE_RAS_CPER_ON_QUERY_EXT_NAME, ZES_DEVICE_RAS_CPER_ON_QUERY_EXT_VERSION_CURRENT},
        {ZES_INTEL_DRIVER_NAME_EXP_PROPERTY_NAME, ZES_INTEL_DRIVER_NAME_EXP_PROPERTIES_VERSION_CURRENT},
        {ZES_INTEL_FREQ_THROTTLE_REASON_EXP_NAME, ZES_INTEL_FREQ_THROTTLE_REASON_EXP_VERSION_CURRENT},
        {ZES_INTEL_MEMORY_PAGE_OFFLINE_EXP_NAME, ZES_INTEL_MEMORY_PAGE_OFFLINE_EXP_VERSION_CURRENT},
        {ZES_INTEL_MEMORY_PAGE_OFFLINE_PROPERTY_EXP_NAME, ZES_INTEL_MEM_PAGE_OFFLINE_PROPERTIES_EXP_VERSION_CURRENT},
        {ZES_INTEL_PCI_LINK_SPEED_DOWNGRADE_EXP_PROPERTY_NAME, ZES_INTEL_PCI_LINK_SPEED_DOWNGRADE_EXP_PROPERTIES_VERSION_CURRENT},
        {ZES_INTEL_PCI_LINK_SPEED_DOWNGRADE_EXP_STATE_NAME, ZES_INTEL_PCI_LINK_SPEED_DOWNGRADE_EXP_STATE_VERSION_CURRENT},
        {ZES_INTEL_PCI_LINK_SPEED_UPDATE_EXP_NAME, ZES_INTEL_PCI_LINK_SPEED_UPDATE_EXP_VERSION_CURRENT},
        {ZES_INTEL_PCI_CONFIG_EXP_STATE_NAME, ZES_INTEL_PCI_CONFIG_EXP_STATE_VERSION_CURRENT},
        {ZES_INTEL_DRIVER_RESCAN_DEVICES_EXP_NAME, ZES_INTEL_DRIVER_RESCAN_DEVICES_EXP_VERSION_CURRENT},
        {ZES_INTEL_DEVICE_STATE_PENDING_ACTION_EXP_NAME, ZES_INTEL_DEVICE_STATE_PENDING_ACTION_EXP_VERSION_CURRENT},
        {ZES_INTEL_DEVICE_POWER_OFF_REASON_EXP_NAME, ZES_INTEL_DEVICE_POWER_OFF_REASON_EXP_VERSION_CURRENT},
        {ZES_INTEL_ENGINE_ACTIVITY_COLLECTION_EXP_NAME, ZES_INTEL_ENGINE_ACTIVITY_COLLECTION_EXP_VERSION_CURRENT},
        {ZES_INTEL_DEVICE_RAS_CPER_ON_QUERY_EXP_NAME, ZES_INTEL_DEVICE_RAS_CPER_ON_QUERY_EXP_VERSION_CURRENT},
        {ZES_INTEL_MEMORY_CPU_VISIBLE_EXP_STATE_NAME, ZES_INTEL_MEMORY_CPU_VISIBLE_EXP_STATE_VERSION_CURRENT},
        {ZES_INTEL_MEMORY_BANDWIDTH_SAMPLE_EXP_NAME, ZES_INTEL_MEMORY_BANDWIDTH_SAMPLE_EXP_VERSION_CURRENT},
        {ZES_INTEL_TEMP_CRITICAL_EXP_PROPERTIES_NAME, ZES_INTEL_TEMP_CRITICAL_EXP_PROPERTIES_VERSION_CURRENT}};

    for (uint32_t i = 0; i < count; i++) {
        if (extensionsReturned[i].name != supportedExtensions[i].first) {
            return false;
        }
        if (extensionsReturned[i].version != supportedExtensions[i].second) {
            return false;
        }
    }
    return true;
}

TEST_F(SysmanDriverHandleTest,
       givenInitializedDriverWhenzesDriverGetExtensionPropertiesIsCalledThenAllSupportedExtensionsAreReturned) {
    uint32_t count = 0;
    ze_result_t result = zesDriverGet(&count, nullptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(1U, count);

    ze_driver_handle_t driverHandle = {};
    result = zesDriverGet(&count, &driverHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_NE(nullptr, driverHandle);
    uint32_t pCount = 0;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDriverGetExtensionProperties(driverHandle, &pCount, nullptr));
    EXPECT_GE(pCount, 0u);
    std::vector<zes_driver_extension_properties_t> extensionsSupported(pCount);
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDriverGetExtensionProperties(driverHandle, &pCount, extensionsSupported.data()));
    EXPECT_TRUE(verifyExtensionDefinition(extensionsSupported, pCount));
}

TEST_F(SysmanDriverHandleTest,
       givenInitializedDriverWhenzesDriverGetExtensionPropertiesIsCalledWithInvalidCountThenValidSupportedExtensionsCountIsReturned) {
    uint32_t count = 0;
    ze_result_t result = zesDriverGet(&count, nullptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(1U, count);

    ze_driver_handle_t driverHandle = {};
    result = zesDriverGet(&count, &driverHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_NE(nullptr, driverHandle);
    uint32_t pCount = 0;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDriverGetExtensionProperties(driverHandle, &pCount, nullptr));
    EXPECT_GE(pCount, 0u);
    std::vector<zes_driver_extension_properties_t> extensionsSupported(pCount);
    auto actualCount = pCount; // Store the actual count
    pCount += 5;               // Intentionally increase the count to check if function adjusts it correctly
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDriverGetExtensionProperties(driverHandle, &pCount, extensionsSupported.data()));
    EXPECT_EQ(actualCount, pCount);
}

TEST_F(SysmanDriverHandleTest,
       givenInitializedDriverWhenzesDriverGetExtensionPropertiesIsCalledWithCountLessThanActualSizeThenSameNumberOfSupportedExtensionsReturned) {
    uint32_t count = 0;
    ze_result_t result = zesDriverGet(&count, nullptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(1U, count);

    ze_driver_handle_t driverHandle = {};
    result = zesDriverGet(&count, &driverHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_NE(nullptr, driverHandle);
    uint32_t pCount = 0;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDriverGetExtensionProperties(driverHandle, &pCount, nullptr));
    EXPECT_GE(pCount, 0u);
    auto actualCount = pCount; // Store the actual count

    std::vector<zes_driver_extension_properties_t> extensionsSupported(actualCount);
    pCount -= 1; // Intentionally decrease the count to check if function adjusts it correctly
    // Filled with invalid data to ensure only valid extensions are filled by driver function
    strcpy_s(extensionsSupported[pCount].name, ZES_MAX_EXTENSION_NAME, "Invalid_Extension_Name");
    extensionsSupported[pCount].version = 1234;

    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDriverGetExtensionProperties(driverHandle, &pCount, extensionsSupported.data()));
    EXPECT_EQ(actualCount - 1, pCount);
    EXPECT_TRUE(verifyExtensionDefinition(extensionsSupported, pCount));
    // Verify that the last entry remains unchanged
    EXPECT_EQ(strcmp(extensionsSupported[actualCount - 1].name, "Invalid_Extension_Name"), 0);
    EXPECT_EQ(extensionsSupported[actualCount - 1].version, static_cast<uint32_t>(1234));
}

TEST_F(SysmanDriverHandleTest,
       givenDriverWhenGetExtensionFunctionAddressIsCalledWithValidAndInvalidFunctionNamesThenCorrectResultIsReturned) {
    uint32_t count = 0;
    ze_result_t result = zesDriverGet(&count, nullptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(1U, count);

    ze_driver_handle_t driverHandle = {};
    result = zesDriverGet(&count, &driverHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_NE(nullptr, driverHandle);
    void *funPtr = nullptr;

    result = zesDriverGetExtensionFunctionAddress(driverHandle, "zexDriverImportExternalPointer", &funPtr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = zesDriverGetExtensionFunctionAddress(driverHandle, "zesIntelDevicePciLinkSpeedUpdateExp", &funPtr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = zesDriverGetExtensionFunctionAddress(driverHandle, "zesIntelDeviceMemoryGetPageOfflineStateExp", &funPtr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = zesDriverGetExtensionFunctionAddress(driverHandle, "zesIntelDeviceMemoryGetPageOfflineStateExp2", &funPtr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = zesDriverGetExtensionFunctionAddress(driverHandle, "zesIntelDriverRescanDevicesExp", &funPtr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = zesDriverGetExtensionFunctionAddress(driverHandle, "zesIntelDriverRescanDevicesExp2", &funPtr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = zesDriverGetExtensionFunctionAddress(driverHandle, "zesIntelDeviceGetPowerOffReasonExp", &funPtr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = zesDriverGetExtensionFunctionAddress(driverHandle, "zesIntelEngineStartActivityCollectionExp", &funPtr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = zesDriverGetExtensionFunctionAddress(driverHandle, "zesIntelEngineStopActivityCollectionExp", &funPtr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = zesDriverGetExtensionFunctionAddress(driverHandle, "zesIntelDeviceRasGetCperOnQueryExp", &funPtr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = zesDriverGetExtensionFunctionAddress(driverHandle, "zesIntelDeviceRasSetCperOnQueryExp", &funPtr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = zesDriverGetExtensionFunctionAddress(driverHandle, "zesIntelMemoryBandwidthSampleGetExp", &funPtr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = zesDriverGetExtensionFunctionAddress(driverHandle, "zesIntelMemoryBandwidthSampleCalculateExp", &funPtr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = zesDriverGetExtensionFunctionAddress(driverHandle, "zexDriverImportUnKnownPointer", &funPtr);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, result);
}

struct PublicSysmanDriverHandleImp : public L0::Sysman::SysmanDriverHandleImp {
    using L0::Sysman::SysmanDriverHandleImp::uuidTimestamp;
};

TEST_F(SysmanDriverHandleTest, GivenSysmanOnlyInitWhenCallingGetDriverPropertiesEntrypointThenDriverVersionAndUuidAreReturned) {
    DebugManagerStateRestore restorer;
    NEO::debugManager.flags.OverrideDriverVersion.set(-1);
    NEO::debugManager.flags.OverrideVersionBuild.set(-1);

    zes_driver_properties_t properties = {ZES_STRUCTURE_TYPE_DRIVER_PROPERTIES};
    memset(properties.uuid.id, 0xFF, sizeof(properties.uuid.id));
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDriverGetProperties(driverHandle->toHandle(), &properties));
    EXPECT_EQ(0x01030000u + static_cast<uint32_t>(NEO_VERSION_BUILD), properties.driverVersion);

    for (size_t i = sizeof(uint64_t); i < sizeof(properties.uuid.id); i++) {
        EXPECT_EQ(0u, properties.uuid.id[i]);
    }
}

TEST_F(SysmanDriverHandleTest, GivenKnownDriverVersionAndUuidTimestampWhenCallingGetDriverPropertiesEntrypointThenUuidPacksTimestampHighHalfOverDriverVersion) {
    DebugManagerStateRestore restorer;
    NEO::debugManager.flags.OverrideDriverVersion.set(0x0badf00d);

    auto pDriverHandleImp = static_cast<PublicSysmanDriverHandleImp *>(driverHandle);
    pDriverHandleImp->uuidTimestamp = 0x1122334455667788ull;

    zes_driver_properties_t properties = {ZES_STRUCTURE_TYPE_DRIVER_PROPERTIES};
    memset(properties.uuid.id, 0xFF, sizeof(properties.uuid.id));
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDriverGetProperties(driverHandle->toHandle(), &properties));
    EXPECT_EQ(0x0badf00du, properties.driverVersion);

    uint64_t reportedUniqueId = 0u;
    memcpy_s(&reportedUniqueId, sizeof(reportedUniqueId), properties.uuid.id, sizeof(reportedUniqueId));
    EXPECT_EQ(0x112233440badf00dull, reportedUniqueId);

    for (size_t i = sizeof(reportedUniqueId); i < sizeof(properties.uuid.id); i++) {
        EXPECT_EQ(0u, properties.uuid.id[i]);
    }
}

TEST_F(SysmanDriverHandleTest, GivenOverrideDriverVersionSetWhenCallingGetDriverPropertiesEntrypointThenOverriddenVersionIsReturned) {
    DebugManagerStateRestore restorer;
    NEO::debugManager.flags.OverrideDriverVersion.set(1234);

    zes_driver_properties_t properties = {ZES_STRUCTURE_TYPE_DRIVER_PROPERTIES};
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDriverGetProperties(driverHandle->toHandle(), &properties));
    EXPECT_EQ(1234u, properties.driverVersion);
}

TEST_F(SysmanDriverHandleTest, GivenOverrideVersionBuildSetWhenCallingGetDriverPropertiesEntrypointThenOverriddenBuildIsUsed) {
    DebugManagerStateRestore restorer;
    NEO::debugManager.flags.OverrideVersionBuild.set(10);
    NEO::debugManager.flags.OverrideDriverVersion.set(-1);

    zes_driver_properties_t properties = {ZES_STRUCTURE_TYPE_DRIVER_PROPERTIES};
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDriverGetProperties(driverHandle->toHandle(), &properties));
    EXPECT_EQ(0x0103000au, properties.driverVersion);
}

TEST_F(SysmanDriverHandleTest, GivenSysmanInitFromCoreWhenCallingGetDriverPropertiesEntrypointThenUnsupportedFeatureIsReturned) {
    VariableBackup<bool> sysmanInitFromCoreBackup(&L0::sysmanInitFromCore, true);

    zes_driver_properties_t properties = {ZES_STRUCTURE_TYPE_DRIVER_PROPERTIES};
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, zesDriverGetProperties(driverHandle->toHandle(), &properties));
}

TEST_F(SysmanDriverHandleTest, GivenNeitherInitFlagSetWhenCallingGetDriverPropertiesEntrypointThenUninitializedIsReturned) {
    VariableBackup<bool> sysmanInitFromCoreBackup(&L0::sysmanInitFromCore, false);
    VariableBackup<bool> sysmanOnlyInitBackup(&L0::Sysman::sysmanOnlyInit, false);

    zes_driver_properties_t properties = {ZES_STRUCTURE_TYPE_DRIVER_PROPERTIES};
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, zesDriverGetProperties(driverHandle->toHandle(), &properties));
}

TEST_F(SysmanDriverHandleTest, GivenSysmanOnlyInitWhenCallingGetApiVersionEntrypointThenExpectedVersionIsReturned) {
    zes_api_version_t version = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDriverGetApiVersion(driverHandle->toHandle(), &version));
    EXPECT_EQ(ZES_API_VERSION_1_22, version);
}

TEST_F(SysmanDriverHandleTest, GivenSysmanInitFromCoreWhenCallingGetApiVersionEntrypointThenUnsupportedFeatureIsReturned) {
    VariableBackup<bool> sysmanInitFromCoreBackup(&L0::sysmanInitFromCore, true);

    zes_api_version_t version = {};
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, zesDriverGetApiVersion(driverHandle->toHandle(), &version));
}

TEST_F(SysmanDriverHandleTest, GivenNeitherInitFlagSetWhenCallingGetApiVersionEntrypointThenUninitializedIsReturned) {
    VariableBackup<bool> sysmanInitFromCoreBackup(&L0::sysmanInitFromCore, false);
    VariableBackup<bool> sysmanOnlyInitBackup(&L0::Sysman::sysmanOnlyInit, false);

    zes_api_version_t version = {};
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, zesDriverGetApiVersion(driverHandle->toHandle(), &version));
}

TEST_F(SysmanDriverHandleTest, GivenInitializedDriverHandleWhenCallingGetUuidTimestampThenSameNonZeroTimestampIsReturned) {
    auto pDriverHandleImp = static_cast<L0::Sysman::SysmanDriverHandleImp *>(driverHandle);
    auto uuidTimestamp = pDriverHandleImp->getUuidTimestamp();
    EXPECT_NE(0u, uuidTimestamp);
    EXPECT_EQ(uuidTimestamp, pDriverHandleImp->getUuidTimestamp());
}

TEST_F(SysmanDriverHandleTest, GivenUninitializedDriverHandleWhenCallingGetUuidTimestampThenZeroIsReturned) {
    L0::Sysman::SysmanDriverHandleImp uninitializedDriverHandle;
    EXPECT_EQ(0u, uninitializedDriverHandle.getUuidTimestamp());
}

TEST(SysmanDriverInit, GivenValidSysmanImpObjectWhenCallingInitWithSysmanInitFromCoreSetAsTrueThenSysmanInitFails) {
    ScopedDefaultHwInfo scopedDefaultHwInfo(defaultSysmanTestProduct());
    L0::sysmanInitFromCore = true;
    std::unique_ptr<SysmanDriverImp> pSysmanDriverImp = std::make_unique<SysmanDriverImp>();
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, pSysmanDriverImp->driverInit(0));
    EXPECT_FALSE(L0::Sysman::sysmanOnlyInit);
    L0::sysmanInitFromCore = false;
}

TEST(SysmanDriverDeferredDiscovery, GivenImmediateInitWithoutDevicesAndNoFlagThenInitFails) {
    ScopedDefaultHwInfo scopedDefaultHwInfo(defaultSysmanTestProduct());
    // Mock no devices found
    VariableBackup<decltype(NEO::SysCalls::sysCallsRealpath)> mockRealPath(&NEO::SysCalls::sysCallsRealpath, [](const char *path, char *buf) -> char * {
        return nullptr;
    });

    MockSysmanDriver driver;
    ze_result_t result = ZE_RESULT_SUCCESS;

    // Call initialize() without experimental flag - should fail when no devices present
    driver.initialize(&result, 0);

    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, result);
    EXPECT_EQ(nullptr, L0::Sysman::globalSysmanDriverHandle);

    // Cleanup
    L0::Sysman::globalSysmanDriver = nullptr;
    L0::Sysman::globalSysmanDriverHandle = nullptr;
    L0::Sysman::driverCount = 0;
}

TEST(SysmanDriverDeferredDiscovery, GivenDeferredInitWithoutDevicesWhenDiscoveryFindsZeroDevicesThenDeviceGetFailsWithZeroDevices) {
    ScopedDefaultHwInfo scopedDefaultHwInfo(defaultSysmanTestProduct());
    // Mock no devices found during both initial and deferred discovery
    VariableBackup<decltype(NEO::SysCalls::sysCallsRealpath)> mockRealPath(&NEO::SysCalls::sysCallsRealpath, [](const char *path, char *buf) -> char * {
        return nullptr;
    });

    MockSysmanDriver driver;
    ze_result_t result = ZE_RESULT_SUCCESS;

    driver.initialize(&result, ZES_INIT_FLAG_NO_DEVICES);

    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_NE(nullptr, L0::Sysman::globalSysmanDriverHandle);
    EXPECT_EQ(1u, L0::Sysman::driverCount);

    // Verify deferred mode is active
    auto driverHandleImp = static_cast<L0::Sysman::SysmanDriverHandleImp *>(L0::Sysman::globalSysmanDriver);
    ASSERT_NE(nullptr, driverHandleImp);

    // Trigger deferred discovery by enumerating devices - should still find 0 devices
    uint32_t deviceCount = 0;
    ze_result_t deviceResult = driverHandleImp->getDevice(&deviceCount, nullptr);
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, deviceResult);
    EXPECT_EQ(0u, deviceCount);

    // Cleanup
    delete L0::Sysman::globalSysmanDriver;
    L0::Sysman::globalSysmanDriver = nullptr;
    L0::Sysman::globalSysmanDriverHandle = nullptr;
    L0::Sysman::driverCount = 0;
}

TEST(SysmanDriverDeferredDiscovery, GivenDeferredInitWithoutDevicesWhenDiscoveryFindsDevicesThenDevicesAreEnumerated) {
    ScopedDefaultHwInfo scopedDefaultHwInfo(defaultSysmanTestProduct());
    static int callCount = 0;
    callCount = 0;

    // Mock no devices initially, but devices present during deferred discovery
    VariableBackup<decltype(NEO::SysCalls::sysCallsRealpath)> mockRealPath(&NEO::SysCalls::sysCallsRealpath, [](const char *path, char *buf) -> char * {
        callCount++;
        if (callCount <= 2) { // First calls during init and survivability check
            return nullptr;   // No devices during init
        }
        // Devices present during deferred discovery
        constexpr size_t sizeofPath = sizeof("/sys/devices/pci0000:00/0000:00:02.0");
        strcpy_s(buf, sizeofPath, "/sys/devices/pci0000:00/0000:00:02.0");
        return buf;
    });

    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, [](const char *path, char *buf, size_t bufsize) -> int {
        std::string str = "../../devices/pci0000:37/0000:37:01.0/0000:38:00.0/drm/renderD128";
        std::memcpy(buf, str.c_str(), str.size());
        return static_cast<int>(str.size());
    });

    MockSysmanDriver driver;
    ze_result_t result = ZE_RESULT_SUCCESS;

    driver.initialize(&result, ZES_INIT_FLAG_NO_DEVICES);

    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_NE(nullptr, L0::Sysman::globalSysmanDriverHandle);
    EXPECT_EQ(1u, L0::Sysman::driverCount);

    auto driverHandleImp = static_cast<L0::Sysman::SysmanDriverHandleImp *>(L0::Sysman::globalSysmanDriver);
    ASSERT_NE(nullptr, driverHandleImp);

    // Trigger deferred discovery by enumerating devices - should find devices now
    uint32_t deviceCount = 0;
    ze_result_t deviceResult = driverHandleImp->getDevice(&deviceCount, nullptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, deviceResult);
    EXPECT_GT(deviceCount, 0u);

    // Cleanup
    delete L0::Sysman::globalSysmanDriver;
    L0::Sysman::globalSysmanDriver = nullptr;
    L0::Sysman::globalSysmanDriverHandle = nullptr;
    L0::Sysman::driverCount = 0;
}

// Answers nothing; it exists only so that a driver can be given a udev library handle whose release
// by the driver destructor can be observed.
class SysmanDriverUdevLibMock : public L0::Sysman::UdevLib {
  public:
    SysmanDriverUdevLibMock(uint32_t *pDestructorCallCount) : pDestructorCallCount(pDestructorCallCount) {}
    ~SysmanDriverUdevLibMock() override {
        (*pDestructorCallCount)++;
    }
    int registerEventsFromSubsystemAndGetFd(std::vector<std::string> &subsystemList) override { return -1; }
    dev_t getEventGenerationSourceDevice(void *dev) override { return 0; }
    const char *getEventType(void *dev) override { return nullptr; }
    const char *getEventPropertyValue(void *dev, const char *key) override { return nullptr; }
    void *allocateDeviceToReceiveData() override { return nullptr; }
    void dropDeviceReference(void *dev) override {}

    uint32_t *pDestructorCallCount = nullptr;
};

TEST(LinuxSysmanDriverImpCleanup, GivenUdevLibraryHandleIsHeldWhenDestroyingTheDriverThenTheHandleIsReleased) {
    uint32_t udevLibDestructorCallCount = 0;
    {
        PublicLinuxSysmanDriverImp driverImp;
        driverImp.pUdevLib = new SysmanDriverUdevLibMock(&udevLibDestructorCallCount);
        // A handle that is already held is handed back as it is, so the driver keeps owning this one.
        EXPECT_EQ(driverImp.pUdevLib, driverImp.getUdevLibHandle());
        EXPECT_EQ(0u, udevLibDestructorCallCount);
    }
    EXPECT_EQ(1u, udevLibDestructorCallCount);
}

TEST(LinuxSysmanDriverImpCleanup, GivenEventsUtilIsAlreadyReleasedWhenDestroyingTheDriverThenTheRemainingCleanupStillRuns) {
    static int closedFd = 0;
    closedFd = 0;
    VariableBackup<decltype(NEO::SysCalls::sysCallsClose)> mockClose(&NEO::SysCalls::sysCallsClose, [](int fileDescriptor) -> int {
        closedFd = fileDescriptor;
        return 0;
    });

    constexpr int mockRegisteredFd = 7;
    {
        PublicLinuxSysmanDriverImp driverImp;
        ASSERT_NE(nullptr, driverImp.pLinuxEventsUtil);
        delete driverImp.pLinuxEventsUtil;
        driverImp.pLinuxEventsUtil = nullptr;
        driverImp.registerCperTracePipeFd(mockRegisteredFd);
    }
    // The registered descriptor is closed by the last step of the destructor, so seeing it closed proves
    // the destructor ran to the end instead of releasing the already released events utility again.
    EXPECT_EQ(mockRegisteredFd, closedFd);
}

TEST(LinuxSysmanDriverImpCleanup, GivenNegativeDescriptorWhenRegisteringACperTracePipeFdThenItIsNotAddedToTheRegistry) {
    PublicLinuxSysmanDriverImp driverImp;
    driverImp.registerCperTracePipeFd(-1);
    EXPECT_TRUE(driverImp.getCperTracePipeFds().empty());
    EXPECT_EQ(-1, driverImp.getCperTracePipeFd());
}

TEST(LinuxSysmanDriverImpCleanup, GivenRecordIsRetainedWhenTheTracePipeDescriptorIsUnregisteredThenNothingIsReportedAsRetained) {
    constexpr int mockRegisteredFd = 7;
    PublicLinuxSysmanDriverImp driverImp;
    driverImp.registerCperTracePipeFd(mockRegisteredFd);
    driverImp.setCperRecordRetained(mockRegisteredFd, true);
    EXPECT_TRUE(driverImp.hasCperRecordRetained());
    driverImp.unregisterCperTracePipeFd(mockRegisteredFd);
    EXPECT_FALSE(driverImp.hasCperRecordRetained());
}

TEST(LinuxSysmanDriverImpCleanup, GivenTracePipeDescriptorAlreadyMarkedRetainedWhenMarkingItRetainedAgainThenOneClearingCallStillDropsTheRetainedState) {
    constexpr int mockRegisteredFd = 7;
    PublicLinuxSysmanDriverImp driverImp;
    driverImp.registerCperTracePipeFd(mockRegisteredFd);

    driverImp.setCperRecordRetained(mockRegisteredFd, true);
    driverImp.setCperRecordRetained(mockRegisteredFd, true);
    ASSERT_TRUE(driverImp.hasCperRecordRetained());

    driverImp.setCperRecordRetained(mockRegisteredFd, false);
    EXPECT_FALSE(driverImp.hasCperRecordRetained());

    driverImp.unregisterCperTracePipeFd(mockRegisteredFd);
}

} // namespace ult
} // namespace Sysman
} // namespace L0
