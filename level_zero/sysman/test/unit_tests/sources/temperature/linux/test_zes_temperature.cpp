/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/common/helpers/default_hw_info.h"
#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/os_interface/linux/sys_calls_linux_ult.h"
#include "shared/test/common/test_macros/hw_test.h"

#include "level_zero/sysman/test/unit_tests/common/sysman_platform_fixture.h"
#include "level_zero/sysman/test/unit_tests/common/sysman_platform_param_fixture.h"
#include "level_zero/sysman/test/unit_tests/sources/linux/mock_sysman_fixture.h"
#include "level_zero/sysman/test/unit_tests/sources/temperature/linux/mock_sysfs_temperature.h"
#include "level_zero/zes_intel_gpu_sysman.h"

#include <algorithm>

namespace L0 {
namespace Sysman {
namespace ult {

constexpr uint32_t handleComponentCountForTwoTileDevices = 6u;
constexpr uint32_t handleComponentCountForSingleTileDevice = 3u;
constexpr uint32_t handleComponentCountForNoSubDevices = 2u;
constexpr uint32_t invalidMaxTemperature = 125;
constexpr uint32_t invalidMinTemperature = 10;
constexpr double expectedMemoryTemperature = 39.0;
constexpr double expectedGpuTemperature = 45.0;
constexpr double expectedPackageEmergencyTemperature = 125.0;
constexpr double expectedMemoryEmergencyTemperature = 111.0;
constexpr double expectedPackageCriticalTemperature = 100.0;
constexpr double expectedMemoryCriticalTemperature = 105.0;
constexpr double unsetCriticalTemperature = -1.0;

class SysmanMultiDeviceTemperatureFixture : public SysmanMultiDeviceFixture {
  protected:
    L0::Sysman::SysmanDevice *device = nullptr;
    void SetUp() override {
        SysmanMultiDeviceFixture::SetUp();
        device = pSysmanDevice;
        pSysmanDeviceImp->pTempHandleContext->handleList.clear();
    }
    void TearDown() override {
        SysmanMultiDeviceFixture::TearDown();
    }

    std::vector<zes_temp_handle_t> getTempHandles(uint32_t count) {
        std::vector<zes_temp_handle_t> handles(count, nullptr);
        EXPECT_EQ(zesDeviceEnumTemperatureSensors(device->toHandle(), &count, handles.data()), ZE_RESULT_SUCCESS);
        return handles;
    }
};

static int mockReadLinkMultiTelemetryNodesSuccess(const char *path, char *buf, size_t bufsize) {

    std::map<std::string, std::string> fileNameLinkMap = {
        {sysfsPathTelem1, realPathTelem1},
        {sysfsPathTelem2, realPathTelem2},
        {sysfsPathTelem3, realPathTelem3},
        {sysfsPathTelem4, realPathTelem4},
        {sysfsPathTelem5, realPathTelem5},
        {sysfsPathTelem6, realPathTelem6},
    };
    auto it = fileNameLinkMap.find(std::string(path));
    if (it != fileNameLinkMap.end()) {
        std::memcpy(buf, it->second.c_str(), it->second.size());
        return static_cast<int>(it->second.size());
    }
    return -1;
}

static int mockReadLinkSingleTelemetryNodesSuccess(const char *path, char *buf, size_t bufsize) {

    std::map<std::string, std::string> fileNameLinkMap = {
        {sysfsPathTelem1, realPathTelem1},
    };
    auto it = fileNameLinkMap.find(std::string(path));
    if (it != fileNameLinkMap.end()) {
        std::memcpy(buf, it->second.c_str(), it->second.size());
        return static_cast<int>(it->second.size());
    }
    return -1;
}

static int mockOpenSuccess(const char *pathname, int flags) {

    int returnValue = -1;
    std::string strPathName(pathname);
    if (strPathName == telem1OffsetFileName || strPathName == telem2OffsetFileName || strPathName == telem3OffsetFileName || strPathName == telem5OffsetFileName || strPathName == telem6OffsetFileName) {
        returnValue = 4;
    } else if (strPathName == telem1GuidFileName || strPathName == telem2GuidFileName || strPathName == telem3GuidFileName || strPathName == telem5GuidFileName || strPathName == telem6GuidFileName) {
        returnValue = 5;
    } else if (strPathName == telem1TelemFileName || strPathName == telem2TelemFileName || strPathName == telem3TelemFileName || strPathName == telem5TelemFileName || strPathName == telem6TelemFileName) {
        returnValue = 6;
    }
    return returnValue;
}

static ssize_t mockReadSuccessPvc(int fd, void *buf, size_t count, off_t offset) {
    std::ostringstream oStream;
    uint32_t val = 0;
    if (fd == 4) {
        memcpy(buf, &val, count);
        return count;
    } else if (fd == 5) {
        oStream << "0xb15a0ede";
    } else if (fd == 6) {
        if (offset == offsetTileMaxTemperature) {
            val = tileMaxTemperature;
        } else if (offset == offsetGtMaxTemperature) {
            val = gtMaxTemperature;
        } else if (offset == offsetHbm0MaxDeviceTemperature) {
            val = memory0MaxTemperature;
        } else if (offset == offsetHbm1MaxDeviceTemperature) {
            val = memory1MaxTemperature;
        } else if (offset == offsetHbm2MaxDeviceTemperature) {
            val = memory2MaxTemperature;
        } else if (offset == offsetHbm3MaxDeviceTemperature) {
            val = memory3MaxTemperature;
        }
        memcpy(buf, &val, count);
        return count;
    } else {
        oStream << "-1";
    }
    std::string value = oStream.str();
    memcpy(buf, value.data(), count);
    return count;
}

static ssize_t mockReadSuccessDg1(int fd, void *buf, size_t count, off_t offset) {
    std::ostringstream oStream;
    uint32_t intVal = 0;
    uint64_t longVal = 0;
    if (fd == 4) {
        memcpy(buf, &intVal, count);
        return count;
    } else if (fd == 5) {
        oStream << "0x490e";
    } else if (fd == 6) {
        if (offset == offsetComputeTemperatures) {
            for (uint8_t i = 0; i < sizeof(uint32_t); i++) {
                intVal |= (uint32_t)tempArrForNoSubDevices[(computeTempIndex) + i] << (i * 8);
            }
            memcpy(buf, &intVal, sizeof(intVal));
            return sizeof(intVal);
        } else if (offset == offsetCoreTemperatures) {
            for (uint8_t i = 0; i < sizeof(uint32_t); i++) {
                intVal |= (uint32_t)tempArrForNoSubDevices[(coreTempIndex) + i] << (i * 8);
            }
            memcpy(buf, &intVal, sizeof(intVal));
            return sizeof(intVal);
        } else if (offset == offsetSocTemperatures1) {
            for (uint8_t i = 0; i < sizeof(uint64_t); i++) {
                longVal |= (uint64_t)tempArrForNoSubDevices[(socTempIndex) + i] << (i * 8);
            }
            memcpy(buf, &longVal, sizeof(longVal));
            return sizeof(longVal);
        }
    } else {
        oStream << "-1";
    }
    std::string value = oStream.str();
    memcpy(buf, value.data(), count);
    return count;
}

static ssize_t mockReadSuccessDg2(int fd, void *buf, size_t count, off_t offset) {
    std::ostringstream oStream;
    uint64_t val = 0;
    if (fd == 4) {
        memcpy(buf, &val, count);
        return count;
    } else if (fd == 5) {
        oStream << "0x4f9502";
    } else if (fd == 6) {
        if (offset == offsetSocTemperatures2) {
            for (uint8_t i = 0; i < sizeof(uint64_t); i++) {
                val |= (uint64_t)tempArrForNoSubDevices[(socTempIndex) + i] << (i * 8);
            }
        }
        memcpy(buf, &val, sizeof(val));
        return sizeof(val);
    } else {
        oStream << "-1";
    }
    std::string value = oStream.str();
    memcpy(buf, value.data(), count);
    return count;
}

inline static int mockStatSuccess(const std::string &filePath, struct stat *statbuf) noexcept {
    statbuf->st_mode = S_IWUSR | S_IRUSR | S_IFREG;
    return 0;
}

using SysmanMultiDeviceTemperatureFixturePvc = SysmanPlatformFixture<SysmanMultiDeviceTemperatureFixture, IGFX_PVC>;

TEST_F(SysmanMultiDeviceTemperatureFixturePvc, GivenComponentCountZeroWhenCallingZesSysmanTemperatureGetThenZeroCountIsReturnedAndVerifySysmanTemperatureGetCallSucceeds) {

    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkMultiTelemetryNodesSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, &mockReadSuccessPvc);
    VariableBackup<decltype(NEO::SysCalls::sysCallsStat)> mockStat(&NEO::SysCalls::sysCallsStat, &mockStatSuccess);
    VariableBackup<bool> allowFakeDevicePathBackup(&NEO::SysCalls::allowFakeDevicePath, true);

