/*
 * Copyright (C) 2024-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/os_interface/windows/mock_sys_calls.h"
#include "shared/test/common/test_macros/hw_test.h"

#include "level_zero/sysman/source/api/power/sysman_power.h"
#include "level_zero/sysman/source/api/power/windows/sysman_os_power_imp.h"
#include "level_zero/sysman/source/sysman_const.h"
#include "level_zero/sysman/test/unit_tests/common/sysman_platform_fixture.h"
#include "level_zero/sysman/test/unit_tests/common/sysman_platform_param_fixture.h"
#include "level_zero/sysman/test/unit_tests/sources/power/windows/mock_power.h"
#include "level_zero/sysman/test/unit_tests/sources/shared/windows/product_helper/mock_cri_pmt_telemetry.h"
#include "level_zero/sysman/test/unit_tests/sources/windows/mock_sysman_fixture.h"

namespace L0 {
namespace Sysman {
namespace ult {

const std::map<std::string, std::pair<uint32_t, uint32_t>> dummyKeyOffsetMap = {
    {{"XTAL_CLK_FREQUENCY", {1, 0}},
     {"XTAL_COUNT", {128, 0}},
     {"VCCGT_ENERGY_ACCUMULATOR", {407, 0}},
     {"VCCDDR_ENERGY_ACCUMULATOR", {410, 0}},
     {"PACKAGE_ENERGY_STATUS_SKU", {34, 1}},
     {"PLATFORM_ENERGY_STATUS", {35, 1}}}};

const std::map<std::string, std::pair<uint32_t, uint32_t>> dummyKeyOffsetMapToGetEnergyCounterFromPunit = {
    {{"XTAL_CLK_FREQUENCY", {1, 0}},
     {"ACCUM_PACKAGE_ENERGY", {12, 0}},
     {"ACCUM_PSYS_ENERGY", {13, 0}},
     {"XTAL_COUNT", {128, 0}},
     {"VCCGT_ENERGY_ACCUMULATOR", {407, 0}},
     {"VCCDDR_ENERGY_ACCUMULATOR", {410, 0}},
     {"PACKAGE_ENERGY_STATUS_SKU", {34, 1}},
     {"PLATFORM_ENERGY_STATUS", {35, 1}}}};

static const std::vector<double> indexToXtalClockFrequencyMap = {24, 19.2, 38.4, 25};
constexpr uint32_t powerHandleDomainCount = 4u;

class SysmanProductHelperPowerTest : public SysmanDeviceFixture {

  protected:
    std::unique_ptr<PowerKmdSysManager> pKmdSysManager;
    L0::Sysman::KmdSysManager *pOriginalKmdSysManager = nullptr;
    PublicPlatformMonitoringTech *pPmt = nullptr;

    void SetUp() override {
        SysmanDeviceFixture::SetUp();
    }

    void init(bool allowSetCalls) {
        pKmdSysManager.reset(new PowerKmdSysManager);
        pKmdSysManager->allowSetCalls = allowSetCalls;
        pOriginalKmdSysManager = pWddmSysmanImp->pKmdSysManager;
        pWddmSysmanImp->pKmdSysManager = pKmdSysManager.get();

        for (auto handle : pSysmanDeviceImp->pPowerHandleContext->handleList) {
            delete handle;
        }

        pPmt = new PublicPlatformMonitoringTech(pWddmSysmanImp->getSysmanProductHelper(), 0, 0, 0);
        pPmt->keyOffsetMap = dummyKeyOffsetMap;
        pPmt->deviceInterface = L0::Sysman::ult::deviceInterface;
        pWddmSysmanImp->pPmt.reset(pPmt);
        pSysmanDeviceImp->pPowerHandleContext->handleList.clear();
    }

    void TearDown() override {
        pWddmSysmanImp->pKmdSysManager = pOriginalKmdSysManager;
        SysmanDeviceFixture::TearDown();
    }

    std::vector<zes_pwr_handle_t> getPowerHandles(uint32_t count) {
        std::vector<zes_pwr_handle_t> handles(count, nullptr);
        EXPECT_EQ(zesDeviceEnumPowerDomains(pSysmanDevice->toHandle(), &count, handles.data()), ZE_RESULT_SUCCESS);
        return handles;
    }
};

using SysmanProductHelperPowerTestBmg = SysmanPlatformFixture<SysmanProductHelperPowerTest, IGFX_BMG>;

TEST_F(SysmanProductHelperPowerTestBmg, GivenComponentCountZeroWhenEnumeratingPowerDomainsThenValidCountIsReturnedAndVerifySysmanPowerGetCallSucceeds) {
    init(true);
    uint32_t count = 0;
    EXPECT_EQ(zesDeviceEnumPowerDomains(pSysmanDevice->toHandle(), &count, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(count, powerHandleDomainCount);
}

TEST_F(SysmanProductHelperPowerTestBmg, GivenInvalidComponentCountWhenEnumeratingPowerDomainsThenValidCountIsReturnedAndVerifySysmanPowerGetCallSucceeds) {
    init(true);
    uint32_t count = 0;
    EXPECT_EQ(zesDeviceEnumPowerDomains(pSysmanDevice->toHandle(), &count, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(count, powerHandleDomainCount);

    count = count + 1;
    EXPECT_EQ(zesDeviceEnumPowerDomains(pSysmanDevice->toHandle(), &count, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(count, powerHandleDomainCount);
}

TEST_F(SysmanProductHelperPowerTestBmg, GivenValidPowerHandleWhenGettingPowerEnergyCounterThenValidPowerReadingsRetrieved) {
    static constexpr uint32_t mockPmtEnergyCounterVariableBackupValue = 100;
    static constexpr uint32_t mockPmtTimestampVariableBackupValue = 10000000;
    static constexpr uint32_t mockPmtFrequencyIndexVariableBackupValue = 2;

    VariableBackup<decltype(NEO::SysCalls::sysCallsCreateFile)> psysCallsCreateFile(&NEO::SysCalls::sysCallsCreateFile, [](LPCWSTR lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode, LPSECURITY_ATTRIBUTES lpSecurityAttributes, DWORD dwCreationDisposition, DWORD dwFlagsAndAttributes, HANDLE hTemplateFile) -> HANDLE {
        return reinterpret_cast<HANDLE>(static_cast<uintptr_t>(0x7));
    });
    VariableBackup<decltype(NEO::SysCalls::sysCallsDeviceIoControl)> psysCallsDeviceIoControl(&NEO::SysCalls::sysCallsDeviceIoControl, [](HANDLE hDevice, DWORD dwIoControlCode, LPVOID lpInBuffer, DWORD nInBufferSize, LPVOID lpOutBuffer, DWORD nOutBufferSize, LPDWORD lpBytesReturned, LPOVERLAPPED lpOverlapped) -> BOOL {
        PmtSysman::PmtTelemetryRead *readRequest = static_cast<PmtSysman::PmtTelemetryRead *>(lpInBuffer);
        switch (readRequest->offset) {
        case 1:
            *lpBytesReturned = 4;
            *static_cast<uint32_t *>(lpOutBuffer) = mockPmtFrequencyIndexVariableBackupValue;
            return true;
        case 128:
            *lpBytesReturned = 8;
            *static_cast<uint64_t *>(lpOutBuffer) = mockPmtTimestampVariableBackupValue;
            return true;
        default:
            *lpBytesReturned = 4;
            *static_cast<uint32_t *>(lpOutBuffer) = mockPmtEnergyCounterVariableBackupValue;
            return true;
        }
    });
    // Setting allow set calls or not
    init(true);

    // Calculate the expected energy counter value from the mockPmtEnergyCounterVariableBackupValue
    uint32_t integerPart = static_cast<uint32_t>(mockPmtEnergyCounterVariableBackupValue >> 14);
    uint32_t decimalBits = static_cast<uint32_t>((mockPmtEnergyCounterVariableBackupValue & 0x3FFF));
    double decimalPart = static_cast<double>(decimalBits) / (1 << 14);
    double result = static_cast<double>(integerPart + decimalPart);
    uint64_t expectedEnergyCounterValue = static_cast<uint64_t>((result * convertJouleToMicroJoule));

    auto handles = getPowerHandles(powerHandleDomainCount);
    for (auto handle : handles) {
        zes_power_energy_counter_t energyCounter;

        ze_result_t result = zesPowerGetEnergyCounter(handle, &energyCounter);

        EXPECT_EQ(ZE_RESULT_SUCCESS, result);
        EXPECT_EQ(energyCounter.energy, expectedEnergyCounterValue);
        EXPECT_EQ(energyCounter.timestamp, static_cast<uint64_t>(mockPmtTimestampVariableBackupValue / indexToXtalClockFrequencyMap[mockPmtFrequencyIndexVariableBackupValue]));
    }
}

TEST_F(SysmanProductHelperPowerTestBmg, GivenValidPowerHandleWhenGettingPowerEnergyCounterAndBothPunitAndOobmsmBasedEnergyCounterIsAvailableThenValidPowerReadingsRetrieved) {

    static constexpr uint32_t mockPmtEnergyCounterVariableFromOobmsmBackupValue = 100;
    static constexpr uint32_t mockPmtEnergyCounterVariableFromPunitBackupValue = 90;
    static constexpr uint32_t mockPmtTimestampVariableBackupValue = 10000000;
    static constexpr uint32_t mockPmtFrequencyIndexVariableBackupValue = 2;

    VariableBackup<decltype(NEO::SysCalls::sysCallsCreateFile)> psysCallsCreateFile(&NEO::SysCalls::sysCallsCreateFile, [](LPCWSTR lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode, LPSECURITY_ATTRIBUTES lpSecurityAttributes, DWORD dwCreationDisposition, DWORD dwFlagsAndAttributes, HANDLE hTemplateFile) -> HANDLE {
        return reinterpret_cast<HANDLE>(static_cast<uintptr_t>(0x7));
    });
    VariableBackup<decltype(NEO::SysCalls::sysCallsDeviceIoControl)> psysCallsDeviceIoControl(&NEO::SysCalls::sysCallsDeviceIoControl, [](HANDLE hDevice, DWORD dwIoControlCode, LPVOID lpInBuffer, DWORD nInBufferSize, LPVOID lpOutBuffer, DWORD nOutBufferSize, LPDWORD lpBytesReturned, LPOVERLAPPED lpOverlapped) -> BOOL {
        PmtSysman::PmtTelemetryRead *readRequest = static_cast<PmtSysman::PmtTelemetryRead *>(lpInBuffer);
        switch (readRequest->offset) {
        case 1:
            *lpBytesReturned = 4;
            *static_cast<uint32_t *>(lpOutBuffer) = mockPmtFrequencyIndexVariableBackupValue;
            return true;
        case 12:
            *lpBytesReturned = 4;
            *static_cast<uint32_t *>(lpOutBuffer) = mockPmtEnergyCounterVariableFromPunitBackupValue;
            return true;
        case 13:
            *lpBytesReturned = 4;
            *static_cast<uint32_t *>(lpOutBuffer) = mockPmtEnergyCounterVariableFromPunitBackupValue;
            return true;
        case 128:
            *lpBytesReturned = 8;
            *static_cast<uint64_t *>(lpOutBuffer) = mockPmtTimestampVariableBackupValue;
            return true;
        default:
            *lpBytesReturned = 4;
            *static_cast<uint32_t *>(lpOutBuffer) = mockPmtEnergyCounterVariableFromOobmsmBackupValue;
            return true;
        }
    });
    // Setting allow set calls or not
    init(true);
    pPmt->keyOffsetMap = dummyKeyOffsetMapToGetEnergyCounterFromPunit;

    // Calculate the expected energy counter value from the mockPmtEnergyCounterVariableFromOobmsmBackupValue
    uint32_t integerPart = static_cast<uint32_t>(mockPmtEnergyCounterVariableFromOobmsmBackupValue >> 14);
    uint32_t decimalBits = static_cast<uint32_t>((mockPmtEnergyCounterVariableFromOobmsmBackupValue & 0x3FFF));
    double decimalPart = static_cast<double>(decimalBits) / (1 << 14);
    double result = static_cast<double>(integerPart + decimalPart);
    uint64_t expectedEnergyCounterValueFromOobmsm = static_cast<uint64_t>((result * convertJouleToMicroJoule));

    // Calculate the expected energy counter value from the mockPmtEnergyCounterVariableFromPunitBackupValue
    integerPart = static_cast<uint32_t>(mockPmtEnergyCounterVariableFromPunitBackupValue >> 14);
    decimalBits = static_cast<uint32_t>((mockPmtEnergyCounterVariableFromPunitBackupValue & 0x3FFF));
    decimalPart = static_cast<double>(decimalBits) / (1 << 14);
    result = static_cast<double>(integerPart + decimalPart);
    uint64_t expectedEnergyCounterValueFromPunit = static_cast<uint64_t>((result * convertJouleToMicroJoule));

    auto handles = getPowerHandles(powerHandleDomainCount);
    for (auto handle : handles) {
        zes_power_properties_t properties = {};
        zes_power_ext_properties_t extProperties = {};
        zes_power_limit_ext_desc_t defaultLimit = {};
        extProperties.defaultLimit = &defaultLimit;
        extProperties.stype = ZES_STRUCTURE_TYPE_POWER_EXT_PROPERTIES;
        properties.pNext = &extProperties;

        ze_result_t result = zesPowerGetProperties(handle, &properties);
        EXPECT_EQ(ZE_RESULT_SUCCESS, result);

        zes_power_energy_counter_t energyCounter;
        result = zesPowerGetEnergyCounter(handle, &energyCounter);

        EXPECT_EQ(ZE_RESULT_SUCCESS, result);
        if (extProperties.domain == ZES_POWER_DOMAIN_CARD || extProperties.domain == ZES_POWER_DOMAIN_PACKAGE) {
            EXPECT_EQ(energyCounter.energy, expectedEnergyCounterValueFromPunit);
        } else {
            EXPECT_EQ(energyCounter.energy, expectedEnergyCounterValueFromOobmsm);
        }
        EXPECT_EQ(energyCounter.timestamp, static_cast<uint64_t>(mockPmtTimestampVariableBackupValue / indexToXtalClockFrequencyMap[mockPmtFrequencyIndexVariableBackupValue]));
    }
}

TEST_F(SysmanProductHelperPowerTestBmg, GivenInValidPowerDomainWhenGettingPowerEnergyCounterThenUnsupportedIsReturned) {
    // Setting allow set calls or not
    init(true);
    std::unique_ptr<WddmPowerImp> pWddmPowerImp = std::make_unique<WddmPowerImp>(pOsSysman, false, 0, ZES_POWER_DOMAIN_UNKNOWN);
    zes_power_energy_counter_t energyCounter = {};
    ASSERT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pWddmPowerImp->getEnergyCounter(&energyCounter));
}

TEST_F(SysmanProductHelperPowerTestBmg, GivenValidPmtHandleWhenCallingZesPowerGetEnergyCounterAndIoctlFailsThenCallsFails) {
    static uint32_t count = 3;
    VariableBackup<decltype(NEO::SysCalls::sysCallsCreateFile)> psysCallsCreateFile(&NEO::SysCalls::sysCallsCreateFile, [](LPCWSTR lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode, LPSECURITY_ATTRIBUTES lpSecurityAttributes, DWORD dwCreationDisposition, DWORD dwFlagsAndAttributes, HANDLE hTemplateFile) -> HANDLE {
        return reinterpret_cast<HANDLE>(static_cast<uintptr_t>(0x7));
    });
    VariableBackup<decltype(NEO::SysCalls::sysCallsDeviceIoControl)> psysCallsDeviceIoControl(&NEO::SysCalls::sysCallsDeviceIoControl, [](HANDLE hDevice, DWORD dwIoControlCode, LPVOID lpInBuffer, DWORD nInBufferSize, LPVOID lpOutBuffer, DWORD nOutBufferSize, LPDWORD lpBytesReturned, LPOVERLAPPED lpOverlapped) -> BOOL {
        PmtSysman::PmtTelemetryRead *readRequest = static_cast<PmtSysman::PmtTelemetryRead *>(lpInBuffer);
        switch (readRequest->offset) {
        case 1:
            *lpBytesReturned = 4;
            return (count == 3) ? false : true;
        case 128:
            *lpBytesReturned = 8;
            return (count == 2) ? false : true;
        default:
            *lpBytesReturned = 4;
            return (count == 1) ? false : true;
        }
    });

    init(true);
    auto handles = getPowerHandles(powerHandleDomainCount);
    while (count) {
        zes_power_energy_counter_t energyCounter;
        ze_result_t result = zesPowerGetEnergyCounter(handles[0], &energyCounter);
        EXPECT_EQ(ZE_RESULT_ERROR_UNKNOWN, result);
        count--;
    }
}

TEST_F(SysmanProductHelperPowerTestBmg, GivenNullPmtHandleWhenCallingZesPowerGetEnergyCounterThenCallFails) {
    init(true);
    auto handles = getPowerHandles(powerHandleDomainCount);
    pWddmSysmanImp->pPmt.reset(nullptr);
    zes_power_energy_counter_t energyCounter;
    ze_result_t result = zesPowerGetEnergyCounter(handles[0], &energyCounter);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, result);
}

TEST_F(SysmanProductHelperPowerTestBmg, GivenValidPowerHandleWhenGettingPowerPropertiesAndExtPropertiesThenCallSucceeds) {
    // Setting allow set calls or not
    init(true);
    auto handles = getPowerHandles(powerHandleDomainCount);
    for (auto handle : handles) {
        zes_power_properties_t properties = {};
        zes_power_ext_properties_t extProperties = {};
        zes_power_limit_ext_desc_t defaultLimit = {};
        extProperties.defaultLimit = &defaultLimit;
        extProperties.stype = ZES_STRUCTURE_TYPE_POWER_EXT_PROPERTIES;
        properties.pNext = &extProperties;

        ze_result_t result = zesPowerGetProperties(handle, &properties);
        EXPECT_EQ(ZE_RESULT_SUCCESS, result);
        EXPECT_FALSE(properties.onSubdevice);
        EXPECT_EQ(properties.subdeviceId, 0u);
        EXPECT_TRUE(defaultLimit.limitValueLocked);
        EXPECT_TRUE(defaultLimit.enabledStateLocked);
        EXPECT_EQ(ZES_POWER_SOURCE_ANY, defaultLimit.source);
        EXPECT_EQ(ZES_LIMIT_UNIT_POWER, defaultLimit.limitUnit);

        if (extProperties.domain == ZES_POWER_DOMAIN_CARD || extProperties.domain == ZES_POWER_DOMAIN_PACKAGE) {
            EXPECT_TRUE(properties.canControl);
            EXPECT_TRUE(properties.isEnergyThresholdSupported);
            EXPECT_EQ(static_cast<uint32_t>(properties.maxLimit), pKmdSysManager->mockMaxPowerLimit);
            EXPECT_EQ(static_cast<uint32_t>(properties.minLimit), pKmdSysManager->mockMinPowerLimit);
            EXPECT_EQ(static_cast<uint32_t>(properties.defaultLimit), pKmdSysManager->mockTpdDefault);
            EXPECT_EQ(defaultLimit.limit, static_cast<int32_t>(pKmdSysManager->mockTpdDefault));
        } else if (extProperties.domain == ZES_POWER_DOMAIN_GPU || extProperties.domain == ZES_POWER_DOMAIN_MEMORY) {
            EXPECT_FALSE(properties.canControl);
            EXPECT_FALSE(properties.isEnergyThresholdSupported);
            EXPECT_EQ(properties.maxLimit, -1);
            EXPECT_EQ(properties.minLimit, -1);
            EXPECT_EQ(properties.defaultLimit, -1);
            EXPECT_EQ(defaultLimit.limit, -1);
        }
    }
}

TEST_F(SysmanProductHelperPowerTestBmg, GivenValidPowerHandleWhenGettingPowerPropertiesAndExtPropertiesWithUnsetDefaultLimitThenCallSucceeds) {
    // Setting allow set calls or not
    init(true);

    auto handles = getPowerHandles(powerHandleDomainCount);

    for (auto handle : handles) {

        zes_power_properties_t properties = {};
        zes_power_ext_properties_t extProperties = {};
        extProperties.stype = ZES_STRUCTURE_TYPE_POWER_EXT_PROPERTIES;
        properties.pNext = &extProperties;

        ze_result_t result = zesPowerGetProperties(handle, &properties);
        EXPECT_EQ(ZE_RESULT_SUCCESS, result);
        EXPECT_EQ(properties.subdeviceId, 0u);
        EXPECT_FALSE(properties.onSubdevice);

        if (extProperties.domain == ZES_POWER_DOMAIN_CARD || extProperties.domain == ZES_POWER_DOMAIN_PACKAGE) {
            EXPECT_TRUE(properties.canControl);
            EXPECT_TRUE(properties.isEnergyThresholdSupported);
            EXPECT_EQ(static_cast<uint32_t>(properties.maxLimit), pKmdSysManager->mockMaxPowerLimit);
            EXPECT_EQ(static_cast<uint32_t>(properties.minLimit), pKmdSysManager->mockMinPowerLimit);
            EXPECT_EQ(static_cast<uint32_t>(properties.defaultLimit), pKmdSysManager->mockTpdDefault);
        } else if (extProperties.domain == ZES_POWER_DOMAIN_GPU || extProperties.domain == ZES_POWER_DOMAIN_MEMORY) {
            EXPECT_FALSE(properties.canControl);
            EXPECT_FALSE(properties.isEnergyThresholdSupported);
            EXPECT_EQ(properties.maxLimit, -1);
            EXPECT_EQ(properties.minLimit, -1);
            EXPECT_EQ(properties.defaultLimit, -1);
        }
    }
}

using SysmanProductHelperPowerTestAtMostDg2 = SysmanPlatformParamFixture<SysmanProductHelperPowerTest>;
SYSMAN_INSTANTIATE_FOR_PRODUCTS(SysmanProductHelperPowerTestAtMostDg2, IsAtMostDg2);

TEST_P(SysmanProductHelperPowerTestAtMostDg2, GivenValidEnergyCounterOnlyPowerDomainWhenGettingPowerGetPropertiesThenUnsupportedIsReturned) {
    // Setting allow set calls or not
    init(true);
    std::unique_ptr<WddmPowerImp> pWddmPowerImp = std::make_unique<WddmPowerImp>(pOsSysman, false, 0, ZES_POWER_DOMAIN_MEMORY);
    zes_power_properties_t powerProperties = {};
    ASSERT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pWddmPowerImp->getProperties(&powerProperties));
}

TEST_P(SysmanProductHelperPowerTestAtMostDg2, GivenValidEnergyCounterOnlyPowerDomainWhenGettingPowerGetPropertiesExtThenUnsupportedIsReturned) {
    // Setting allow set calls or not
    init(true);
    std::unique_ptr<WddmPowerImp> pWddmPowerImp = std::make_unique<WddmPowerImp>(pOsSysman, false, 0, ZES_POWER_DOMAIN_MEMORY);
    zes_power_ext_properties_t powerProperties = {};
    ASSERT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pWddmPowerImp->getPropertiesExt(&powerProperties));
}

TEST_F(SysmanProductHelperPowerTestBmg, GivenInValidPowerDomainWhenGettingPowerGetPropertiesThenUnsupportedIsReturned) {
    // Setting allow set calls or not
    init(true);
    std::unique_ptr<WddmPowerImp> pWddmPowerImp = std::make_unique<WddmPowerImp>(pOsSysman, false, 0, ZES_POWER_DOMAIN_UNKNOWN);
    zes_power_properties_t powerProperties = {};
    ASSERT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pWddmPowerImp->getProperties(&powerProperties));
}

TEST_F(SysmanProductHelperPowerTestBmg, GivenInValidPowerDomainWhenGettingPowerGetPropertiesExtThenUnsupportedIsReturned) {
    // Setting allow set calls or not
    init(true);
    std::unique_ptr<WddmPowerImp> pWddmPowerImp = std::make_unique<WddmPowerImp>(pOsSysman, false, 0, ZES_POWER_DOMAIN_UNKNOWN);
    zes_power_ext_properties_t powerProperties = {};
    ASSERT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pWddmPowerImp->getPropertiesExt(&powerProperties));
}

TEST_F(SysmanProductHelperPowerTestBmg, GivenEnergyCounterOnlyPowerDomainWhenGettingPowerLimtsThenUnsupportedIsReturned) {
    // Setting allow set calls or not
    init(true);
    std::unique_ptr<WddmPowerImp> pWddmPowerImp = std::make_unique<WddmPowerImp>(pOsSysman, false, 0, ZES_POWER_DOMAIN_GPU);
    zes_power_sustained_limit_t sustained;
    zes_power_burst_limit_t burst;
    zes_power_peak_limit_t peak;
    ASSERT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pWddmPowerImp->getLimits(&sustained, &burst, &peak));
}

TEST_F(SysmanProductHelperPowerTestBmg, GivenEnergyCounterOnlyPowerDomainWhenCallingSetPowerLimtsThenUnsupportedIsReturned) {
    // Setting allow set calls or not
    init(true);
    std::unique_ptr<WddmPowerImp> pWddmPowerImp = std::make_unique<WddmPowerImp>(pOsSysman, false, 0, ZES_POWER_DOMAIN_GPU);
    zes_power_sustained_limit_t sustained;
    zes_power_burst_limit_t burst;
    zes_power_peak_limit_t peak;
    ASSERT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pWddmPowerImp->setLimits(&sustained, &burst, &peak));
}

TEST_F(SysmanProductHelperPowerTestBmg, GivenEnergyCounterOnlyPowerDomainWhenCallingGetPowerExtLimtsThenUnsupportedIsReturned) {
    // Setting allow set calls or not
    init(true);
    std::unique_ptr<WddmPowerImp> pWddmPowerImp = std::make_unique<WddmPowerImp>(pOsSysman, false, 0, ZES_POWER_DOMAIN_GPU);
    uint32_t count = 0;
    ASSERT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pWddmPowerImp->getLimitsExt(&count, nullptr));
}
TEST_F(SysmanProductHelperPowerTestBmg, GivenEnergyCounterOnlyPowerDomainWhenCallingSetPowerExtLimtsThenUnsupportedIsReturned) {
    // Setting allow set calls or not
    init(true);
    std::unique_ptr<WddmPowerImp> pWddmPowerImp = std::make_unique<WddmPowerImp>(pOsSysman, false, 0, ZES_POWER_DOMAIN_GPU);
    uint32_t count = 0;
    ASSERT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pWddmPowerImp->setLimitsExt(&count, nullptr));
}

TEST_F(SysmanProductHelperPowerTestBmg, GivenEnergyCounterOnlyPowerDomainWhenCallingGetEnergyThresholdThenUnsupportedIsReturned) {
    // Setting allow set calls or not
    init(true);
    std::unique_ptr<WddmPowerImp> pWddmPowerImp = std::make_unique<WddmPowerImp>(pOsSysman, false, 0, ZES_POWER_DOMAIN_GPU);
    zes_energy_threshold_t energyThreshold;
    ASSERT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pWddmPowerImp->getEnergyThreshold(&energyThreshold));
}

TEST_F(SysmanProductHelperPowerTestBmg, GivenEnergyCounterOnlyPowerDomainWhenCallingSetEnergyThresholdThenUnsupportedIsReturned) {
    // Setting allow set calls or not
    init(true);
    std::unique_ptr<WddmPowerImp> pWddmPowerImp = std::make_unique<WddmPowerImp>(pOsSysman, false, 0, ZES_POWER_DOMAIN_GPU);
    double energyThreshold = 0;
    ASSERT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pWddmPowerImp->setEnergyThreshold(energyThreshold));
}

constexpr unsigned long criPunitRev0Guid = 0x1e2fa030;
constexpr unsigned long criPunitRev1Guid = 0x1e2fa031;
constexpr unsigned long criPunitRev2Guid = 0x1e2fa032;
constexpr unsigned long criOobmsmGuid = 0x5e2fa230;
constexpr unsigned long criOobmsmRev1Guid = 0x5e2fa231;
constexpr unsigned long criGfspGuid = 0x5e2fa270;
constexpr uint32_t criXtalClockFrequencyOffset = 1;
constexpr uint32_t criGpuEnergyOffset = 11;
constexpr uint32_t criPackageEnergyOffset = 12;
constexpr uint32_t criCardEnergyOffset = 13;
constexpr uint32_t criVccddrqEnergyOffset = 50;
constexpr uint32_t criVccddrqxEnergyOffset = 51;
constexpr uint32_t criXtalCountOffset = 64;
constexpr uint32_t criXtalCountDiv1000Offset = 212;

constexpr uint32_t criU18p14OneJoule = 1u << 14;
constexpr uint32_t criU18p14HalfJoule = criU18p14OneJoule / 2;
constexpr uint32_t criMockXtalClockFrequencyIndex = 3;
constexpr uint64_t criMockXtalCount = 25000000;
constexpr uint64_t criMockXtalCountDiv1000 = criMockXtalCount / 1000;
constexpr uint64_t criXtalCountDiv1000ReservedBits = 0xFFFFFFFF00000000;
constexpr uint64_t criExpectedTimestamp = 1000000;

const std::map<std::string, std::pair<uint32_t, uint32_t>> criPowerKeyOffsetMap = {
    {"XTAL_CLK_FREQUENCY", {criXtalClockFrequencyOffset, criPunitTelemetryIndex}},
    {"VCCGT_ENERGY_ACCUMULATOR", {criGpuEnergyOffset, criPunitTelemetryIndex}},
    {"ACCUM_PACKAGE_ENERGY", {criPackageEnergyOffset, criPunitTelemetryIndex}},
    {"ACCUM_PSYS_ENERGY", {criCardEnergyOffset, criPunitTelemetryIndex}},
    {"VCCDDRQ_ENERGY_ACCUMULATOR", {criVccddrqEnergyOffset, criPunitTelemetryIndex}},
    {"VCCDDRQX_ENERGY_ACCUMULATOR", {criVccddrqxEnergyOffset, criPunitTelemetryIndex}},
    {"XTAL_COUNT", {criXtalCountOffset, criPunitTelemetryIndex}}};

class SysmanProductHelperCriPowerTest : public SysmanProductHelperPowerTest, public MockCriPmtTelemetry {
  protected:
    void SetUp() override {
        SysmanProductHelperPowerTest::SetUp();
        init(true);
        pPmt->keyOffsetMap = criPowerKeyOffsetMap;

        setPunitValue(criXtalClockFrequencyOffset, criMockXtalClockFrequencyIndex);
        setPunitValue(criXtalCountOffset, criMockXtalCount);
        setPunitValue(criGpuEnergyOffset, 1 * criU18p14OneJoule);
        setPunitValue(criPackageEnergyOffset, 2 * criU18p14OneJoule);
        setPunitValue(criCardEnergyOffset, 3 * criU18p14OneJoule);
        setPunitValue(criVccddrqEnergyOffset, 4 * criU18p14OneJoule + criU18p14HalfJoule);
        setPunitValue(criVccddrqxEnergyOffset, 5 * criU18p14OneJoule);
    }

    ze_result_t getEnergyCounter(zes_power_domain_t powerDomain, zes_power_energy_counter_t *pEnergy) {
        std::unique_ptr<WddmPowerImp> pWddmPowerImp = std::make_unique<WddmPowerImp>(pOsSysman, false, 0, powerDomain);
        return pWddmPowerImp->getEnergyCounter(pEnergy);
    }
};

using SysmanProductHelperCriPowerTestCri = SysmanPlatformFixture<SysmanProductHelperCriPowerTest, IGFX_CRI>;

TEST_F(SysmanProductHelperCriPowerTestCri, GivenValidTelemetryWhenGettingEnergyCounterForEachPowerDomainThenAccumulatorsAreConvertedToMicroJoules) {
    const std::map<zes_power_domain_t, uint64_t> expectedEnergyInMicroJoules = {
        {ZES_POWER_DOMAIN_GPU, 1000000},
        {ZES_POWER_DOMAIN_PACKAGE, 2000000},
        {ZES_POWER_DOMAIN_CARD, 3000000},
        {ZES_POWER_DOMAIN_MEMORY, 9500000}};

    for (const auto &[powerDomain, expectedEnergy] : expectedEnergyInMicroJoules) {
        zes_power_energy_counter_t energyCounter = {};
        EXPECT_EQ(ZE_RESULT_SUCCESS, getEnergyCounter(powerDomain, &energyCounter));
        EXPECT_EQ(expectedEnergy, energyCounter.energy);
        EXPECT_EQ(criExpectedTimestamp, energyCounter.timestamp);
    }
}

TEST_F(SysmanProductHelperCriPowerTestCri, GivenXtalCountDiv1000KeyWithReservedUpperBitsSetWhenGettingEnergyCounterThenOnlyLower32BitsAreMultipliedBy1000) {
    auto keyOffsetMap = criPowerKeyOffsetMap;
    keyOffsetMap.erase("XTAL_COUNT");
    keyOffsetMap["XTAL_COUNT_DIV1000"] = {criXtalCountDiv1000Offset, criPunitTelemetryIndex};
    pPmt->keyOffsetMap = keyOffsetMap;
    setPunitValue(criXtalCountDiv1000Offset, criXtalCountDiv1000ReservedBits | criMockXtalCountDiv1000);

    zes_power_energy_counter_t energyCounter = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, getEnergyCounter(ZES_POWER_DOMAIN_PACKAGE, &energyCounter));
    EXPECT_EQ(2000000u, energyCounter.energy);
    EXPECT_EQ(criExpectedTimestamp, energyCounter.timestamp);
}

TEST_F(SysmanProductHelperCriPowerTestCri, GivenEnergyCounterReadFailsWhenGettingEnergyCounterThenErrorIsReturned) {
    const std::vector<std::pair<zes_power_domain_t, uint32_t>> powerDomainToFailingOffset = {
        {ZES_POWER_DOMAIN_GPU, criGpuEnergyOffset},
        {ZES_POWER_DOMAIN_PACKAGE, criPackageEnergyOffset},
        {ZES_POWER_DOMAIN_CARD, criCardEnergyOffset},
        {ZES_POWER_DOMAIN_MEMORY, criVccddrqEnergyOffset},
        {ZES_POWER_DOMAIN_MEMORY, criVccddrqxEnergyOffset}};

    for (const auto &[powerDomain, offset] : powerDomainToFailingOffset) {
        const auto energyCounterValue = mockPmtTelemetry.at(MockPmtTelemetryKey(criPunitTelemetryIndex, offset));
        removePunitValue(offset);
        zes_power_energy_counter_t energyCounter = {};
        EXPECT_EQ(ZE_RESULT_ERROR_UNKNOWN, getEnergyCounter(powerDomain, &energyCounter));
        setPunitValue(offset, energyCounterValue);
    }
}

TEST_F(SysmanProductHelperCriPowerTestCri, GivenXtalClockFrequencyReadFailsWhenGettingEnergyCounterThenErrorIsReturned) {
    removePunitValue(criXtalClockFrequencyOffset);
    zes_power_energy_counter_t energyCounter = {};
    EXPECT_EQ(ZE_RESULT_ERROR_UNKNOWN, getEnergyCounter(ZES_POWER_DOMAIN_PACKAGE, &energyCounter));
}

TEST_F(SysmanProductHelperCriPowerTestCri, GivenXtalCountReadFailsWhenGettingEnergyCounterThenErrorIsReturned) {
    removePunitValue(criXtalCountOffset);
    zes_power_energy_counter_t energyCounter = {};
    EXPECT_EQ(ZE_RESULT_ERROR_UNKNOWN, getEnergyCounter(ZES_POWER_DOMAIN_PACKAGE, &energyCounter));
}

TEST_F(SysmanProductHelperCriPowerTestCri, GivenUnsupportedPowerDomainWhenGettingEnergyCounterThenUnsupportedIsReturned) {
    zes_power_energy_counter_t energyCounter = {};
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, getEnergyCounter(ZES_POWER_DOMAIN_UNKNOWN, &energyCounter));
}

TEST_F(SysmanProductHelperCriPowerTestCri, GivenPmtIsNotAvailableWhenGettingEnergyCounterThenUnsupportedIsReturned) {
    pWddmSysmanImp->pPmt.reset(nullptr);
    zes_power_energy_counter_t energyCounter = {};
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, getEnergyCounter(ZES_POWER_DOMAIN_PACKAGE, &energyCounter));
}

TEST_F(SysmanProductHelperCriPowerTestCri, GivenGpuAndMemoryPowerDomainsWhenGettingPropertiesAndExtPropertiesThenUncontrollableDomainWithoutLimitsIsReturned) {
    for (const auto powerDomain : {ZES_POWER_DOMAIN_GPU, ZES_POWER_DOMAIN_MEMORY}) {
        std::unique_ptr<WddmPowerImp> pWddmPowerImp = std::make_unique<WddmPowerImp>(pOsSysman, false, 0, powerDomain);

        zes_power_properties_t properties = {};
        EXPECT_EQ(ZE_RESULT_SUCCESS, pWddmPowerImp->getProperties(&properties));
        EXPECT_FALSE(properties.onSubdevice);
        EXPECT_EQ(0u, properties.subdeviceId);
        EXPECT_FALSE(properties.canControl);
        EXPECT_FALSE(properties.isEnergyThresholdSupported);
        EXPECT_EQ(-1, properties.defaultLimit);
        EXPECT_EQ(-1, properties.minLimit);
        EXPECT_EQ(-1, properties.maxLimit);

        zes_power_limit_ext_desc_t defaultLimit = {};
        zes_power_ext_properties_t extProperties = {};
        extProperties.defaultLimit = &defaultLimit;
        EXPECT_EQ(ZE_RESULT_SUCCESS, pWddmPowerImp->getPropertiesExt(&extProperties));
        EXPECT_EQ(powerDomain, extProperties.domain);
        EXPECT_EQ(-1, defaultLimit.limit);
        EXPECT_EQ(ZES_LIMIT_UNIT_POWER, defaultLimit.limitUnit);
        EXPECT_TRUE(defaultLimit.enabledStateLocked);
        EXPECT_TRUE(defaultLimit.intervalValueLocked);
        EXPECT_TRUE(defaultLimit.limitValueLocked);
        EXPECT_EQ(ZES_POWER_SOURCE_ANY, defaultLimit.source);
        EXPECT_EQ(ZES_POWER_LEVEL_UNKNOWN, defaultLimit.level);
    }
}

TEST_F(SysmanProductHelperCriPowerTestCri, GivenGpuAndMemoryPowerDomainsWithoutDefaultLimitWhenGettingExtPropertiesThenOnlyDomainIsReturned) {
    for (const auto powerDomain : {ZES_POWER_DOMAIN_GPU, ZES_POWER_DOMAIN_MEMORY}) {
        std::unique_ptr<WddmPowerImp> pWddmPowerImp = std::make_unique<WddmPowerImp>(pOsSysman, false, 0, powerDomain);

        zes_power_ext_properties_t extProperties = {};
        EXPECT_EQ(ZE_RESULT_SUCCESS, pWddmPowerImp->getPropertiesExt(&extProperties));
        EXPECT_EQ(powerDomain, extProperties.domain);
        EXPECT_EQ(nullptr, extProperties.defaultLimit);
    }
}

TEST_F(SysmanProductHelperCriPowerTestCri, GivenPunitRev0GuidWhenBuildingKeyOffsetMapThenXtalCountKeyIsUsed) {
    pPmt->guidToIndexList = {criPunitRev0Guid, criOobmsmGuid, criGfspGuid};
    std::map<std::string, std::pair<uint32_t, uint32_t>> keyOffsetMap;
    EXPECT_EQ(ZE_RESULT_SUCCESS, pPmt->getKeyOffsetMap(keyOffsetMap));

    EXPECT_EQ(std::make_pair(criXtalCountOffset, criPunitTelemetryIndex), keyOffsetMap.at("XTAL_COUNT"));
    EXPECT_FALSE(keyOffsetMap.contains("XTAL_COUNT_DIV1000"));
}

TEST_F(SysmanProductHelperCriPowerTestCri, GivenPunitRev1OrRev2AndOobmsmRev0OrRev1GuidsWhenBuildingKeyOffsetMapThenPowerAndTemperatureKeysAreAvailable) {
    const std::vector<std::pair<unsigned long, unsigned long>> punitAndOobmsmGuids = {
        {criPunitRev1Guid, criOobmsmGuid},
        {criPunitRev2Guid, criOobmsmRev1Guid}};

    for (const auto &[punitGuid, oobmsmGuid] : punitAndOobmsmGuids) {
        pPmt->guidToIndexList = {punitGuid, oobmsmGuid, criGfspGuid};
        std::map<std::string, std::pair<uint32_t, uint32_t>> keyOffsetMap;
        EXPECT_EQ(ZE_RESULT_SUCCESS, pPmt->getKeyOffsetMap(keyOffsetMap));

        EXPECT_EQ(std::make_pair(criXtalCountDiv1000Offset, criPunitTelemetryIndex), keyOffsetMap.at("XTAL_COUNT_DIV1000"));
        EXPECT_FALSE(keyOffsetMap.contains("XTAL_COUNT"));
        for (const auto &[key, offset] : criPowerKeyOffsetMap) {
            if (key != "XTAL_COUNT") {
                EXPECT_EQ(offset, keyOffsetMap.at(key));
            }
        }
        EXPECT_EQ(std::make_pair(criCompositeTemperatureOffset, criPunitTelemetryIndex), keyOffsetMap.at("COMPOSITE_TEMPERATURE"));
        EXPECT_EQ(std::make_pair(criSocTopDieTemperatureOffset, criOobmsmTelemetryIndex), keyOffsetMap.at("SOC_TOPDIE_TEMPERATURE"));
    }
}

} // namespace ult
} // namespace Sysman
} // namespace L0