    uint32_t count = 0;
    ze_result_t result = zesDeviceEnumTemperatureSensors(device->toHandle(), &count, NULL);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(count, handleComponentCountForTwoTileDevices);

    uint32_t testcount = count + 1;
    result = zesDeviceEnumTemperatureSensors(device->toHandle(), &testcount, NULL);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(testcount, handleComponentCountForTwoTileDevices);

    count = 0;
    std::vector<zes_temp_handle_t> handles(count, nullptr);
    EXPECT_EQ(zesDeviceEnumTemperatureSensors(device->toHandle(), &count, handles.data()), ZE_RESULT_SUCCESS);
    EXPECT_EQ(count, handleComponentCountForTwoTileDevices);
}

TEST_F(SysmanMultiDeviceTemperatureFixturePvc, GivenValidTempHandleWhenGettingTemperatureThenValidTemperatureReadingsRetrieved) {

    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkMultiTelemetryNodesSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, &mockReadSuccessPvc);
    VariableBackup<decltype(NEO::SysCalls::sysCallsStat)> mockStat(&NEO::SysCalls::sysCallsStat, &mockStatSuccess);
    VariableBackup<bool> allowFakeDevicePathBackup(&NEO::SysCalls::allowFakeDevicePath, true);

    auto handles = getTempHandles(handleComponentCountForTwoTileDevices);
    for (auto handle : handles) {
        ASSERT_NE(nullptr, handle);
        zes_temp_properties_t properties = {};
        EXPECT_EQ(ZE_RESULT_SUCCESS, zesTemperatureGetProperties(handle, &properties));
        double temperature;
        if (properties.type == ZES_TEMP_SENSORS_GLOBAL) {
            ASSERT_EQ(ZE_RESULT_SUCCESS, zesTemperatureGetState(handle, &temperature));
            EXPECT_EQ(temperature, static_cast<double>(tileMaxTemperature));
        }
        if (properties.type == ZES_TEMP_SENSORS_GPU) {
            ASSERT_EQ(ZE_RESULT_SUCCESS, zesTemperatureGetState(handle, &temperature));
            EXPECT_EQ(temperature, static_cast<double>(gtMaxTemperature));
        }
        if (properties.type == ZES_TEMP_SENSORS_MEMORY) {
            ASSERT_EQ(ZE_RESULT_SUCCESS, zesTemperatureGetState(handle, &temperature));
            EXPECT_EQ(temperature, static_cast<double>(std::max({memory0MaxTemperature, memory1MaxTemperature, memory2MaxTemperature, memory3MaxTemperature})));
        }
    }
}

TEST_F(SysmanMultiDeviceTemperatureFixturePvc, GivenValidTempHandleWhenGettingTemperatureConfigThenUnsupportedIsReturned) {

    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkMultiTelemetryNodesSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, &mockReadSuccessPvc);
    VariableBackup<decltype(NEO::SysCalls::sysCallsStat)> mockStat(&NEO::SysCalls::sysCallsStat, &mockStatSuccess);
    VariableBackup<bool> allowFakeDevicePathBackup(&NEO::SysCalls::allowFakeDevicePath, true);

    auto handles = getTempHandles(handleComponentCountForTwoTileDevices);
    for (auto handle : handles) {
        ASSERT_NE(nullptr, handle);
        zes_temp_config_t config = {};
        EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, zesTemperatureGetConfig(handle, &config));
    }
}

TEST_F(SysmanMultiDeviceTemperatureFixturePvc, GivenValidTempHandleWhenSettingTemperatureConfigThenUnsupportedIsReturned) {

    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkMultiTelemetryNodesSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, &mockReadSuccessPvc);
    VariableBackup<decltype(NEO::SysCalls::sysCallsStat)> mockStat(&NEO::SysCalls::sysCallsStat, &mockStatSuccess);
    VariableBackup<bool> allowFakeDevicePathBackup(&NEO::SysCalls::allowFakeDevicePath, true);

    auto handles = getTempHandles(handleComponentCountForTwoTileDevices);
    for (auto handle : handles) {
        ASSERT_NE(nullptr, handle);
        zes_temp_config_t config = {};
        EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, zesTemperatureSetConfig(handle, &config));
    }
}

class SysmanDeviceTemperatureFixture : public SysmanDeviceFixture {
  protected:
    L0::Sysman::SysmanDevice *device = nullptr;
    MockTemperatureFsAccess *pFsAccess = nullptr;
    MockTemperatureProcfsAccess *pProcfsAccess = nullptr;
    MockTemperatureSysfsAccess *pSysfsAccess = nullptr;
    SysmanKmdInterface *pSysmanKmdInterface = nullptr;

    void SetUp() override {
        SysmanDeviceFixture::SetUp();
        device = pSysmanDevice;
    }
    void TearDown() override {
        SysmanDeviceFixture::TearDown();
    }

    std::vector<zes_temp_handle_t> getTempHandles(uint32_t count) {
        std::vector<zes_temp_handle_t> handles(count, nullptr);
        EXPECT_EQ(zesDeviceEnumTemperatureSensors(device->toHandle(), &count, handles.data()), ZE_RESULT_SUCCESS);
        return handles;
    }

    void setUpHwmonKmdInterfaceXe() {
        pFsAccess = new MockTemperatureFsAccess();
        pProcfsAccess = new MockTemperatureProcfsAccess();
        pSysfsAccess = new MockTemperatureSysfsAccess();
        auto pMockSysmanKmdInterface = new MockSysmanKmdInterfaceXe(pLinuxSysmanImp->getSysmanProductHelper());
        pMockSysmanKmdInterface->pFsAccess.reset(pFsAccess);
        pMockSysmanKmdInterface->pProcfsAccess.reset(pProcfsAccess);
        pMockSysmanKmdInterface->pSysfsAccess.reset(pSysfsAccess);
        pSysmanKmdInterface = pMockSysmanKmdInterface;
        pLinuxSysmanImp->pSysmanKmdInterface.reset(pSysmanKmdInterface);
        pLinuxSysmanImp->pFsAccess = pSysmanKmdInterface->getFsAccess();
        pLinuxSysmanImp->pProcfsAccess = pSysmanKmdInterface->getProcFsAccess();
        pLinuxSysmanImp->pSysfsAccess = pSysmanKmdInterface->getSysFsAccess();
    }

    double getCriticalTemperature(zes_temp_sensors_t sensorType) {
        TemperatureImp temperatureImp(pOsSysman, false, 0u, sensorType, 0u);
        zes_intel_temp_critical_exp_properties_t criticalProperties = {ZES_INTEL_STRUCTURE_TYPE_TEMP_CRITICAL_EXP_PROPERTIES, nullptr, unsetCriticalTemperature};
        zes_temp_properties_t properties = {ZES_STRUCTURE_TYPE_TEMP_PROPERTIES, &criticalProperties};
        EXPECT_EQ(ZE_RESULT_SUCCESS, temperatureImp.temperatureGetProperties(&properties));
        return criticalProperties.criticalTemperature;
    }

    void setUpHwmonKmdInterfaceI915Upstream() {
        pFsAccess = new MockTemperatureFsAccess();
        pProcfsAccess = new MockTemperatureProcfsAccess();
        pSysfsAccess = new MockTemperatureSysfsAccess();
        pFsAccess->hwmonName0 = "i915";
        auto pMockSysmanKmdInterface = new MockSysmanKmdInterfaceUpstream(pLinuxSysmanImp->getSysmanProductHelper());
        pMockSysmanKmdInterface->pFsAccess.reset(pFsAccess);
        pMockSysmanKmdInterface->pProcfsAccess.reset(pProcfsAccess);
        pMockSysmanKmdInterface->pSysfsAccess.reset(pSysfsAccess);
        pSysmanKmdInterface = pMockSysmanKmdInterface;
        pLinuxSysmanImp->pSysmanKmdInterface.reset(pSysmanKmdInterface);
        pLinuxSysmanImp->pFsAccess = pSysmanKmdInterface->getFsAccess();
        pLinuxSysmanImp->pProcfsAccess = pSysmanKmdInterface->getProcFsAccess();
        pLinuxSysmanImp->pSysfsAccess = pSysmanKmdInterface->getSysFsAccess();
    }
};

TEST_F(SysmanDeviceTemperatureFixture, GivenHwmonTemp2EmergencyFileWhenGettingPropertiesThenMaxTemperatureIsReadFromSysfs) {
    setUpHwmonKmdInterfaceXe();

    PublicLinuxTemperatureImp temperatureImp(pOsSysman, false, 0u, 0u);
    temperatureImp.setSensorType(ZES_TEMP_SENSORS_GPU);

    zes_temp_properties_t properties = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, temperatureImp.getProperties(&properties));
    EXPECT_EQ(ZES_TEMP_SENSORS_GPU, properties.type);
    EXPECT_FALSE(properties.onSubdevice);
    EXPECT_EQ(0u, properties.subdeviceId);
    EXPECT_DOUBLE_EQ(expectedPackageEmergencyTemperature, properties.maxTemperature);
}

TEST_F(SysmanDeviceTemperatureFixture, GivenSubdeviceHandleWhenGettingPropertiesThenSubdeviceMetadataAndMaxTemperatureAreReturned) {
    setUpHwmonKmdInterfaceXe();
    pFsAccess->temp3EmergencyExists = true;

    PublicLinuxTemperatureImp temperatureImp(pOsSysman, true, 1u, 0u);
    temperatureImp.setSensorType(ZES_TEMP_SENSORS_MEMORY);

    zes_temp_properties_t properties = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, temperatureImp.getProperties(&properties));
    EXPECT_EQ(ZES_TEMP_SENSORS_MEMORY, properties.type);
    EXPECT_TRUE(properties.onSubdevice);
    EXPECT_EQ(1u, properties.subdeviceId);
    EXPECT_DOUBLE_EQ(expectedMemoryEmergencyTemperature, properties.maxTemperature);
}

TEST_F(SysmanDeviceTemperatureFixture, GivenHwmonScanFailureWhenGettingPropertiesThenDefaultMaxTemperatureIsReturned) {
    setUpHwmonKmdInterfaceXe();
    pFsAccess->scanResult = ZE_RESULT_ERROR_NOT_AVAILABLE;

    PublicLinuxTemperatureImp temperatureImp(pOsSysman, false, 0u, 0u);
    temperatureImp.setSensorType(ZES_TEMP_SENSORS_GPU);

    zes_temp_properties_t properties = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, temperatureImp.getProperties(&properties));
    EXPECT_DOUBLE_EQ(defaultMaxTemperature, properties.maxTemperature);
}

TEST_F(SysmanDeviceTemperatureFixture, GivenHwmonNameReadFailureAndNoMatchingHwmonWhenGettingPropertiesThenDefaultMaxTemperatureIsReturned) {
    setUpHwmonKmdInterfaceXe();
    pFsAccess->directoryEntries = {"hwmon0", "hwmon1"};
    pFsAccess->hwmonNameReadResult0 = ZE_RESULT_ERROR_NOT_AVAILABLE;
    pFsAccess->hwmonNameReadResult1 = ZE_RESULT_SUCCESS;
    pFsAccess->hwmonName1 = "not_xe";

    PublicLinuxTemperatureImp temperatureImp(pOsSysman, false, 0u, 0u);
    temperatureImp.setSensorType(ZES_TEMP_SENSORS_GPU);

    zes_temp_properties_t properties = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, temperatureImp.getProperties(&properties));
    EXPECT_DOUBLE_EQ(defaultMaxTemperature, properties.maxTemperature);
}

TEST_F(SysmanDeviceTemperatureFixture, GivenTemp2EmergencyNodeMissingWhenGettingPropertiesThenDefaultMaxTemperatureIsReturned) {
    setUpHwmonKmdInterfaceXe();
    pFsAccess->temp2EmergencyExists = false;

    PublicLinuxTemperatureImp temperatureImp(pOsSysman, false, 0u, 0u);
    temperatureImp.setSensorType(ZES_TEMP_SENSORS_GPU);

    zes_temp_properties_t properties = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, temperatureImp.getProperties(&properties));
    EXPECT_DOUBLE_EQ(defaultMaxTemperature, properties.maxTemperature);
}

TEST_F(SysmanDeviceTemperatureFixture, GivenTemp2EmergencyReadFailureWhenGettingPropertiesThenDefaultMaxTemperatureIsReturned) {
    setUpHwmonKmdInterfaceXe();
    pFsAccess->temp2EmergencyReadResult = ZE_RESULT_ERROR_NOT_AVAILABLE;

    PublicLinuxTemperatureImp temperatureImp(pOsSysman, false, 0u, 0u);
    temperatureImp.setSensorType(ZES_TEMP_SENSORS_GPU);

    zes_temp_properties_t properties = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, temperatureImp.getProperties(&properties));
    EXPECT_DOUBLE_EQ(defaultMaxTemperature, properties.maxTemperature);
}

TEST_F(SysmanDeviceTemperatureFixture, GivenTemp3EmergencyNodeWhenGettingMemorySensorPropertiesThenMaxTemperatureIsReadFromMemoryChannel) {
    setUpHwmonKmdInterfaceXe();
    pFsAccess->temp3EmergencyExists = true;

    PublicLinuxTemperatureImp temperatureImp(pOsSysman, false, 0u, 0u);
    temperatureImp.setSensorType(ZES_TEMP_SENSORS_MEMORY);

    zes_temp_properties_t properties = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, temperatureImp.getProperties(&properties));
    EXPECT_EQ(ZES_TEMP_SENSORS_MEMORY, properties.type);
    EXPECT_DOUBLE_EQ(expectedMemoryEmergencyTemperature, properties.maxTemperature);
}

TEST_F(SysmanDeviceTemperatureFixture, GivenTemp3EmergencyNodeMissingWhenGettingMemorySensorPropertiesThenDefaultMaxTemperatureIsReturned) {
    setUpHwmonKmdInterfaceXe();
    pFsAccess->temp3EmergencyExists = false;

    PublicLinuxTemperatureImp temperatureImp(pOsSysman, false, 0u, 0u);
    temperatureImp.setSensorType(ZES_TEMP_SENSORS_MEMORY);

    zes_temp_properties_t properties = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, temperatureImp.getProperties(&properties));
    EXPECT_DOUBLE_EQ(defaultMaxTemperature, properties.maxTemperature);
}

TEST_F(SysmanDeviceTemperatureFixture, GivenTemp2EmergencyNodeMissingWhenGettingMemorySensorPropertiesThenMaxTemperatureIsStillReadFromTemp3Emergency) {
    setUpHwmonKmdInterfaceXe();
    pFsAccess->temp2EmergencyExists = false;
    pFsAccess->temp3EmergencyExists = true;

    PublicLinuxTemperatureImp temperatureImp(pOsSysman, false, 0u, 0u);
    temperatureImp.setSensorType(ZES_TEMP_SENSORS_MEMORY);

    zes_temp_properties_t properties = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, temperatureImp.getProperties(&properties));
    EXPECT_DOUBLE_EQ(expectedMemoryEmergencyTemperature, properties.maxTemperature);
}

TEST_F(SysmanDeviceTemperatureFixture, GivenTemp3EmergencyReadFailureWhenGettingMemorySensorPropertiesThenDefaultMaxTemperatureIsReturned) {
    setUpHwmonKmdInterfaceXe();
    pFsAccess->temp3EmergencyExists = true;
    pFsAccess->temp3EmergencyReadResult = ZE_RESULT_ERROR_NOT_AVAILABLE;

    PublicLinuxTemperatureImp temperatureImp(pOsSysman, false, 0u, 0u);
    temperatureImp.setSensorType(ZES_TEMP_SENSORS_MEMORY);

    zes_temp_properties_t properties = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, temperatureImp.getProperties(&properties));
    EXPECT_DOUBLE_EQ(defaultMaxTemperature, properties.maxTemperature);
}

TEST_F(SysmanDeviceTemperatureFixture, GivenMemoryChannelNodeWhenGettingPropertiesForNonMemorySensorsThenPackageMaxTemperatureIsReturned) {
    setUpHwmonKmdInterfaceXe();
    pFsAccess->temp3EmergencyExists = true;

    const std::vector<zes_temp_sensors_t> nonMemorySensorTypes = {ZES_TEMP_SENSORS_GLOBAL, ZES_TEMP_SENSORS_GPU, ZES_TEMP_SENSORS_VOLTAGE_REGULATOR,
                                                                  ZES_TEMP_SENSORS_GPU_BOARD, ZES_TEMP_SENSORS_VOLTAGE_REGULATOR_SINGLE,
                                                                  ZES_TEMP_SENSORS_GPU_BOARD_SINGLE, ZES_TEMP_SENSORS_COMPOSITE};
    for (const auto sensorType : nonMemorySensorTypes) {
        PublicLinuxTemperatureImp temperatureImp(pOsSysman, false, 0u, 0u);
        temperatureImp.setSensorType(sensorType);

        zes_temp_properties_t properties = {};
        EXPECT_EQ(ZE_RESULT_SUCCESS, temperatureImp.getProperties(&properties));
        EXPECT_EQ(sensorType, properties.type);
        EXPECT_DOUBLE_EQ(expectedPackageEmergencyTemperature, properties.maxTemperature);
    }
}

using SysmanDeviceTemperatureFixtureBmgOrCri = SysmanPlatformParamFixture<SysmanDeviceTemperatureFixture>;
SYSMAN_INSTANTIATE_FOR_PRODUCTS(SysmanDeviceTemperatureFixtureBmgOrCri, IsBmgOrCri);

TEST_P(SysmanDeviceTemperatureFixtureBmgOrCri, GivenTemp3EmergencyNodeWhenQueryingTemperaturePropertiesThroughApiThenMemorySensorReportsVramEmergencyTemperature) {
    setUpHwmonKmdInterfaceXe();
    pFsAccess->memoryTemperatureExists = true;
    pFsAccess->temp3EmergencyExists = true;

    uint32_t count = 0;
    ASSERT_EQ(ZE_RESULT_SUCCESS, zesDeviceEnumTemperatureSensors(device->toHandle(), &count, nullptr));
    ASSERT_GT(count, 0u);
    std::vector<zes_temp_handle_t> handles(count, nullptr);
    ASSERT_EQ(ZE_RESULT_SUCCESS, zesDeviceEnumTemperatureSensors(device->toHandle(), &count, handles.data()));

    bool memorySensorFound = false;
    for (auto handle : handles) {
        ASSERT_NE(nullptr, handle);
        zes_temp_properties_t properties = {};
        ASSERT_EQ(ZE_RESULT_SUCCESS, zesTemperatureGetProperties(handle, &properties));
        if (properties.type == ZES_TEMP_SENSORS_MEMORY) {
            memorySensorFound = true;
            EXPECT_DOUBLE_EQ(expectedMemoryEmergencyTemperature, properties.maxTemperature);
        } else {
            EXPECT_DOUBLE_EQ(expectedPackageEmergencyTemperature, properties.maxTemperature);
        }
    }
    EXPECT_TRUE(memorySensorFound);
}

TEST_F(SysmanDeviceTemperatureFixture, GivenTemp3EmergencyNodeAppearingAfterReInitWhenGettingMemorySensorPropertiesThenMemoryChannelMaxTemperatureIsReturned) {
    setUpHwmonKmdInterfaceXe();

    PublicLinuxTemperatureImp temperatureImp(pOsSysman, false, 0u, 0u);
    temperatureImp.setSensorType(ZES_TEMP_SENSORS_MEMORY);

    zes_temp_properties_t properties = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, temperatureImp.getProperties(&properties));
    EXPECT_DOUBLE_EQ(defaultMaxTemperature, properties.maxTemperature);

    pFsAccess->temp3EmergencyExists = true;
    temperatureImp.reInit();

    EXPECT_EQ(ZE_RESULT_SUCCESS, temperatureImp.getProperties(&properties));
    EXPECT_DOUBLE_EQ(expectedMemoryEmergencyTemperature, properties.maxTemperature);
}

TEST_F(SysmanDeviceTemperatureFixture, GivenXeTemperatureNodeMappingsWhenGettingCriticalPropertiesThenCriticalTemperatureIsReturned) {
    setUpHwmonKmdInterfaceXe();

    EXPECT_DOUBLE_EQ(expectedPackageCriticalTemperature, getCriticalTemperature(ZES_TEMP_SENSORS_GPU));
    EXPECT_DOUBLE_EQ(expectedMemoryCriticalTemperature, getCriticalTemperature(ZES_TEMP_SENSORS_MEMORY));
}

TEST_F(SysmanDeviceTemperatureFixture, GivenUnsupportedSensorTypeWhenGettingCriticalPropertiesThenZeroIsReturned) {
    setUpHwmonKmdInterfaceXe();

    const std::vector<zes_temp_sensors_t> unsupportedSensorTypes = {ZES_TEMP_SENSORS_GLOBAL, ZES_TEMP_SENSORS_VOLTAGE_REGULATOR,
                                                                    ZES_TEMP_SENSORS_GPU_BOARD, ZES_TEMP_SENSORS_VOLTAGE_REGULATOR_SINGLE,
                                                                    ZES_TEMP_SENSORS_GPU_BOARD_SINGLE, ZES_TEMP_SENSORS_COMPOSITE};
    for (const auto sensorType : unsupportedSensorTypes) {
        EXPECT_DOUBLE_EQ(0.0, getCriticalTemperature(sensorType));
    }
}

TEST_F(SysmanDeviceTemperatureFixture, GivenCriticalTemperatureNodeMissingWhenGettingCriticalPropertiesThenZeroIsReturned) {
    setUpHwmonKmdInterfaceXe();
    pFsAccess->temp2CriticalExists = false;
    pFsAccess->temp3CriticalExists = false;

    EXPECT_DOUBLE_EQ(0.0, getCriticalTemperature(ZES_TEMP_SENSORS_GPU));
    EXPECT_DOUBLE_EQ(0.0, getCriticalTemperature(ZES_TEMP_SENSORS_MEMORY));
}

TEST_F(SysmanDeviceTemperatureFixture, GivenCriticalTemperatureReadFailureWhenGettingCriticalPropertiesThenZeroIsReturned) {
    setUpHwmonKmdInterfaceXe();
    pFsAccess->temp2CriticalReadResult = ZE_RESULT_ERROR_NOT_AVAILABLE;
    pFsAccess->temp3CriticalReadResult = ZE_RESULT_ERROR_NOT_AVAILABLE;

    EXPECT_DOUBLE_EQ(0.0, getCriticalTemperature(ZES_TEMP_SENSORS_GPU));
    EXPECT_DOUBLE_EQ(0.0, getCriticalTemperature(ZES_TEMP_SENSORS_MEMORY));
}

TEST_F(SysmanDeviceTemperatureFixture, GivenI915KmdInterfaceWhenGettingCriticalPropertiesThenZeroIsReturnedWithoutDirectoryLookup) {
    setUpHwmonKmdInterfaceI915Upstream();

    EXPECT_DOUBLE_EQ(0.0, getCriticalTemperature(ZES_TEMP_SENSORS_GPU));
    EXPECT_DOUBLE_EQ(0.0, getCriticalTemperature(ZES_TEMP_SENSORS_MEMORY));
    EXPECT_EQ(0u, pFsAccess->listDirectoryCalled);
}

TEST_F(SysmanDeviceTemperatureFixture, GivenCriticalTemperatureNodeAppearingAfterReInitWhenGettingCriticalPropertiesThenCriticalTemperatureIsReturned) {
    setUpHwmonKmdInterfaceXe();
    pFsAccess->temp2CriticalExists = false;

    TemperatureImp temperatureImp(pOsSysman, false, 0u, ZES_TEMP_SENSORS_GPU, 0u);
    zes_intel_temp_critical_exp_properties_t criticalProperties = {ZES_INTEL_STRUCTURE_TYPE_TEMP_CRITICAL_EXP_PROPERTIES, nullptr, unsetCriticalTemperature};
    zes_temp_properties_t properties = {ZES_STRUCTURE_TYPE_TEMP_PROPERTIES, &criticalProperties};
    EXPECT_EQ(ZE_RESULT_SUCCESS, temperatureImp.temperatureGetProperties(&properties));
    EXPECT_DOUBLE_EQ(0.0, criticalProperties.criticalTemperature);

    pFsAccess->temp2CriticalExists = true;
    temperatureImp.reInit();

    EXPECT_EQ(ZE_RESULT_SUCCESS, temperatureImp.temperatureGetProperties(&properties));
    EXPECT_DOUBLE_EQ(expectedPackageCriticalTemperature, criticalProperties.criticalTemperature);
}

TEST_F(SysmanDeviceTemperatureFixture, GivenCriticalPropertiesInPNextWhenGettingPropertiesThenStypeAndPNextArePreserved) {
    setUpHwmonKmdInterfaceXe();

    TemperatureImp temperatureImp(pOsSysman, false, 0u, ZES_TEMP_SENSORS_MEMORY, 0u);
    zes_intel_temp_critical_exp_properties_t criticalProperties = {ZES_INTEL_STRUCTURE_TYPE_TEMP_CRITICAL_EXP_PROPERTIES, nullptr, unsetCriticalTemperature};
    zes_temp_properties_t properties = {ZES_STRUCTURE_TYPE_TEMP_PROPERTIES, &criticalProperties};

    EXPECT_EQ(ZE_RESULT_SUCCESS, temperatureImp.temperatureGetProperties(&properties));
    EXPECT_EQ(ZES_STRUCTURE_TYPE_TEMP_PROPERTIES, properties.stype);
    EXPECT_EQ(&criticalProperties, properties.pNext);
    EXPECT_DOUBLE_EQ(expectedMemoryCriticalTemperature, criticalProperties.criticalTemperature);
}

TEST_F(SysmanDeviceTemperatureFixture, GivenUnknownStructureInPNextWhenGettingPropertiesThenInvalidArgumentIsReturned) {
    setUpHwmonKmdInterfaceXe();

    TemperatureImp temperatureImp(pOsSysman, false, 0u, ZES_TEMP_SENSORS_MEMORY, 0u);
    zes_base_properties_t unknownProperties = {ZES_STRUCTURE_TYPE_FORCE_UINT32, nullptr};
    zes_temp_properties_t properties = {ZES_STRUCTURE_TYPE_TEMP_PROPERTIES, &unknownProperties};

    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, temperatureImp.temperatureGetProperties(&properties));
}

TEST_P(SysmanDeviceTemperatureFixtureBmgOrCri, GivenXeCriticalTemperatureNodesWhenQueryingCriticalPropertiesThroughApiThenGpuAndMemorySensorsReportCriticalTemperatures) {
    setUpHwmonKmdInterfaceXe();
    pFsAccess->memoryTemperatureExists = true;
    pFsAccess->gpuTemperatureExists = true;

    uint32_t count = 0;
    ASSERT_EQ(ZE_RESULT_SUCCESS, zesDeviceEnumTemperatureSensors(device->toHandle(), &count, nullptr));
    ASSERT_GT(count, 0u);
    std::vector<zes_temp_handle_t> handles(count, nullptr);
    ASSERT_EQ(ZE_RESULT_SUCCESS, zesDeviceEnumTemperatureSensors(device->toHandle(), &count, handles.data()));

    bool gpuSensorFound = false;
    bool memorySensorFound = false;
    for (auto handle : handles) {
        ASSERT_NE(nullptr, handle);
        zes_intel_temp_critical_exp_properties_t criticalProperties = {ZES_INTEL_STRUCTURE_TYPE_TEMP_CRITICAL_EXP_PROPERTIES, nullptr, unsetCriticalTemperature};
        zes_temp_properties_t properties = {ZES_STRUCTURE_TYPE_TEMP_PROPERTIES, &criticalProperties};
        ASSERT_EQ(ZE_RESULT_SUCCESS, zesTemperatureGetProperties(handle, &properties));
        if (properties.type == ZES_TEMP_SENSORS_GPU) {
            gpuSensorFound = true;
            EXPECT_DOUBLE_EQ(expectedPackageCriticalTemperature, criticalProperties.criticalTemperature);
        } else if (properties.type == ZES_TEMP_SENSORS_MEMORY) {
            memorySensorFound = true;
            EXPECT_DOUBLE_EQ(expectedMemoryCriticalTemperature, criticalProperties.criticalTemperature);
        } else {
            EXPECT_DOUBLE_EQ(0.0, criticalProperties.criticalTemperature);
        }
    }
    EXPECT_TRUE(gpuSensorFound);
    EXPECT_TRUE(memorySensorFound);
}

TEST_F(SysmanDeviceTemperatureFixture, GivenDevicePciBdfIsUnresolvableWhenGettingPropertiesThenDefaultMaxTemperatureIsReturned) {
    setUpHwmonKmdInterfaceXe();
    pSysfsAccess->realPathResult = ZE_RESULT_ERROR_NOT_AVAILABLE;

    PublicLinuxTemperatureImp temperatureImp(pOsSysman, false, 0u, 0u);
    temperatureImp.setSensorType(ZES_TEMP_SENSORS_GPU);

    zes_temp_properties_t properties = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, temperatureImp.getProperties(&properties));
    EXPECT_DOUBLE_EQ(defaultMaxTemperature, properties.maxTemperature);
    EXPECT_TRUE(pFsAccess->listDirectoryPathRequested.empty());
}

TEST_F(SysmanDeviceTemperatureFixture, GivenHwmonFileFoundWhenLookingUpHwmonFileAgainThenHwmonDirectoryIsNotListedAgain) {
    setUpHwmonKmdInterfaceXe();
    pFsAccess->gpuTemperatureExists = true;

    EXPECT_EQ(mockGpuTemperatureHwmonFile0, pLinuxSysmanImp->getIntelGraphicsHwmonFile(0u, false, NodeName::gpuTemperature));
    EXPECT_EQ(mockGpuTemperatureHwmonFile0, pLinuxSysmanImp->getIntelGraphicsHwmonFile(0u, false, NodeName::gpuTemperature));
    EXPECT_EQ(1u, pFsAccess->listDirectoryCalled);
}

TEST_F(SysmanDeviceTemperatureFixture, GivenHwmonDirectoryListingFailsWhenLookingUpHwmonFileAfterListingSucceedsThenHwmonFileIsReturned) {
    setUpHwmonKmdInterfaceXe();
    pFsAccess->gpuTemperatureExists = true;
    pFsAccess->scanResult = ZE_RESULT_ERROR_NOT_AVAILABLE;

    EXPECT_TRUE(pLinuxSysmanImp->getIntelGraphicsHwmonFile(0u, false, NodeName::gpuTemperature).empty());

    pFsAccess->scanResult = ZE_RESULT_SUCCESS;
    EXPECT_EQ(mockGpuTemperatureHwmonFile0, pLinuxSysmanImp->getIntelGraphicsHwmonFile(0u, false, NodeName::gpuTemperature));
    EXPECT_EQ(2u, pFsAccess->listDirectoryCalled);
}

TEST_F(SysmanDeviceTemperatureFixture, GivenHwmonFileFoundWhenReleasingSysmanDeviceResourcesThenHwmonDirectoryIsListedAgainOnNextLookup) {
    setUpHwmonKmdInterfaceXe();
    pFsAccess->gpuTemperatureExists = true;

    EXPECT_EQ(mockGpuTemperatureHwmonFile0, pLinuxSysmanImp->getIntelGraphicsHwmonFile(0u, false, NodeName::gpuTemperature));
    pLinuxSysmanImp->releaseSysmanDeviceResources();
    EXPECT_EQ(mockGpuTemperatureHwmonFile0, pLinuxSysmanImp->getIntelGraphicsHwmonFile(0u, false, NodeName::gpuTemperature));
    EXPECT_EQ(2u, pFsAccess->listDirectoryCalled);
}

TEST_F(SysmanDeviceTemperatureFixture, GivenHwmonDirectoryIsSearchedWhenInitializingThenAbsolutePciDevicePathIsUsed) {
    setUpHwmonKmdInterfaceXe();

    PublicLinuxTemperatureImp temperatureImp(pOsSysman, false, 0u, 0u);
    temperatureImp.setSensorType(ZES_TEMP_SENSORS_GPU);

    ASSERT_FALSE(pFsAccess->listDirectoryPathRequested.empty());
    const auto &hwmonDirRequested = pFsAccess->listDirectoryPathRequested;
    EXPECT_TRUE(hwmonDirRequested.starts_with("/sys/bus/pci/devices/"));
    EXPECT_EQ(std::string::npos, hwmonDirRequested.find("/sys/class/drm/"));
    EXPECT_EQ(mockTemperatureHwmonDir, hwmonDirRequested);
}

TEST_P(SysmanDeviceTemperatureFixtureBmgOrCri, GivenNonPrivilegedUserAndHwmonMemoryTemperatureNodeWhenGettingMemoryTemperatureThenTemperatureIsReadFromSysfs) {
    setUpHwmonKmdInterfaceXe();
    pFsAccess->isRootUserResult = false;
    pFsAccess->memoryTemperatureExists = true;

    PublicLinuxTemperatureImp temperatureImp(pOsSysman, false, 0u, 0u);
    temperatureImp.setSensorType(ZES_TEMP_SENSORS_MEMORY);

    double temperature = 0.0;
    EXPECT_EQ(ZE_RESULT_SUCCESS, temperatureImp.getSensorTemperature(&temperature));
    EXPECT_DOUBLE_EQ(expectedMemoryTemperature, temperature);
}

TEST_P(SysmanDeviceTemperatureFixtureBmgOrCri, GivenNonPrivilegedUserAndHwmonMemoryTemperatureReadFailureWhenGettingMemoryTemperatureThenErrorIsReturned) {
    setUpHwmonKmdInterfaceXe();
    pFsAccess->isRootUserResult = false;
    pFsAccess->memoryTemperatureExists = true;
    pFsAccess->memoryTemperatureReadResult = ZE_RESULT_ERROR_NOT_AVAILABLE;

    PublicLinuxTemperatureImp temperatureImp(pOsSysman, false, 0u, 0u);
    temperatureImp.setSensorType(ZES_TEMP_SENSORS_MEMORY);

    double temperature = 0.0;
    EXPECT_EQ(ZE_RESULT_ERROR_NOT_AVAILABLE, temperatureImp.getSensorTemperature(&temperature));
}

TEST_P(SysmanDeviceTemperatureFixtureBmgOrCri, GivenPrivilegedUserAndHwmonMemoryTemperatureNodeWhenGettingMemoryTemperatureThenTemperatureIsReadFromSysfs) {
    setUpHwmonKmdInterfaceXe();
    pFsAccess->isRootUserResult = true;
    pFsAccess->memoryTemperatureExists = true;

    PublicLinuxTemperatureImp temperatureImp(pOsSysman, false, 0u, 0u);
    temperatureImp.setSensorType(ZES_TEMP_SENSORS_MEMORY);

    double temperature = 0.0;
    EXPECT_EQ(ZE_RESULT_SUCCESS, temperatureImp.getSensorTemperature(&temperature));
    EXPECT_DOUBLE_EQ(expectedMemoryTemperature, temperature);
}

TEST_P(SysmanDeviceTemperatureFixtureBmgOrCri, GivenNonPrivilegedUserAndMissingHwmonMemoryTemperatureNodeWhenGettingMemoryTemperatureThenTelemetryIsUsed) {
    setUpHwmonKmdInterfaceXe();
    pFsAccess->isRootUserResult = false;
    pFsAccess->memoryTemperatureExists = false;

    PublicLinuxTemperatureImp temperatureImp(pOsSysman, false, 0u, 0u);
    temperatureImp.setSensorType(ZES_TEMP_SENSORS_MEMORY);

    double temperature = 0.0;
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, temperatureImp.getSensorTemperature(&temperature));
}

TEST_P(SysmanDeviceTemperatureFixtureBmgOrCri, GivenNonPrivilegedUserAndHwmonMemoryTemperatureNodeWhenGettingGpuAndGlobalTemperatureThenTelemetryIsUsed) {
    setUpHwmonKmdInterfaceXe();
    pFsAccess->isRootUserResult = false;
    pFsAccess->memoryTemperatureExists = true;

    PublicLinuxTemperatureImp gpuTemperatureImp(pOsSysman, false, 0u, 0u);
    gpuTemperatureImp.setSensorType(ZES_TEMP_SENSORS_GPU);
    PublicLinuxTemperatureImp globalTemperatureImp(pOsSysman, false, 0u, 0u);
    globalTemperatureImp.setSensorType(ZES_TEMP_SENSORS_GLOBAL);

    double temperature = 0.0;
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, gpuTemperatureImp.getSensorTemperature(&temperature));
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, globalTemperatureImp.getSensorTemperature(&temperature));
}

TEST_P(SysmanDeviceTemperatureFixtureBmgOrCri, GivenNonPrivilegedUserAndHwmonMemoryTemperatureNodeAndNoTelemetrySupportWhenCheckingTempModuleSupportThenTrueIsReturned) {
    setUpHwmonKmdInterfaceXe();
    pFsAccess->isRootUserResult = false;
    pFsAccess->memoryTemperatureExists = true;

    PublicLinuxTemperatureImp temperatureImp(pOsSysman, false, 0u, 0u);
    temperatureImp.setSensorType(ZES_TEMP_SENSORS_MEMORY);

    EXPECT_TRUE(temperatureImp.isTempModuleSupported());
}

TEST_P(SysmanDeviceTemperatureFixtureBmgOrCri, GivenPrivilegedUserAndHwmonMemoryTemperatureNodeAndNoTelemetrySupportWhenCheckingTempModuleSupportThenTrueIsReturned) {
    setUpHwmonKmdInterfaceXe();
    pFsAccess->isRootUserResult = true;
    pFsAccess->memoryTemperatureExists = true;

    PublicLinuxTemperatureImp temperatureImp(pOsSysman, false, 0u, 0u);
    temperatureImp.setSensorType(ZES_TEMP_SENSORS_MEMORY);

    EXPECT_TRUE(temperatureImp.isTempModuleSupported());
}

TEST_P(SysmanDeviceTemperatureFixtureBmgOrCri, GivenNonPrivilegedUserAndHwmonMemoryTemperatureNodeAppearingAfterReInitWhenGettingMemoryTemperatureThenTemperatureIsReadFromSysfs) {
    setUpHwmonKmdInterfaceXe();
    pFsAccess->isRootUserResult = false;

    PublicLinuxTemperatureImp temperatureImp(pOsSysman, false, 0u, 0u);
    temperatureImp.setSensorType(ZES_TEMP_SENSORS_MEMORY);

    double temperature = 0.0;
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, temperatureImp.getSensorTemperature(&temperature));

    pFsAccess->memoryTemperatureExists = true;
    temperatureImp.reInit();

    EXPECT_EQ(ZE_RESULT_SUCCESS, temperatureImp.getSensorTemperature(&temperature));
    EXPECT_DOUBLE_EQ(expectedMemoryTemperature, temperature);
}

TEST_P(SysmanDeviceTemperatureFixtureBmgOrCri, GivenSysfsTemperatureSupportedAndKmdInterfaceWithoutMemoryTemperatureFileNameWhenInitializingThenMemoryTemperatureNodeIsNotProbed) {
    setUpHwmonKmdInterfaceI915Upstream();
    pFsAccess->isRootUserResult = false;
    pFsAccess->memoryTemperatureExists = true;

    PublicLinuxTemperatureImp temperatureImp(pOsSysman, false, 0u, 0u);
    temperatureImp.setSensorType(ZES_TEMP_SENSORS_MEMORY);

    double temperature = 0.0;
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, temperatureImp.getSensorTemperature(&temperature));
    EXPECT_FALSE(temperatureImp.isTempModuleSupported());
}

using SysmanDeviceTemperatureFixtureDg2 = SysmanPlatformFixture<SysmanDeviceTemperatureFixture, IGFX_DG2>;

TEST_F(SysmanDeviceTemperatureFixtureDg2, GivenProductWithoutSysfsTemperatureSupportAndNonPrivilegedUserWhenGettingMemoryTemperatureThenTelemetryIsUsed) {
    setUpHwmonKmdInterfaceXe();
    pFsAccess->isRootUserResult = false;
    pFsAccess->memoryTemperatureExists = true;

    PublicLinuxTemperatureImp temperatureImp(pOsSysman, false, 0u, 0u);
    temperatureImp.setSensorType(ZES_TEMP_SENSORS_MEMORY);

    double temperature = 0.0;
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, temperatureImp.getSensorTemperature(&temperature));
    EXPECT_FALSE(temperatureImp.isTempModuleSupported());
}

TEST_P(SysmanDeviceTemperatureFixtureBmgOrCri, GivenNonPrivilegedUserAndHwmonGpuTemperatureNodeWhenGettingGpuTemperatureThenTemperatureIsReadFromSysfs) {
    setUpHwmonKmdInterfaceXe();
    pFsAccess->isRootUserResult = false;
    pFsAccess->gpuTemperatureExists = true;

    PublicLinuxTemperatureImp temperatureImp(pOsSysman, false, 0u, 0u);
    temperatureImp.setSensorType(ZES_TEMP_SENSORS_GPU);

    double temperature = 0.0;
    EXPECT_EQ(ZE_RESULT_SUCCESS, temperatureImp.getSensorTemperature(&temperature));
    EXPECT_DOUBLE_EQ(expectedGpuTemperature, temperature);
}

TEST_P(SysmanDeviceTemperatureFixtureBmgOrCri, GivenNonPrivilegedUserAndHwmonGpuTemperatureReadFailureWhenGettingGpuTemperatureThenErrorIsReturned) {
    setUpHwmonKmdInterfaceXe();
    pFsAccess->isRootUserResult = false;
    pFsAccess->gpuTemperatureExists = true;
    pFsAccess->gpuTemperatureReadResult = ZE_RESULT_ERROR_NOT_AVAILABLE;

    PublicLinuxTemperatureImp temperatureImp(pOsSysman, false, 0u, 0u);
    temperatureImp.setSensorType(ZES_TEMP_SENSORS_GPU);

    double temperature = 0.0;
    EXPECT_EQ(ZE_RESULT_ERROR_NOT_AVAILABLE, temperatureImp.getSensorTemperature(&temperature));
}

TEST_P(SysmanDeviceTemperatureFixtureBmgOrCri, GivenPrivilegedUserAndHwmonGpuTemperatureNodeWhenGettingGpuTemperatureThenTemperatureIsReadFromSysfs) {
    setUpHwmonKmdInterfaceXe();
    pFsAccess->isRootUserResult = true;
    pFsAccess->gpuTemperatureExists = true;

    PublicLinuxTemperatureImp temperatureImp(pOsSysman, false, 0u, 0u);
    temperatureImp.setSensorType(ZES_TEMP_SENSORS_GPU);

    double temperature = 0.0;
    EXPECT_EQ(ZE_RESULT_SUCCESS, temperatureImp.getSensorTemperature(&temperature));
    EXPECT_DOUBLE_EQ(expectedGpuTemperature, temperature);
}

TEST_P(SysmanDeviceTemperatureFixtureBmgOrCri, GivenNonPrivilegedUserAndMissingHwmonGpuTemperatureNodeWhenGettingGpuTemperatureThenTelemetryIsUsed) {
    setUpHwmonKmdInterfaceXe();
    pFsAccess->isRootUserResult = false;
    pFsAccess->gpuTemperatureExists = false;

    PublicLinuxTemperatureImp temperatureImp(pOsSysman, false, 0u, 0u);
    temperatureImp.setSensorType(ZES_TEMP_SENSORS_GPU);

    double temperature = 0.0;
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, temperatureImp.getSensorTemperature(&temperature));
    EXPECT_FALSE(temperatureImp.isTempModuleSupported());
}

TEST_P(SysmanDeviceTemperatureFixtureBmgOrCri, GivenNonPrivilegedUserAndHwmonGpuTemperatureNodeWhenGettingMemoryAndGlobalTemperatureThenTelemetryIsUsed) {
    setUpHwmonKmdInterfaceXe();
    pFsAccess->isRootUserResult = false;
    pFsAccess->gpuTemperatureExists = true;

    PublicLinuxTemperatureImp memoryTemperatureImp(pOsSysman, false, 0u, 0u);
    memoryTemperatureImp.setSensorType(ZES_TEMP_SENSORS_MEMORY);
    PublicLinuxTemperatureImp globalTemperatureImp(pOsSysman, false, 0u, 0u);
    globalTemperatureImp.setSensorType(ZES_TEMP_SENSORS_GLOBAL);

    double temperature = 0.0;
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, memoryTemperatureImp.getSensorTemperature(&temperature));
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, globalTemperatureImp.getSensorTemperature(&temperature));
}

TEST_P(SysmanDeviceTemperatureFixtureBmgOrCri, GivenHwmonGpuAndMemoryTemperatureNodesAndTelemetryReadIsDeniedWhenGettingGlobalTemperatureThenMaxOfHwmonGpuAndMemoryTemperatureIsReturned) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSingleTelemetryNodesSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, [](const char *pathname, int flags) -> int {
        if (std::string(pathname) == telem1TelemFileName) {
            errno = EACCES;
            return -1;
        }
        return mockOpenSuccess(pathname, flags);
    });
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        const uint64_t telemOffset = 0;
        const std::string guid = (defaultHwInfo->platform.eProductFamily == IGFX_CRI) ? "0x1e2fa030" : "0x5e2f8211";
        if (fd == 4) {
            memcpy(buf, &telemOffset, std::min(count, sizeof(telemOffset)));
        } else if (fd == 5) {
            memcpy(buf, guid.c_str(), std::min(count, guid.size() + 1));
        }
        return count;
    });
    VariableBackup<int> mockErrno(&errno);
    setUpHwmonKmdInterfaceXe();
    pFsAccess->gpuTemperatureExists = true;
    pFsAccess->memoryTemperatureExists = true;
    pFsAccess->memoryTemperatureValue = 50000;

    PublicLinuxTemperatureImp temperatureImp(pOsSysman, false, 0u, 0u);
    temperatureImp.setSensorType(ZES_TEMP_SENSORS_GLOBAL);

    double temperature = 0.0;
    EXPECT_EQ(ZE_RESULT_SUCCESS, temperatureImp.getSensorTemperature(&temperature));
    EXPECT_DOUBLE_EQ(50.0, temperature);
}

TEST_P(SysmanDeviceTemperatureFixtureBmgOrCri, GivenNonPrivilegedUserAndHwmonGpuTemperatureNodeAndNoTelemetrySupportWhenCheckingTempModuleSupportThenTrueIsReturned) {
    setUpHwmonKmdInterfaceXe();
    pFsAccess->isRootUserResult = false;
    pFsAccess->gpuTemperatureExists = true;

    PublicLinuxTemperatureImp temperatureImp(pOsSysman, false, 0u, 0u);
    temperatureImp.setSensorType(ZES_TEMP_SENSORS_GPU);

    EXPECT_TRUE(temperatureImp.isTempModuleSupported());
}

TEST_P(SysmanDeviceTemperatureFixtureBmgOrCri, GivenNonPrivilegedUserAndHwmonGpuTemperatureNodeAppearingAfterReInitWhenGettingGpuTemperatureThenTemperatureIsReadFromSysfs) {
    setUpHwmonKmdInterfaceXe();
    pFsAccess->isRootUserResult = false;

    PublicLinuxTemperatureImp temperatureImp(pOsSysman, false, 0u, 0u);
    temperatureImp.setSensorType(ZES_TEMP_SENSORS_GPU);

    double temperature = 0.0;
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, temperatureImp.getSensorTemperature(&temperature));

    pFsAccess->gpuTemperatureExists = true;
    temperatureImp.reInit();

    EXPECT_EQ(ZE_RESULT_SUCCESS, temperatureImp.getSensorTemperature(&temperature));
    EXPECT_DOUBLE_EQ(expectedGpuTemperature, temperature);
}

TEST_P(SysmanDeviceTemperatureFixtureBmgOrCri, GivenSysfsTemperatureSupportedAndKmdInterfaceWithoutGpuTemperatureFileNameWhenInitializingThenGpuTemperatureNodeIsNotProbed) {
    setUpHwmonKmdInterfaceI915Upstream();
    pFsAccess->isRootUserResult = false;
    pFsAccess->gpuTemperatureExists = true;

    PublicLinuxTemperatureImp temperatureImp(pOsSysman, false, 0u, 0u);
    temperatureImp.setSensorType(ZES_TEMP_SENSORS_GPU);

    double temperature = 0.0;
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, temperatureImp.getSensorTemperature(&temperature));
    EXPECT_FALSE(temperatureImp.isTempModuleSupported());
}

TEST_F(SysmanDeviceTemperatureFixtureDg2, GivenProductWithoutSysfsTemperatureSupportAndNonPrivilegedUserWhenGettingGpuTemperatureThenTelemetryIsUsed) {
    setUpHwmonKmdInterfaceXe();
    pFsAccess->isRootUserResult = false;
    pFsAccess->gpuTemperatureExists = true;

    PublicLinuxTemperatureImp temperatureImp(pOsSysman, false, 0u, 0u);
    temperatureImp.setSensorType(ZES_TEMP_SENSORS_GPU);

    double temperature = 0.0;
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, temperatureImp.getSensorTemperature(&temperature));
    EXPECT_FALSE(temperatureImp.isTempModuleSupported());
}

using SysmanDeviceTemperatureFixturePvc = SysmanPlatformFixture<SysmanDeviceTemperatureFixture, IGFX_PVC>;

TEST_F(SysmanDeviceTemperatureFixturePvc, GivenValidPowerHandleAndHandleCountZeroWhenCallingReInitThenValidCountIsReturnedAndVerifyzesDeviceEnumPowerHandleSucceeds) {

    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkMultiTelemetryNodesSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, &mockReadSuccessPvc);
    VariableBackup<decltype(NEO::SysCalls::sysCallsStat)> mockStat(&NEO::SysCalls::sysCallsStat, &mockStatSuccess);
    VariableBackup<bool> allowFakeDevicePathBackup(&NEO::SysCalls::allowFakeDevicePath, true);

    uint32_t count = 0;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDeviceEnumTemperatureSensors(device->toHandle(), &count, NULL));
    EXPECT_EQ(count, handleComponentCountForSingleTileDevice);

    pSysmanDeviceImp->pTempHandleContext->handleList.clear();

    pLinuxSysmanImp->reInitSysmanDeviceResources();

    count = 0;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDeviceEnumTemperatureSensors(device->toHandle(), &count, NULL));
    EXPECT_EQ(count, handleComponentCountForSingleTileDevice);
}

using SysmanDeviceTemperatureFixtureDg1 = SysmanPlatformFixture<SysmanDeviceTemperatureFixture, IGFX_DG1>;

TEST_F(SysmanDeviceTemperatureFixtureDg1, GivenValidTempHandleWhenGettingGPUAndGlobalTemperatureThenValidTemperatureReadingsRetrieved) {

    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSingleTelemetryNodesSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, &mockReadSuccessDg1);
    VariableBackup<decltype(NEO::SysCalls::sysCallsStat)> mockStat(&NEO::SysCalls::sysCallsStat, &mockStatSuccess);
    VariableBackup<bool> allowFakeDevicePathBackup(&NEO::SysCalls::allowFakeDevicePath, true);

    auto handles = getTempHandles(handleComponentCountForNoSubDevices);
    for (auto &handle : handles) {
        zes_temp_properties_t properties = {};
        EXPECT_EQ(ZE_RESULT_SUCCESS, zesTemperatureGetProperties(handle, &properties));
        double temperature;
        ASSERT_EQ(ZE_RESULT_SUCCESS, zesTemperatureGetState(handle, &temperature));
        if (properties.type == ZES_TEMP_SENSORS_GLOBAL) {
            uint8_t maxTemp = 0;
            for (uint64_t i = 0; i < sizeof(tempArrForNoSubDevices) / sizeof(uint8_t); i++) {
                if ((tempArrForNoSubDevices[i] > invalidMaxTemperature) ||
                    (tempArrForNoSubDevices[i] < invalidMinTemperature) || (maxTemp > tempArrForNoSubDevices[i])) {
                    continue;
                }
                maxTemp = tempArrForNoSubDevices[i];
            }
            EXPECT_EQ(temperature, static_cast<double>(maxTemp));
        }
        if (properties.type == ZES_TEMP_SENSORS_GPU) {
            EXPECT_EQ(temperature, static_cast<double>(tempArrForNoSubDevices[computeIndexForNoSubDevices]));
        }
    }
}

TEST_F(SysmanDeviceTemperatureFixtureDg2, GivenValidTempHandleWhenGettingGPUAndGlobalTemperatureThenValidTemperatureReadingsRetrieved) {

    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSingleTelemetryNodesSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, &mockReadSuccessDg2);
    VariableBackup<decltype(NEO::SysCalls::sysCallsStat)> mockStat(&NEO::SysCalls::sysCallsStat, &mockStatSuccess);
    VariableBackup<bool> allowFakeDevicePathBackup(&NEO::SysCalls::allowFakeDevicePath, true);

    auto handles = getTempHandles(handleComponentCountForNoSubDevices);
    for (auto &handle : handles) {
        zes_temp_properties_t properties = {};
        EXPECT_EQ(ZE_RESULT_SUCCESS, zesTemperatureGetProperties(handle, &properties));
        double temperature;
        ASSERT_EQ(ZE_RESULT_SUCCESS, zesTemperatureGetState(handle, &temperature));
        if (properties.type == ZES_TEMP_SENSORS_GLOBAL) {
            uint8_t maxTemp = 0;
            for (uint64_t i = 0; i < sizeof(uint64_t); i++) {
                if ((tempArrForNoSubDevices[i] > invalidMaxTemperature) ||
                    (tempArrForNoSubDevices[i] < invalidMinTemperature) || (maxTemp > tempArrForNoSubDevices[i])) {
                    continue;
                }
                maxTemp = tempArrForNoSubDevices[i];
            }
            EXPECT_EQ(temperature, static_cast<double>(maxTemp));
        }
        if (properties.type == ZES_TEMP_SENSORS_GPU) {
            EXPECT_EQ(temperature, static_cast<double>(tempArrForNoSubDevices[gtTempIndexForNoSubDevices]));
        }
    }
}

TEST_F(SysmanDeviceTemperatureFixture, GivenValidTempHandleWhenGettingUnsupportedSensorsTemperatureThenUnsupportedReturned) {
    auto subDeviceCount = pLinuxSysmanImp->getSubDeviceCount();
    ze_bool_t onSubdevice = (subDeviceCount == 0) ? false : true;
    uint32_t subdeviceId = 0;

    auto pPublicLinuxTemperatureImp = std::make_unique<L0::Sysman::LinuxTemperatureImp>(pOsSysman, onSubdevice, subdeviceId, 0u);
    pPublicLinuxTemperatureImp->setSensorType(ZES_TEMP_SENSORS_MEMORY_MIN);
    double temperature;
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pPublicLinuxTemperatureImp->getSensorTemperature(&temperature));
}

TEST_F(SysmanDeviceTemperatureFixture, GivenValidTempHandleWhenGettingTempSensorsMemoryMinSupportThenFalseIsReturned) {
    auto subDeviceCount = pLinuxSysmanImp->getSubDeviceCount();
    ze_bool_t onSubdevice = (subDeviceCount == 0) ? false : true;
    uint32_t subdeviceId = 0;

    auto pPublicLinuxTemperatureImp = std::make_unique<L0::Sysman::LinuxTemperatureImp>(pOsSysman, onSubdevice, subdeviceId, 0u);
    pPublicLinuxTemperatureImp->setSensorType(ZES_TEMP_SENSORS_MEMORY_MIN);
    EXPECT_EQ(false, pPublicLinuxTemperatureImp->isTempModuleSupported());
}

TEST_F(SysmanDeviceTemperatureFixturePvc, GivenComponentCountZeroWhenCallingZetSysmanTemperatureGetThenZeroCountIsReturnedAndVerifySysmanTemperatureGetCallSucceeds) {

    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkMultiTelemetryNodesSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, &mockReadSuccessPvc);
    VariableBackup<decltype(NEO::SysCalls::sysCallsStat)> mockStat(&NEO::SysCalls::sysCallsStat, &mockStatSuccess);
    VariableBackup<bool> allowFakeDevicePathBackup(&NEO::SysCalls::allowFakeDevicePath, true);

    uint32_t count = 0;
    ze_result_t result = zesDeviceEnumTemperatureSensors(device->toHandle(), &count, NULL);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(count, handleComponentCountForSingleTileDevice);

    uint32_t testcount = count + 1;
    result = zesDeviceEnumTemperatureSensors(device->toHandle(), &testcount, NULL);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(testcount, handleComponentCountForSingleTileDevice);

    count = 0;
    std::vector<zes_temp_handle_t> handles(count, nullptr);
    EXPECT_EQ(zesDeviceEnumTemperatureSensors(device->toHandle(), &count, handles.data()), ZE_RESULT_SUCCESS);
    EXPECT_EQ(count, handleComponentCountForSingleTileDevice);
}

TEST_F(SysmanDeviceTemperatureFixturePvc, GivenValidTempHandleWhenGettingTemperatureThenValidTemperatureReadingsRetrieved) {

    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkMultiTelemetryNodesSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, &mockReadSuccessPvc);
    VariableBackup<decltype(NEO::SysCalls::sysCallsStat)> mockStat(&NEO::SysCalls::sysCallsStat, &mockStatSuccess);
    VariableBackup<bool> allowFakeDevicePathBackup(&NEO::SysCalls::allowFakeDevicePath, true);

    auto handles = getTempHandles(handleComponentCountForSingleTileDevice);
    for (auto handle : handles) {
        ASSERT_NE(nullptr, handle);
        zes_temp_properties_t properties = {};
        EXPECT_EQ(ZE_RESULT_SUCCESS, zesTemperatureGetProperties(handle, &properties));
        double temperature;
        if (properties.type == ZES_TEMP_SENSORS_GLOBAL) {
            ASSERT_EQ(ZE_RESULT_SUCCESS, zesTemperatureGetState(handle, &temperature));
            EXPECT_EQ(temperature, static_cast<double>(tileMaxTemperature));
        }
        if (properties.type == ZES_TEMP_SENSORS_GPU) {
            ASSERT_EQ(ZE_RESULT_SUCCESS, zesTemperatureGetState(handle, &temperature));
            EXPECT_EQ(temperature, static_cast<double>(gtMaxTemperature));
        }
        if (properties.type == ZES_TEMP_SENSORS_MEMORY) {
            ASSERT_EQ(ZE_RESULT_SUCCESS, zesTemperatureGetState(handle, &temperature));
            EXPECT_EQ(temperature, static_cast<double>(std::max({memory0MaxTemperature, memory1MaxTemperature, memory2MaxTemperature, memory3MaxTemperature})));
        }
    }
}

TEST_F(SysmanMultiDeviceTemperatureFixturePvc, GivenValidTempHandlesWhenCallingReInitOnTemperatureHandleContextThenHandlesRemainValidAndPropertiesCanStillBeQueried) {

    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkMultiTelemetryNodesSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, &mockReadSuccessPvc);
    VariableBackup<decltype(NEO::SysCalls::sysCallsStat)> mockStat(&NEO::SysCalls::sysCallsStat, &mockStatSuccess);
    VariableBackup<bool> allowFakeDevicePathBackup(&NEO::SysCalls::allowFakeDevicePath, true);

    auto handles = getTempHandles(handleComponentCountForTwoTileDevices);
    ASSERT_EQ(handleComponentCountForTwoTileDevices, static_cast<uint32_t>(handles.size()));

    pSysmanDeviceImp->pTempHandleContext->reInit();

    EXPECT_EQ(handleComponentCountForTwoTileDevices, static_cast<uint32_t>(pSysmanDeviceImp->pTempHandleContext->handleList.size()));
    for (auto &handle : pSysmanDeviceImp->pTempHandleContext->handleList) {
        ASSERT_NE(nullptr, handle);
        zes_temp_properties_t properties = {};
        EXPECT_EQ(ZE_RESULT_SUCCESS, handle->temperatureGetProperties(&properties));
    }
}

} // namespace ult
} // namespace Sysman
} // namespace L0
