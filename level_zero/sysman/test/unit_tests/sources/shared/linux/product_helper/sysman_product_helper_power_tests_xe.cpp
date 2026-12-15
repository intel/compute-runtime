/*
 * Copyright (C) 2025-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/common/helpers/default_hw_info.h"
#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/os_interface/linux/sys_calls_linux_ult.h"

#include "level_zero/sysman/source/shared/linux/product_helper/sysman_product_helper.h"
#include "level_zero/sysman/source/sysman_const.h"
#include "level_zero/sysman/test/unit_tests/common/sysman_platform_fixture.h"
#include "level_zero/sysman/test/unit_tests/common/sysman_platform_param_fixture.h"
#include "level_zero/sysman/test/unit_tests/sources/linux/mocks/mock_sysman_product_helper.h"
#include "level_zero/sysman/test/unit_tests/sources/power/linux/mock_sysfs_power_xe.h"

#include <algorithm>

namespace L0 {
namespace Sysman {
namespace ult {

const std::string_view telem2OffsetFileName("/sys/class/intel_pmt/telem2/offset");
const std::string_view telem2GuidFileName("/sys/class/intel_pmt/telem2/guid");
const std::string_view telem2TelemFileName("/sys/class/intel_pmt/telem2/telem");
const std::string_view telem3OffsetFileName("/sys/class/intel_pmt/telem3/offset");
const std::string_view telem3GuidFileName("/sys/class/intel_pmt/telem3/guid");
const std::string_view telem3TelemFileName("/sys/class/intel_pmt/telem3/telem");

using SysmanXeProductHelperPowerTest = SysmanDevicePowerFixtureXe;

constexpr uint32_t bmgPowerHandleComponentCount = 4u;
constexpr uint32_t bmgPowerLimitSupportedCount = 3u;

static int mockReadLinkSuccess(const char *path, char *buf, size_t bufsize) {

    const std::string sysfsPathTelem1 = "/sys/class/intel_pmt/telem1";
    const std::string sysfsPathTelem2 = "/sys/class/intel_pmt/telem2";
    const std::string sysfsPathTelem3 = "/sys/class/intel_pmt/telem3";
    const std::string realPathTelem1 = "/sys/devices/pci0000:00/0000:00:0a.0/intel_vsec.telemetry.0/intel_pmt/telem1";
    const std::string realPathTelem2 = "/sys/devices/pci0000:00/0000:00:1c.4/0000:06:00.0/0000:07:01.0/0000:08:00.0/intel_vsec.telemetry.1/intel_pmt/telem2";
    const std::string realPathTelem3 = "/sys/devices/pci0000:00/0000:00:1c.4/0000:06:00.0/0000:07:01.0/0000:08:00.0/intel_vsec.telemetry.1/intel_pmt/telem3";

    std::map<std::string, std::string> fileNameLinkMap = {
        {sysfsPathTelem1, realPathTelem1},
        {sysfsPathTelem2, realPathTelem2},
        {sysfsPathTelem3, realPathTelem3}};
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
    if ((strPathName == telem2OffsetFileName) || (strPathName == telem3OffsetFileName)) {
        returnValue = 4;
    } else if (strPathName == telem2GuidFileName) {
        returnValue = 5;
    } else if (strPathName == telem3GuidFileName) {
        returnValue = 6;
    } else if (strPathName == telem2TelemFileName) {
        returnValue = 7;
    } else if (strPathName == telem3TelemFileName) {
        returnValue = 8;
    }
    return returnValue;
}

inline static int mockStatSuccess(const std::string &filePath, struct stat *statbuf) noexcept {
    statbuf->st_mode = S_IWUSR | S_IRUSR | S_IFREG;
    return 0;
}

static void copyFromMockContainer(void *buf, size_t count, off_t offset, off_t containerOffset, uint64_t containerValue) {
    const auto containerBytes = reinterpret_cast<const uint8_t *>(&containerValue);
    memcpy(buf, containerBytes + (offset - containerOffset), count);
}

using SysmanDevicePowerFixtureXeBmg = SysmanPlatformFixture<SysmanDevicePowerFixtureXe, IGFX_BMG>;

TEST_F(SysmanDevicePowerFixtureXeBmg, GivenVariousPowerLimitFileExistanceStatesWhenIsPowerModuleSupportedIsCalledForRootDeviceHandleThenCorrectSupportStatusIsReturnedForCardDomain) {
    // Loop through all combinations of the three boolean flags (false/true) for the file existence
    for (bool isEnergyCounterFilePresent : {false, true}) {
        for (bool isPmtBasedPowerSupported : {false, true}) {
            for (bool isSustainedPowerLimitFilePresent : {false, true}) {
                for (bool isCriticalPowerLimitPresent : {false, true}) {
                    for (bool isBurstPowerLimitPresent : {false, true}) {
                        // Set the file existence flags based on the current combination
                        pFsAccess->isCardEnergyCounterFilePresent = isEnergyCounterFilePresent;
                        pFsAccess->isCardSustainedPowerLimitFilePresent = isSustainedPowerLimitFilePresent;
                        pFsAccess->isCardCriticalPowerLimitFilePresent = isCriticalPowerLimitPresent;
                        pFsAccess->isCardBurstPowerLimitFilePresent = isBurstPowerLimitPresent;
                        pFsAccess->isPackageEnergyCounterFilePresent = isEnergyCounterFilePresent;
                        pFsAccess->isPackageSustainedPowerLimitFilePresent = isSustainedPowerLimitFilePresent;
                        pFsAccess->isPackageCriticalPowerLimitFilePresent = isCriticalPowerLimitPresent;
                        pFsAccess->isPackageBurstPowerLimitFilePresent = isBurstPowerLimitPresent;

                        // The expected result is true if at least one of the files is present
                        bool expected = (isPmtBasedPowerSupported || isEnergyCounterFilePresent || isSustainedPowerLimitFilePresent ||
                                         isCriticalPowerLimitPresent || isBurstPowerLimitPresent);

                        // Verify if the power module is supported as expected
                        auto pPowerImpForCard = std::make_unique<XePublicLinuxPowerImp>(pOsSysman, false, 0, ZES_POWER_DOMAIN_CARD);
                        pPowerImpForCard->isPmtBasedPowerSupported = isPmtBasedPowerSupported;
                        EXPECT_EQ(pPowerImpForCard->isPowerModuleSupported(), expected);

                        auto pPowerImpForPackage = std::make_unique<XePublicLinuxPowerImp>(pOsSysman, false, 0, ZES_POWER_DOMAIN_PACKAGE);
                        pPowerImpForPackage->isPmtBasedPowerSupported = isPmtBasedPowerSupported;
                        EXPECT_EQ(pPowerImpForPackage->isPowerModuleSupported(), expected);
                    }
                }
            }
        }
    }
}

using SysmanXeProductHelperPowerTestBmg = SysmanPlatformFixture<SysmanXeProductHelperPowerTest, IGFX_BMG>;

TEST_F(SysmanXeProductHelperPowerTestBmg, GivenComponentCountZeroWhenEnumeratingPowerDomainsWhenPmtSupportIsAvailableThenValidCountIsReturned) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsStat)> mockStat(&NEO::SysCalls::sysCallsStat, &mockStatSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<bool> allowFakeDevicePathBackup(&NEO::SysCalls::allowFakeDevicePath, true);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        constexpr uint64_t telemOffset = 0;
        constexpr std::string_view validOobmsmGuid = "0x5e2f8211";
        constexpr std::string_view validPunitGuid = "0x1e2f8200";

        if (fd == 4) {
            memcpy(buf, &telemOffset, count);
        } else if (fd == 5) {
            memcpy(buf, validOobmsmGuid.data(), count);
        } else if (fd == 6) {
            memcpy(buf, validPunitGuid.data(), count);
        }
        return count;
    });

    pFsAccess->isTelemetryDataFilePresent = true;
    uint32_t count = 0;
    EXPECT_EQ(zesDeviceEnumPowerDomains(device->toHandle(), &count, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(count, bmgPowerHandleComponentCount);
}

using SysmanXeProductHelperPowerTestBmgOrCri = SysmanPlatformParamFixture<SysmanXeProductHelperPowerTest>;
SYSMAN_INSTANTIATE_FOR_PRODUCTS(SysmanXeProductHelperPowerTestBmgOrCri, IsBmgOrCri);

TEST_P(SysmanXeProductHelperPowerTestBmgOrCri, GivenSysmanProductHelperInstanceWhenGettingPowerEnergyCounterForUnknownPowerDomainThenFailureIsReturned) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsStat)> mockStat(&NEO::SysCalls::sysCallsStat, &mockStatSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<bool> allowFakeDevicePathBackup(&NEO::SysCalls::allowFakeDevicePath, true);
    VariableBackup<int> mockErrno(&errno);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        uint64_t telemOffset = 0;
        std::string_view validOobmsmGuid = "";
        std::string_view validPunitGuid = "";

        if (defaultHwInfo->platform.eProductFamily == IGFX_BMG) {
            validOobmsmGuid = "0x5e2f8211";
            validPunitGuid = "0x1e2f8200";
        } else {
            validOobmsmGuid = "0x5e2fa230";
            validPunitGuid = "0x1e2fa030";
        }

        if (fd == 4) {
            memcpy(buf, &telemOffset, count);
        } else if (fd == 5) {
            memcpy(buf, validOobmsmGuid.data(), count);
        } else if (fd == 6) {
            memcpy(buf, validPunitGuid.data(), count);
        }
        return count;
    });
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    zes_power_energy_counter_t energyCounter = {};
    auto result = pSysmanProductHelper->getPowerEnergyCounter(&energyCounter, pLinuxSysmanImp, ZES_POWER_DOMAIN_UNKNOWN, 0u);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, result);
}

TEST_P(SysmanXeProductHelperPowerTestBmgOrCri, GivenSysmanProductHelperInstanceWhenGettingPowerEnergyCounterAndNoTelemNodesAreAvailableThenFailureIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    zes_power_energy_counter_t energyCounter = {};
    auto result = pSysmanProductHelper->getPowerEnergyCounter(&energyCounter, pLinuxSysmanImp, ZES_POWER_DOMAIN_CARD, 0u);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, result);
}

TEST_P(SysmanXeProductHelperPowerTestBmgOrCri, GivenSysmanProductHelperInstanceWhenGettingPowerEnergyCounterAndReadGuidFailsFromPmtUtilThenFailureIsReturned) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsStat)> mockStat(&NEO::SysCalls::sysCallsStat, &mockStatSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<bool> allowFakeDevicePathBackup(&NEO::SysCalls::allowFakeDevicePath, true);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        if (fd == 5 || fd == 6) {
            count = -1;
        }
        return count;
    });

    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    zes_power_energy_counter_t energyCounter = {};
    auto result = pSysmanProductHelper->getPowerEnergyCounter(&energyCounter, pLinuxSysmanImp, ZES_POWER_DOMAIN_CARD, 0u);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, result);
}

TEST_P(SysmanXeProductHelperPowerTestBmgOrCri, GivenSysmanProductHelperInstanceWhenGettingPowerEnergyCounterAndKeyOffsetMapIsNotAvailableThenFailureIsReturned) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsStat)> mockStat(&NEO::SysCalls::sysCallsStat, &mockStatSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<bool> allowFakeDevicePathBackup(&NEO::SysCalls::allowFakeDevicePath, true);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        constexpr uint64_t telemOffset = 0;
        constexpr std::string_view dummyGuid = "0xABCDEF";

        if (fd == 4) {
            memcpy(buf, &telemOffset, count);
        } else if (fd == 5 || fd == 6) {
            memcpy(buf, dummyGuid.data(), count);
        }
        return count;
    });

    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    zes_power_energy_counter_t energyCounter = {};
    auto result = pSysmanProductHelper->getPowerEnergyCounter(&energyCounter, pLinuxSysmanImp, ZES_POWER_DOMAIN_CARD, 0u);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, result);
}

TEST_P(SysmanXeProductHelperPowerTestBmgOrCri, GivenSysmanProductHelperInstanceWhenGettingPowerEnergyCounterAndReadValueFailsForDifferentKeysThenFailureIsReturned) {
    static int readFailCount = 1;
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsStat)> mockStat(&NEO::SysCalls::sysCallsStat, &mockStatSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<bool> allowFakeDevicePathBackup(&NEO::SysCalls::allowFakeDevicePath, true);
    VariableBackup<int> mockErrno(&errno);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        constexpr uint64_t telemOffset = 0;
        std::string_view validOobmsmGuid = "";
        std::string_view validPunitGuid = "";
        ssize_t ret = count;

        if (defaultHwInfo->platform.eProductFamily == IGFX_BMG) {
            validOobmsmGuid = "0x5e2f8211";
            validPunitGuid = "0x1e2f8200";
        } else if (defaultHwInfo->platform.eProductFamily == IGFX_CRI) {
            validOobmsmGuid = "0x5e2fa230";
            validPunitGuid = "0x1e2fa030";
        }

        if (fd == 4) {
            memcpy(buf, &telemOffset, count);
        } else if (fd == 5) {
            memcpy(buf, validOobmsmGuid.data(), count);
        } else if (fd == 6) {
            memcpy(buf, validPunitGuid.data(), count);
        } else if (fd == 7) { // telem2 - OOBMSM telem data file
            switch (offset) {
            case 140:
                if (readFailCount == 1) {
                    errno = ENOENT;
                    ret = -1;
                } else {
                    ret = sizeof(uint32_t);
                }
                break;
            default:
                break;
            }
        } else if (fd == 8) { // telem3 - PUNIT telem data file
            switch (offset) {
            case 4:
                if (readFailCount == 3) {
                    errno = ENOENT;
                    ret = -1;
                } else {
                    ret = sizeof(uint32_t);
                }
                break;
            case 52:
                if (readFailCount == 1) {
                    errno = ENOENT;
                    ret = -1;
                } else {
                    ret = sizeof(uint32_t);
                }
                break;
            case 512:
            case 1024:
                if (readFailCount == 2) {
                    errno = ENOENT;
                    ret = -1;
                } else {
                    ret = sizeof(uint64_t); // XTAL_COUNT is read as a 64 bit value
                }
                break;
            default:
                break;
            }
        }
        return ret;
    });

    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    zes_power_energy_counter_t energyCounter = {};
    while (readFailCount <= 3) {
        auto result = pSysmanProductHelper->getPowerEnergyCounter(&energyCounter, pLinuxSysmanImp, ZES_POWER_DOMAIN_CARD, 0u);
        EXPECT_EQ(ZE_RESULT_ERROR_NOT_AVAILABLE, result);
        readFailCount++;
    }
}

using SysmanXeProductHelperPowerTestCri = SysmanPlatformFixture<SysmanXeProductHelperPowerTest, IGFX_CRI>;

TEST_F(SysmanXeProductHelperPowerTestCri, GivenSysmanProductHelperInstanceWhenGettingPowerEnergyCounterForMemoryDomainAndReadValueFailsThenFailureIsReturned) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsStat)> mockStat(&NEO::SysCalls::sysCallsStat, &mockStatSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<bool> allowFakeDevicePathBackup(&NEO::SysCalls::allowFakeDevicePath, true);
    VariableBackup<int> mockErrno(&errno);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        constexpr uint64_t telemOffset = 0;
        constexpr std::string_view validOobmsmGuid = "0x5e2fa230";
        constexpr std::string_view validPunitGuid = "0x1e2fa030";
        constexpr off_t vramEnergyAccumulatorOffset = 200;

        if (fd == 4) {
            memcpy(buf, &telemOffset, count);
        } else if (fd == 5) {
            memcpy(buf, validOobmsmGuid.data(), validOobmsmGuid.size());
        } else if (fd == 6) {
            memcpy(buf, validPunitGuid.data(), validPunitGuid.size());
        } else if ((fd == 8) && (offset == vramEnergyAccumulatorOffset)) {
            errno = ENOENT;
            return -1;
        }
        return count;
    });

    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    zes_power_energy_counter_t energyCounter = {};
    auto result = pSysmanProductHelper->getPowerEnergyCounter(&energyCounter, pLinuxSysmanImp, ZES_POWER_DOMAIN_MEMORY, 0u);
    EXPECT_EQ(ZE_RESULT_ERROR_NOT_AVAILABLE, result);
}

TEST_F(SysmanXeProductHelperPowerTestBmg, GivenValidPowerHandlesWhenGettingPowerEnergyCounterThenValidValuesAreReturnedFromBothOobmsmAndPunitPath) {

    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsStat)> mockStat(&NEO::SysCalls::sysCallsStat, &mockStatSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<bool> allowFakeDevicePathBackup(&NEO::SysCalls::allowFakeDevicePath, true);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        uint64_t telemOffset = 0;
        constexpr std::string_view validOobmsmGuid = "0x5e2f8211";
        constexpr std::string_view validPunitGuid = "0x1e2f8200";
        constexpr uint32_t mockEnergyCounter = 0xabcd;
        constexpr uint32_t mockXtalFrequency = 0xef;
        constexpr uint64_t mockTimestamp = 0xabef;

        if (fd == 4) {
            memcpy(buf, &telemOffset, count);
        } else if (fd == 5) {
            memcpy(buf, validOobmsmGuid.data(), count);
        } else if (fd == 6) {
            memcpy(buf, validPunitGuid.data(), count);
        } else if (fd == 7) {
            switch (offset) {
            case 136:
            case 140:
                memcpy(buf, &mockEnergyCounter, count);
                break;
            default:
                break;
            }
        } else if (fd == 8) {
            switch (offset) {
            case 4:
                memcpy(buf, &mockXtalFrequency, count);
                break;
            case 1024:
                memcpy(buf, &mockTimestamp, count);
                break;
            case 1628:
            case 1640:
                memcpy(buf, &mockEnergyCounter, count);
                break;
            default:
                break;
            }
        }
        return count;
    });

    constexpr uint32_t mockEnergyCounter = 0xabcd;
    constexpr uint32_t mockXtalFrequency = 0xef;
    constexpr uint64_t mockTimestamp = 0xabef;
    constexpr double indexToXtalClockFrequencyMap[4] = {24, 19.2, 38.4, 25};

    pFsAccess->isTelemetryDataFilePresent = true;
    auto handles = getPowerHandles();
    EXPECT_EQ(bmgPowerHandleComponentCount, handles.size());

    for (auto handle : handles) {
        zes_power_properties_t properties = {};
        zes_power_ext_properties_t extProperties = {};
        properties.pNext = &extProperties;
        extProperties.stype = ZES_STRUCTURE_TYPE_POWER_EXT_PROPERTIES;
        EXPECT_EQ(ZE_RESULT_SUCCESS, zesPowerGetProperties(handle, &properties));

        zes_power_energy_counter_t energyCounter = {};
        const uint64_t timeStampInitial = SysmanDevice::getSysmanTimestamp();
        EXPECT_EQ(ZE_RESULT_SUCCESS, zesPowerGetEnergyCounter(handle, &energyCounter));

        if ((extProperties.domain == ZES_POWER_DOMAIN_CARD) || (extProperties.domain == ZES_POWER_DOMAIN_PACKAGE)) {
            // Card and Package energy counters are read from hwmon
            EXPECT_EQ(xeMockEnergyCounter, energyCounter.energy);
            EXPECT_GE(energyCounter.timestamp, timeStampInitial);
            continue;
        }

        const uint64_t expectedEnergyCounter = static_cast<uint64_t>(convertU18p14(mockEnergyCounter) * microFactor);
        EXPECT_EQ(expectedEnergyCounter, energyCounter.energy);

        const double timestamp = mockTimestamp / indexToXtalClockFrequencyMap[mockXtalFrequency & 0x3];
        const uint64_t expectedTimestamp = static_cast<uint64_t>(timestamp);
        EXPECT_EQ(expectedTimestamp, energyCounter.timestamp);
    }
}

constexpr uint32_t punitMockRawEnergyCounter = 0xabcd;
constexpr uint32_t punitMockXtalFrequency = 0xef;
constexpr uint64_t punitMockXtalCount = 0x1234abcdef; // Value beyond 32 bits to cover the 64 bit XTAL_COUNT read
// punitMockRawEnergyCounter in U18.14: 43981 / 2^14 J = 2.68438720703125 J, truncated to microjoules
constexpr uint64_t punitMockEnergyCounterInMicroJoules = 2684387u;
// punitMockXtalCount = 78193085935 ticks, punitMockXtalFrequency & 0x3 = 3 selects 25 MHz, truncated to microseconds
constexpr uint64_t punitMockTimestampInMicroSeconds = 3127723437u;
constexpr uint64_t punitMockRawMemoryEnergyCounter = 0x12345678abcdef01; // Non-zero upper and lower 32 bits for memory domain
// Sum of the U18.14 halves: 0xabcdef01 = 175927.73443603516 J and 0x12345678 = 18641.35107421875 J, truncated to microjoules
constexpr uint64_t punitMockMemoryEnergyCounterInMicroJoules = 194569085510u;

static ssize_t mockPreadPunitEnergyCounters(int fd, void *buf, size_t count, off_t offset) {
    uint64_t telemOffset = 0;
    std::string_view validOobmsmGuid = "";
    std::string_view validPunitGuid = "";

    if (defaultHwInfo->platform.eProductFamily == IGFX_BMG) {
        validOobmsmGuid = "0x5e2f8211";
        validPunitGuid = "0x1e2f8200";
    } else if (defaultHwInfo->platform.eProductFamily == IGFX_CRI) {
        validOobmsmGuid = "0x5e2fa230";
        validPunitGuid = "0x1e2fa030";
    }

    if (fd == 4) {
        memcpy(buf, &telemOffset, count);
    } else if (fd == 5) {
        memcpy(buf, validOobmsmGuid.data(), count);
    } else if (fd == 6) {
        memcpy(buf, validPunitGuid.data(), count);
    } else if (fd == 7) {
        switch (offset) {
        case 136:
        case 140:
            memcpy(buf, &punitMockRawEnergyCounter, count);
            break;
        default:
            break;
        }
    } else if (fd == 8) {
        switch (offset) {
        case 4:
            memcpy(buf, &punitMockXtalFrequency, count);
            break;
        case 512:
        case 1024:
            memcpy(buf, &punitMockXtalCount, count);
            break;
        case 44:
        case 48:
        case 52:
        case 1628:
        case 1640:
            memcpy(buf, &punitMockRawEnergyCounter, count);
            break;
        case 200: // CRI: 64 bit VRAM energy accumulator container, read as lower and upper 32 bits
        case 204:
            copyFromMockContainer(buf, count, offset, 200, punitMockRawMemoryEnergyCounter);
            break;
        default:
            break;
        }
    }
    return count;
}

TEST_P(SysmanXeProductHelperPowerTestBmgOrCri, GivenValidPowerHandlesWhenGettingPowerEnergyCounterThenAllValidValuesAreReturnedFromPunitPath) {

    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsStat)> mockStat(&NEO::SysCalls::sysCallsStat, &mockStatSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<bool> allowFakeDevicePathBackup(&NEO::SysCalls::allowFakeDevicePath, true);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, &mockPreadPunitEnergyCounters);

    pFsAccess->isTelemetryDataFilePresent = true;
    auto handles = getPowerHandles();
    EXPECT_EQ(bmgPowerHandleComponentCount, handles.size());

    for (auto handle : handles) {
        // Get the power domain for this handle
        zes_power_properties_t properties = {};
        zes_power_ext_properties_t extProperties = {};
        properties.pNext = &extProperties;
        extProperties.stype = ZES_STRUCTURE_TYPE_POWER_EXT_PROPERTIES;
        EXPECT_EQ(ZE_RESULT_SUCCESS, zesPowerGetProperties(handle, &properties));

        zes_power_energy_counter_t energyCounter = {};
        const uint64_t timeStampInitial = SysmanDevice::getSysmanTimestamp();
        EXPECT_EQ(ZE_RESULT_SUCCESS, zesPowerGetEnergyCounter(handle, &energyCounter));

        if ((extProperties.domain == ZES_POWER_DOMAIN_CARD) || (extProperties.domain == ZES_POWER_DOMAIN_PACKAGE)) {
            // Card and Package energy counters are read from hwmon
            EXPECT_EQ(xeMockEnergyCounter, energyCounter.energy);
            EXPECT_GE(energyCounter.timestamp, timeStampInitial);
            continue;
        }

        const bool isCriMemoryDomain = (defaultHwInfo->platform.eProductFamily == IGFX_CRI) && (extProperties.domain == ZES_POWER_DOMAIN_MEMORY);
        const uint64_t expectedEnergyCounter = isCriMemoryDomain ? punitMockMemoryEnergyCounterInMicroJoules : punitMockEnergyCounterInMicroJoules;
        EXPECT_EQ(expectedEnergyCounter, energyCounter.energy);
        EXPECT_EQ(punitMockTimestampInMicroSeconds, energyCounter.timestamp);
    }
}

// PUNIT rev 1 reports the 32 bit XTAL_COUNT_DIV1000: lower 32 bits of punitMockXtalCount (0x34abcdef) * 1000 ticks, & 0x3 = 3 selects 25 MHz
constexpr uint64_t punitRev1MockTimestampInMicroSeconds = 35346984280u;

static ssize_t mockPreadPunitRev1EnergyCounters(int fd, void *buf, size_t count, off_t offset) {
    constexpr uint64_t telemOffset = 0;
    constexpr std::string_view validOobmsmGuid = "0x5e2fa230";
    constexpr std::string_view validPunitRev1Guid = "0x1e2fa031";

    if (fd == 4) {
        memcpy(buf, &telemOffset, count);
    } else if (fd == 5) {
        memcpy(buf, validOobmsmGuid.data(), count);
    } else if (fd == 6) {
        memcpy(buf, validPunitRev1Guid.data(), count);
    } else if (fd == 8) {
        switch (offset) {
        case 4:
            memcpy(buf, &punitMockXtalFrequency, count);
            break;
        case 848:
            memcpy(buf, &punitMockXtalCount, count);
            break;
        case 44:
        case 48:
        case 52:
            memcpy(buf, &punitMockRawEnergyCounter, count);
            break;
        default:
            break;
        }
    }
    return count;
}

TEST_F(SysmanXeProductHelperPowerTestCri, GivenPunitRev1WhenGettingPowerEnergyCounterThenTimestampIsCalculatedFromXtalCountDiv1000) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsStat)> mockStat(&NEO::SysCalls::sysCallsStat, &mockStatSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<bool> allowFakeDevicePathBackup(&NEO::SysCalls::allowFakeDevicePath, true);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, &mockPreadPunitRev1EnergyCounters);

    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    for (auto powerDomain : {ZES_POWER_DOMAIN_CARD, ZES_POWER_DOMAIN_PACKAGE}) {
        zes_power_energy_counter_t energyCounter = {};
        EXPECT_EQ(ZE_RESULT_SUCCESS, pSysmanProductHelper->getPowerEnergyCounter(&energyCounter, pLinuxSysmanImp, powerDomain, 0u));
        EXPECT_EQ(punitMockEnergyCounterInMicroJoules, energyCounter.energy);
        EXPECT_EQ(punitRev1MockTimestampInMicroSeconds, energyCounter.timestamp);
    }
}

TEST_P(SysmanXeProductHelperPowerTestBmgOrCri, GivenTelemetryAvailableWhenCreatingPowerHandleForCardAndPackageDomainsThenPmtBasedPowerIsSupportedOnlyIfHwmonEnergyCounterIsNotReadable) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsStat)> mockStat(&NEO::SysCalls::sysCallsStat, &mockStatSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<bool> allowFakeDevicePathBackup(&NEO::SysCalls::allowFakeDevicePath, true);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, &mockPreadPunitEnergyCounters);
    pFsAccess->isTelemetryDataFilePresent = true;

    for (auto powerDomain : {ZES_POWER_DOMAIN_CARD, ZES_POWER_DOMAIN_PACKAGE}) {
        pFsAccess->energyCounterReadResult = ZE_RESULT_SUCCESS;
        auto pPowerImpWithReadableHwmon = std::make_unique<XePublicLinuxPowerImp>(pOsSysman, false, 0, powerDomain);
        EXPECT_FALSE(pPowerImpWithReadableHwmon->isPmtBasedPowerSupported);

        pFsAccess->energyCounterReadResult = ZE_RESULT_ERROR_NOT_AVAILABLE;
        auto pPowerImpWithUnreadableHwmon = std::make_unique<XePublicLinuxPowerImp>(pOsSysman, false, 0, powerDomain);
        EXPECT_TRUE(pPowerImpWithUnreadableHwmon->isPmtBasedPowerSupported);
    }
}

TEST_P(SysmanXeProductHelperPowerTestBmgOrCri, GivenHwmonEnergyCounterNotReadableDuringInitWhenGettingPowerEnergyCounterForCardAndPackageDomainsThenValuesAreReadFromPmt) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsStat)> mockStat(&NEO::SysCalls::sysCallsStat, &mockStatSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<bool> allowFakeDevicePathBackup(&NEO::SysCalls::allowFakeDevicePath, true);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, &mockPreadPunitEnergyCounters);

    pFsAccess->isTelemetryDataFilePresent = true;
    pFsAccess->energyCounterReadResult = ZE_RESULT_ERROR_NOT_AVAILABLE;

    for (auto powerDomain : {ZES_POWER_DOMAIN_CARD, ZES_POWER_DOMAIN_PACKAGE}) {
        auto pLinuxPowerImp = std::make_unique<XePublicLinuxPowerImp>(pOsSysman, false, 0, powerDomain);
        zes_power_energy_counter_t energyCounter = {};
        EXPECT_EQ(ZE_RESULT_SUCCESS, pLinuxPowerImp->getEnergyCounter(&energyCounter));
        EXPECT_EQ(punitMockEnergyCounterInMicroJoules, energyCounter.energy);
        EXPECT_EQ(punitMockTimestampInMicroSeconds, energyCounter.timestamp);
    }
}

TEST_P(SysmanXeProductHelperPowerTestBmgOrCri, GivenHwmonEnergyCounterReadableDuringInitAndReadFailsLaterWhenGettingPowerEnergyCounterForCardAndPackageDomainsThenErrorIsReturnedWithoutSwitchingToPmt) {
    for (auto powerDomain : {ZES_POWER_DOMAIN_CARD, ZES_POWER_DOMAIN_PACKAGE}) {
        pFsAccess->energyCounterReadResult = ZE_RESULT_SUCCESS;
        auto pLinuxPowerImp = std::make_unique<XePublicLinuxPowerImp>(pOsSysman, false, 0, powerDomain);
        pFsAccess->energyCounterReadResult = ZE_RESULT_ERROR_NOT_AVAILABLE;
        zes_power_energy_counter_t energyCounter = {};
        EXPECT_EQ(ZE_RESULT_ERROR_NOT_AVAILABLE, pLinuxPowerImp->getEnergyCounter(&energyCounter));
    }
}

TEST_P(SysmanXeProductHelperPowerTestBmgOrCri, GivenHwmonEnergyCounterReadFailsAndPmtBasedPowerNotSupportedWhenGettingPowerEnergyCounterForCardAndPackageDomainsThenErrorIsReturned) {
    pFsAccess->energyCounterReadResult = ZE_RESULT_ERROR_NOT_AVAILABLE;

    for (auto powerDomain : {ZES_POWER_DOMAIN_CARD, ZES_POWER_DOMAIN_PACKAGE}) {
        auto pLinuxPowerImp = std::make_unique<XePublicLinuxPowerImp>(pOsSysman, false, 0, powerDomain);
        zes_power_energy_counter_t energyCounter = {};
        EXPECT_EQ(ZE_RESULT_ERROR_NOT_AVAILABLE, pLinuxPowerImp->getEnergyCounter(&energyCounter));
    }
}

TEST_F(SysmanXeProductHelperPowerTestBmg, GivenValidPowerHandlesWithPmtBasedPowerNotSupportedButSysfsReadSucceedsWhenGettingPowerEnergyCounterThenValidPowerReadingsRetrievedFromSysfsNode) {
    std::vector<zes_power_domain_t> powerDomains = {ZES_POWER_DOMAIN_PACKAGE, ZES_POWER_DOMAIN_CARD};
    for (const auto &powerDomain : powerDomains) {
        zes_power_energy_counter_t energyCounter = {};
        std::unique_ptr<XePublicLinuxPowerImp> pLinuxPowerImp(new XePublicLinuxPowerImp(pOsSysman, false, 0, powerDomain));
        const uint64_t timeStampInitial = SysmanDevice::getSysmanTimestamp();
        EXPECT_EQ(ZE_RESULT_SUCCESS, pLinuxPowerImp->getEnergyCounter(&energyCounter));
        EXPECT_EQ(energyCounter.energy, xeMockEnergyCounter);
        EXPECT_GE(energyCounter.timestamp, timeStampInitial);
    }
}

TEST_F(SysmanXeProductHelperPowerTestBmg, GivenValidPowerHandleForPowerDomainsAndSysfsReadResultsForSustainedPowerLimitWhenGetLimitsExtIsCalledThenProperResultsAreReturned) {
    pFsAccess->isCardBurstPowerLimitFilePresent = false;
    pFsAccess->isPackageBurstPowerLimitFilePresent = false;
    pFsAccess->isCardCriticalPowerLimitFilePresent = false;
    pFsAccess->isPackageCriticalPowerLimitFilePresent = false;

    std::vector<zes_power_domain_t> powerDomains = {ZES_POWER_DOMAIN_CARD, ZES_POWER_DOMAIN_PACKAGE};

    for (auto powerDomain : powerDomains) {
        auto pPowerImp = std::make_unique<XePublicLinuxPowerImp>(pOsSysman, false, 0, powerDomain);

        for (ze_result_t sustainedLimitResult : {ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, ZE_RESULT_SUCCESS}) {
            for (ze_result_t sustainedLimitIntervalResult : {ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, ZE_RESULT_SUCCESS}) {
                pFsAccess->sustainedReadResult = sustainedLimitResult;
                pFsAccess->sustainedIntervalReadResult = sustainedLimitIntervalResult;

                uint32_t count = 0;
                EXPECT_EQ(ZE_RESULT_SUCCESS, pPowerImp->getLimitsExt(&count, nullptr));
                EXPECT_EQ(1u, count);

                std::vector<zes_power_limit_ext_desc_t> allLimits(count);
                ze_result_t expectedResult = sustainedLimitResult;

                EXPECT_EQ(expectedResult, pPowerImp->getLimitsExt(&count, allLimits.data()));

                if (sustainedLimitResult == ZE_RESULT_SUCCESS) {
                    EXPECT_EQ(allLimits[0].limit, static_cast<int32_t>(pFsAccess->sustainedPowerLimitVal / milliFactor));
                    EXPECT_EQ(allLimits[0].enabledStateLocked, true);
                    EXPECT_EQ(allLimits[0].intervalValueLocked, false);
                    EXPECT_EQ(allLimits[0].limitValueLocked, false);
                    EXPECT_EQ(allLimits[0].source, ZES_POWER_SOURCE_ANY);
                    EXPECT_EQ(allLimits[0].level, ZES_POWER_LEVEL_SUSTAINED);
                    EXPECT_EQ(allLimits[0].limitUnit, ZES_LIMIT_UNIT_POWER);
                    EXPECT_EQ(allLimits[0].interval, (sustainedLimitIntervalResult == ZE_RESULT_SUCCESS) ? pFsAccess->sustainedPowerLimitIntervalVal : -1);
                }
            }
        }
    }
}

TEST_F(SysmanXeProductHelperPowerTestBmg, GivenValidPowerHandleForPowerDomainsAndSysfsWriteResultsForSustainedPowerLimitIntervalWhenSetLimitsExtIsCalledThenProperResultsAreReturned) {
    pFsAccess->isCardBurstPowerLimitFilePresent = false;
    pFsAccess->isPackageBurstPowerLimitFilePresent = false;
    pFsAccess->isCardCriticalPowerLimitFilePresent = false;
    pFsAccess->isPackageCriticalPowerLimitFilePresent = false;

    std::vector<zes_power_domain_t> powerDomains = {ZES_POWER_DOMAIN_CARD, ZES_POWER_DOMAIN_PACKAGE};

    for (auto powerDomain : powerDomains) {
        auto pPowerImp = std::make_unique<XePublicLinuxPowerImp>(pOsSysman, false, 0, powerDomain);

        for (ze_result_t sustainedLimitIntervalResult : {ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, ZE_RESULT_SUCCESS}) {
            pFsAccess->sustainedIntervalWriteResult = sustainedLimitIntervalResult;

            uint32_t count = 0;

            EXPECT_EQ(ZE_RESULT_SUCCESS, pPowerImp->getLimitsExt(&count, nullptr));
            EXPECT_EQ(1u, count);

            std::vector<zes_power_limit_ext_desc_t> allLimits(count);
            const int32_t testSustainedLimitInterval = 100;

            EXPECT_EQ(ZE_RESULT_SUCCESS, pPowerImp->getLimitsExt(&count, allLimits.data()));
            EXPECT_EQ(allLimits[0].level, ZES_POWER_LEVEL_SUSTAINED);
            allLimits[0].interval = testSustainedLimitInterval;

            ze_result_t expectedResult = sustainedLimitIntervalResult;
            EXPECT_EQ(expectedResult, pPowerImp->setLimitsExt(&count, allLimits.data()));

            if (sustainedLimitIntervalResult == ZE_RESULT_SUCCESS) {
                EXPECT_EQ(allLimits[0].interval, testSustainedLimitInterval);
            }
        }
    }
}

TEST_F(SysmanXeProductHelperPowerTestBmg, GivenValidPowerHandleForPowerDomainsAndSysfsReadResultsForBurstPowerLimitWhenGetLimitsExtIsCalledThenProperResultsAreReturned) {
    pFsAccess->isCardSustainedPowerLimitFilePresent = false;
    pFsAccess->isPackageSustainedPowerLimitFilePresent = false;
    pFsAccess->isCardCriticalPowerLimitFilePresent = false;
    pFsAccess->isPackageCriticalPowerLimitFilePresent = false;

    std::vector<zes_power_domain_t> powerDomains = {ZES_POWER_DOMAIN_CARD, ZES_POWER_DOMAIN_PACKAGE};

    for (auto powerDomain : powerDomains) {
        auto pPowerImp = std::make_unique<XePublicLinuxPowerImp>(pOsSysman, false, 0, powerDomain);

        for (ze_result_t burstLimitResult : {ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, ZE_RESULT_SUCCESS}) {
            for (ze_result_t burstLimitIntervalResult : {ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, ZE_RESULT_SUCCESS}) {
                pFsAccess->burstReadResult = burstLimitResult;
                pFsAccess->burstIntervalReadResult = burstLimitIntervalResult;

                uint32_t count = 0;
                EXPECT_EQ(ZE_RESULT_SUCCESS, pPowerImp->getLimitsExt(&count, nullptr));
                EXPECT_EQ(1u, count);

                std::vector<zes_power_limit_ext_desc_t> allLimits(count);
                ze_result_t expectedResult = burstLimitResult;

                EXPECT_EQ(expectedResult, pPowerImp->getLimitsExt(&count, allLimits.data()));

                if (burstLimitResult == ZE_RESULT_SUCCESS) {
                    EXPECT_EQ(allLimits[0].limit, static_cast<int32_t>(pFsAccess->burstPowerLimitVal / milliFactor));
                    EXPECT_EQ(allLimits[0].enabledStateLocked, true);
                    EXPECT_EQ(allLimits[0].intervalValueLocked, false);
                    EXPECT_EQ(allLimits[0].limitValueLocked, false);
                    EXPECT_EQ(allLimits[0].source, ZES_POWER_SOURCE_ANY);
                    EXPECT_EQ(allLimits[0].level, ZES_POWER_LEVEL_BURST);
                    EXPECT_EQ(allLimits[0].limitUnit, ZES_LIMIT_UNIT_POWER);
                    EXPECT_EQ(allLimits[0].interval, (burstLimitIntervalResult == ZE_RESULT_SUCCESS) ? pFsAccess->burstPowerLimitIntervalVal : -1);
                }
            }
        }
    }
}

TEST_F(SysmanXeProductHelperPowerTestBmg, GivenValidPowerHandleForPowerDomainsAndSysfsWriteResultsForBurstPowerLimitIntervalWhenSetLimitsExtIsCalledThenProperResultsAreReturned) {
    pFsAccess->isCardSustainedPowerLimitFilePresent = false;
    pFsAccess->isPackageSustainedPowerLimitFilePresent = false;
    pFsAccess->isCardCriticalPowerLimitFilePresent = false;
    pFsAccess->isPackageCriticalPowerLimitFilePresent = false;

    std::vector<zes_power_domain_t> powerDomains = {ZES_POWER_DOMAIN_CARD, ZES_POWER_DOMAIN_PACKAGE};

    for (auto powerDomain : powerDomains) {
        auto pPowerImp = std::make_unique<XePublicLinuxPowerImp>(pOsSysman, false, 0, powerDomain);

        for (ze_result_t burstLimitIntervalResult : {ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, ZE_RESULT_SUCCESS}) {
            pFsAccess->burstIntervalWriteResult = burstLimitIntervalResult;

            uint32_t count = 0;

            EXPECT_EQ(ZE_RESULT_SUCCESS, pPowerImp->getLimitsExt(&count, nullptr));
            EXPECT_EQ(1u, count);

            std::vector<zes_power_limit_ext_desc_t> allLimits(count);
            const int32_t testBurstLimitInterval = 100;

            EXPECT_EQ(ZE_RESULT_SUCCESS, pPowerImp->getLimitsExt(&count, allLimits.data()));
            EXPECT_EQ(allLimits[0].level, ZES_POWER_LEVEL_BURST);
            allLimits[0].interval = testBurstLimitInterval;

            ze_result_t expectedResult = burstLimitIntervalResult;
            EXPECT_EQ(expectedResult, pPowerImp->setLimitsExt(&count, allLimits.data()));

            if (burstLimitIntervalResult == ZE_RESULT_SUCCESS) {
                EXPECT_EQ(allLimits[0].interval, testBurstLimitInterval);
            }
        }
    }
}

TEST_F(SysmanXeProductHelperPowerTestBmg, GivenValidPowerHandleForPowerDomainsAndSysfsReadResultsForPeakPowerLimitWhenGetLimitsExtIsCalledThenProperResultsAreReturned) {
    pFsAccess->isCardSustainedPowerLimitFilePresent = false;
    pFsAccess->isPackageSustainedPowerLimitFilePresent = false;
    pFsAccess->isCardBurstPowerLimitFilePresent = false;
    pFsAccess->isPackageBurstPowerLimitFilePresent = false;

    std::vector<zes_power_domain_t> powerDomains = {ZES_POWER_DOMAIN_CARD, ZES_POWER_DOMAIN_PACKAGE};

    for (auto powerDomain : powerDomains) {
        auto pPowerImp = std::make_unique<XePublicLinuxPowerImp>(pOsSysman, false, 0, powerDomain);

        for (ze_result_t criticalLimitResult : {ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, ZE_RESULT_SUCCESS}) {
            pFsAccess->criticalReadResult = criticalLimitResult;

            uint32_t count = 0;
            EXPECT_EQ(ZE_RESULT_SUCCESS, pPowerImp->getLimitsExt(&count, nullptr));
            EXPECT_EQ(1u, count);

            std::vector<zes_power_limit_ext_desc_t> allLimits(count);
            ze_result_t expectedResult = criticalLimitResult;

            EXPECT_EQ(expectedResult, pPowerImp->getLimitsExt(&count, allLimits.data()));

            if (criticalLimitResult == ZE_RESULT_SUCCESS) {
                EXPECT_EQ(allLimits[0].limit, static_cast<int32_t>(pFsAccess->criticalPowerLimitVal / milliFactor));
                EXPECT_EQ(allLimits[0].enabledStateLocked, true);
                EXPECT_EQ(allLimits[0].intervalValueLocked, true);
                EXPECT_EQ(allLimits[0].limitValueLocked, false);
                EXPECT_EQ(allLimits[0].source, ZES_POWER_SOURCE_ANY);
                EXPECT_EQ(allLimits[0].level, ZES_POWER_LEVEL_PEAK);
                EXPECT_EQ(allLimits[0].limitUnit, ZES_LIMIT_UNIT_POWER);
                EXPECT_EQ(allLimits[0].interval, 0);
            }
        }
    }
}

TEST_F(SysmanXeProductHelperPowerTestBmg, GivenValidPowerHandleForPowerDomainsAndSysfsReadSucceedsForAllLimitsWhenGetLimitsExtIsCalledThenProperLimitValuesAreReturned) {

    std::vector<zes_power_domain_t> powerDomains = {ZES_POWER_DOMAIN_CARD, ZES_POWER_DOMAIN_PACKAGE};

    for (auto powerDomain : powerDomains) {
        auto pPowerImp = std::make_unique<XePublicLinuxPowerImp>(pOsSysman, false, 0, powerDomain);

        uint32_t count = 0;
        EXPECT_EQ(ZE_RESULT_SUCCESS, pPowerImp->getLimitsExt(&count, nullptr));
        EXPECT_EQ(bmgPowerLimitSupportedCount, count);

        std::vector<zes_power_limit_ext_desc_t> allLimits(count);
        EXPECT_EQ(ZE_RESULT_SUCCESS, pPowerImp->getLimitsExt(&count, allLimits.data()));

        uint8_t index = 0;
        EXPECT_EQ(allLimits[index].limit, static_cast<int32_t>(pFsAccess->sustainedPowerLimitVal / milliFactor));
        EXPECT_EQ(allLimits[index].enabledStateLocked, true);
        EXPECT_EQ(allLimits[index].intervalValueLocked, false);
        EXPECT_EQ(allLimits[index].limitValueLocked, false);
        EXPECT_EQ(allLimits[index].source, ZES_POWER_SOURCE_ANY);
        EXPECT_EQ(allLimits[index].level, ZES_POWER_LEVEL_SUSTAINED);
        EXPECT_EQ(allLimits[index].limitUnit, ZES_LIMIT_UNIT_POWER);
        EXPECT_EQ(allLimits[index].interval, pFsAccess->sustainedPowerLimitIntervalVal);

        index++;
        EXPECT_EQ(allLimits[index].limit, static_cast<int32_t>(pFsAccess->burstPowerLimitVal / milliFactor));
        EXPECT_EQ(allLimits[index].enabledStateLocked, true);
        EXPECT_EQ(allLimits[index].intervalValueLocked, false);
        EXPECT_EQ(allLimits[index].limitValueLocked, false);
        EXPECT_EQ(allLimits[index].source, ZES_POWER_SOURCE_ANY);
        EXPECT_EQ(allLimits[index].level, ZES_POWER_LEVEL_BURST);
        EXPECT_EQ(allLimits[index].limitUnit, ZES_LIMIT_UNIT_POWER);
        EXPECT_EQ(allLimits[index].interval, pFsAccess->burstPowerLimitIntervalVal);

        index++;
        EXPECT_EQ(allLimits[index].limit, static_cast<int32_t>(pFsAccess->criticalPowerLimitVal / milliFactor));
        EXPECT_EQ(allLimits[index].enabledStateLocked, true);
        EXPECT_EQ(allLimits[index].intervalValueLocked, true);
        EXPECT_EQ(allLimits[index].limitValueLocked, false);
        EXPECT_EQ(allLimits[index].source, ZES_POWER_SOURCE_ANY);
        EXPECT_EQ(allLimits[index].level, ZES_POWER_LEVEL_PEAK);
        EXPECT_EQ(allLimits[index].limitUnit, ZES_LIMIT_UNIT_POWER);
        EXPECT_EQ(allLimits[index].interval, 0);
    }
}

TEST_F(SysmanXeProductHelperPowerTestBmg, GivenValidPowerHandleForPowerDomainAndSysfsWriteResultsForPowerLimitsWhenSetLimitsExtIsCalledThenProperResultsAreReturned) {
    std::vector<zes_power_domain_t> powerDomains = {ZES_POWER_DOMAIN_CARD, ZES_POWER_DOMAIN_PACKAGE};

    for (auto powerDomain : powerDomains) {
        auto pPowerImp = std::make_unique<XePublicLinuxPowerImp>(pOsSysman, false, 0, powerDomain);

        uint32_t count = 0u;
        EXPECT_EQ(ZE_RESULT_SUCCESS, pPowerImp->getLimitsExt(&count, nullptr));
        EXPECT_EQ(bmgPowerLimitSupportedCount, count);

        for (ze_result_t sustainedLimitResult : {ZE_RESULT_ERROR_NOT_AVAILABLE, ZE_RESULT_SUCCESS}) {
            for (ze_result_t burstLimitResult : {ZE_RESULT_ERROR_NOT_AVAILABLE, ZE_RESULT_SUCCESS}) {
                for (ze_result_t peakLimitResult : {ZE_RESULT_ERROR_NOT_AVAILABLE, ZE_RESULT_SUCCESS}) {
                    pFsAccess->sustainedReadResult = sustainedLimitResult;
                    pFsAccess->burstReadResult = burstLimitResult;
                    pFsAccess->criticalReadResult = peakLimitResult;
                    pFsAccess->sustainedWriteResult = sustainedLimitResult;
                    pFsAccess->burstWriteResult = burstLimitResult;
                    pFsAccess->criticalWriteResult = peakLimitResult;

                    ze_result_t expectedResult = ((sustainedLimitResult == ZE_RESULT_SUCCESS) && (burstLimitResult == ZE_RESULT_SUCCESS) && (peakLimitResult == ZE_RESULT_SUCCESS))
                                                     ? ZE_RESULT_SUCCESS
                                                     : ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
                    std::vector<zes_power_limit_ext_desc_t> allLimits(count);
                    EXPECT_EQ(expectedResult, pPowerImp->getLimitsExt(&count, allLimits.data()));

                    uint8_t index = 0;
                    const uint64_t testLimit = 400000;
                    const int32_t testSustainedLimitInterval = 500;
                    const int32_t testBurstLimitInterval = 1000;

                    if (sustainedLimitResult == ZE_RESULT_SUCCESS) {
                        allLimits[index].limit = testLimit;
                        allLimits[index].interval = testSustainedLimitInterval;
                        index++;
                    }
                    if (burstLimitResult == ZE_RESULT_SUCCESS) {
                        allLimits[index].limit = testLimit;
                        allLimits[index].interval = testBurstLimitInterval;
                        index++;
                    }
                    if (peakLimitResult == ZE_RESULT_SUCCESS) {
                        allLimits[index].limit = testLimit;
                        index++;
                    }

                    EXPECT_EQ(expectedResult, pPowerImp->setLimitsExt(&count, allLimits.data()));
                    EXPECT_EQ(expectedResult, pPowerImp->getLimitsExt(&count, allLimits.data()));

                    index = 0;
                    if (sustainedLimitResult == ZE_RESULT_SUCCESS) {
                        EXPECT_EQ(allLimits[index].limit, static_cast<int32_t>(testLimit));
                        EXPECT_EQ(allLimits[index].interval, testSustainedLimitInterval);
                        index++;
                    }
                    if (burstLimitResult == ZE_RESULT_SUCCESS) {
                        EXPECT_EQ(allLimits[index].limit, static_cast<int32_t>(testLimit));
                        EXPECT_EQ(allLimits[index].interval, testBurstLimitInterval);
                        index++;
                    }
                    if (peakLimitResult == ZE_RESULT_SUCCESS) {
                        EXPECT_EQ(allLimits[index].limit, static_cast<int32_t>(testLimit));
                        index++;
                    }
                }
            }
        }
    }
}

TEST_F(SysmanXeProductHelperPowerTestBmg, GivenValidPowerHandleWhenCallingGetPowerLimitsExtWithLimitedCountThenOnlyRequestedNumberOfLimitsAreReturned) {
    std::vector<zes_power_domain_t> powerDomains = {ZES_POWER_DOMAIN_CARD, ZES_POWER_DOMAIN_PACKAGE};

    for (auto powerDomain : powerDomains) {
        auto pPowerImp = std::make_unique<XePublicLinuxPowerImp>(pOsSysman, false, 0, powerDomain);

        // Request only 1 limit when 3 are available
        uint32_t requestedCount = 1;
        std::vector<zes_power_limit_ext_desc_t> limits(requestedCount);
        EXPECT_EQ(ZE_RESULT_SUCCESS, pPowerImp->getLimitsExt(&requestedCount, limits.data()));
        EXPECT_EQ(requestedCount, 1u);
        EXPECT_EQ(limits[0].level, ZES_POWER_LEVEL_SUSTAINED);

        // Request only 2 limits when 3 are available
        requestedCount = 2;
        limits.resize(requestedCount);
        EXPECT_EQ(ZE_RESULT_SUCCESS, pPowerImp->getLimitsExt(&requestedCount, limits.data()));
        EXPECT_EQ(requestedCount, 2u);
        EXPECT_EQ(limits[0].level, ZES_POWER_LEVEL_SUSTAINED);
        EXPECT_EQ(limits[1].level, ZES_POWER_LEVEL_BURST);
    }
}

TEST_F(SysmanXeProductHelperPowerTestBmg, GivenValidPowerHandleWhenCallingGetPowerLimitsExtWithCountGreaterThanAvailableThenAllAvailableLimitsAreReturned) {
    std::vector<zes_power_domain_t> powerDomains = {ZES_POWER_DOMAIN_CARD, ZES_POWER_DOMAIN_PACKAGE};

    for (auto powerDomain : powerDomains) {
        auto pPowerImp = std::make_unique<XePublicLinuxPowerImp>(pOsSysman, false, 0, powerDomain);

        // Request more limits than available
        uint32_t requestedCount = 10;
        std::vector<zes_power_limit_ext_desc_t> limits(requestedCount);
        EXPECT_EQ(ZE_RESULT_SUCCESS, pPowerImp->getLimitsExt(&requestedCount, limits.data()));
        EXPECT_EQ(requestedCount, bmgPowerLimitSupportedCount);
        EXPECT_EQ(limits[0].level, ZES_POWER_LEVEL_SUSTAINED);
        EXPECT_EQ(limits[1].level, ZES_POWER_LEVEL_BURST);
        EXPECT_EQ(limits[2].level, ZES_POWER_LEVEL_PEAK);
    }
}

TEST_F(SysmanXeProductHelperPowerTestBmg, GivenValidPowerHandleWhenCallingGetPowerLimitsExtWithLimitedCountAndOnlySustainedAvailableThenOnlyRequestedNumberOfLimitsAreReturned) {
    pFsAccess->isCardBurstPowerLimitFilePresent = false;
    pFsAccess->isPackageBurstPowerLimitFilePresent = false;
    pFsAccess->isCardCriticalPowerLimitFilePresent = false;
    pFsAccess->isPackageCriticalPowerLimitFilePresent = false;

    std::vector<zes_power_domain_t> powerDomains = {ZES_POWER_DOMAIN_CARD, ZES_POWER_DOMAIN_PACKAGE};

    for (auto powerDomain : powerDomains) {
        auto pPowerImp = std::make_unique<XePublicLinuxPowerImp>(pOsSysman, false, 0, powerDomain);

        // Get total available limits (only sustained)
        uint32_t totalLimitCount = 0;
        EXPECT_EQ(ZE_RESULT_SUCCESS, pPowerImp->getLimitsExt(&totalLimitCount, nullptr));
        EXPECT_EQ(totalLimitCount, 1u);

        // Request 1 limit
        uint32_t requestedCount = 1;
        std::vector<zes_power_limit_ext_desc_t> limits(requestedCount);
        EXPECT_EQ(ZE_RESULT_SUCCESS, pPowerImp->getLimitsExt(&requestedCount, limits.data()));
        EXPECT_EQ(requestedCount, 1u);
        EXPECT_EQ(limits[0].level, ZES_POWER_LEVEL_SUSTAINED);

        // Request more than available
        requestedCount = 5;
        limits.resize(requestedCount);
        EXPECT_EQ(ZE_RESULT_SUCCESS, pPowerImp->getLimitsExt(&requestedCount, limits.data()));
        EXPECT_EQ(requestedCount, 1u);
        EXPECT_EQ(limits[0].level, ZES_POWER_LEVEL_SUSTAINED);
    }
}

TEST_F(SysmanXeProductHelperPowerTestBmg, GivenValidPowerHandleWhenCallingGetPowerLimitsExtWithLimitedCountAndOnlyBurstAvailableThenOnlyRequestedNumberOfLimitsAreReturned) {
    pFsAccess->isCardSustainedPowerLimitFilePresent = false;
    pFsAccess->isPackageSustainedPowerLimitFilePresent = false;
    pFsAccess->isCardCriticalPowerLimitFilePresent = false;
    pFsAccess->isPackageCriticalPowerLimitFilePresent = false;

    std::vector<zes_power_domain_t> powerDomains = {ZES_POWER_DOMAIN_CARD, ZES_POWER_DOMAIN_PACKAGE};

    for (auto powerDomain : powerDomains) {
        auto pPowerImp = std::make_unique<XePublicLinuxPowerImp>(pOsSysman, false, 0, powerDomain);

        // Get total available limits (only burst)
        uint32_t totalLimitCount = 0;
        EXPECT_EQ(ZE_RESULT_SUCCESS, pPowerImp->getLimitsExt(&totalLimitCount, nullptr));
        EXPECT_EQ(totalLimitCount, 1u);

        // Request 1 limit
        uint32_t requestedCount = 1;
        std::vector<zes_power_limit_ext_desc_t> limits(requestedCount);
        EXPECT_EQ(ZE_RESULT_SUCCESS, pPowerImp->getLimitsExt(&requestedCount, limits.data()));
        EXPECT_EQ(requestedCount, 1u);
        EXPECT_EQ(limits[0].level, ZES_POWER_LEVEL_BURST);

        // Request more than available
        requestedCount = 5;
        limits.resize(requestedCount);
        EXPECT_EQ(ZE_RESULT_SUCCESS, pPowerImp->getLimitsExt(&requestedCount, limits.data()));
        EXPECT_EQ(requestedCount, 1u);
        EXPECT_EQ(limits[0].level, ZES_POWER_LEVEL_BURST);
    }
}

TEST_F(SysmanXeProductHelperPowerTestBmg, GivenValidPowerHandleWhenCallingGetPowerLimitsExtWithLimitedCountAndOnlyPeakAvailableThenOnlyRequestedNumberOfLimitsAreReturned) {
    pFsAccess->isCardSustainedPowerLimitFilePresent = false;
    pFsAccess->isPackageSustainedPowerLimitFilePresent = false;
    pFsAccess->isCardBurstPowerLimitFilePresent = false;
    pFsAccess->isPackageBurstPowerLimitFilePresent = false;

    std::vector<zes_power_domain_t> powerDomains = {ZES_POWER_DOMAIN_CARD, ZES_POWER_DOMAIN_PACKAGE};

    for (auto powerDomain : powerDomains) {
        auto pPowerImp = std::make_unique<XePublicLinuxPowerImp>(pOsSysman, false, 0, powerDomain);

        // Get total available limits (only peak)
        uint32_t totalLimitCount = 0;
        EXPECT_EQ(ZE_RESULT_SUCCESS, pPowerImp->getLimitsExt(&totalLimitCount, nullptr));

        // Request 1 limit
        uint32_t requestedCount = 1;
        std::vector<zes_power_limit_ext_desc_t> limits(requestedCount);
        EXPECT_EQ(ZE_RESULT_SUCCESS, pPowerImp->getLimitsExt(&requestedCount, limits.data()));
        EXPECT_EQ(requestedCount, 1u);
        EXPECT_EQ(limits[0].level, ZES_POWER_LEVEL_PEAK);

        // Request more than available
        requestedCount = 5;
        limits.resize(requestedCount);
        EXPECT_EQ(ZE_RESULT_SUCCESS, pPowerImp->getLimitsExt(&requestedCount, limits.data()));
        EXPECT_EQ(requestedCount, 1u);
        EXPECT_EQ(limits[0].level, ZES_POWER_LEVEL_PEAK);
    }
}

TEST_F(SysmanXeProductHelperPowerTestBmg, GivenValidPowerHandleWhenCallingGetPowerLimitsExtWithLimitedCountAndSustainedAndBurstAvailableThenOnlyRequestedNumberOfLimitsAreReturned) {
    pFsAccess->isCardCriticalPowerLimitFilePresent = false;
    pFsAccess->isPackageCriticalPowerLimitFilePresent = false;

    std::vector<zes_power_domain_t> powerDomains = {ZES_POWER_DOMAIN_CARD, ZES_POWER_DOMAIN_PACKAGE};

    for (auto powerDomain : powerDomains) {
        auto pPowerImp = std::make_unique<XePublicLinuxPowerImp>(pOsSysman, false, 0, powerDomain);

        // Get total available limits (sustained and burst)
        uint32_t totalLimitCount = 0;
        EXPECT_EQ(ZE_RESULT_SUCCESS, pPowerImp->getLimitsExt(&totalLimitCount, nullptr));
        EXPECT_EQ(totalLimitCount, 2u);

        // Request 1 limit
        uint32_t requestedCount = 1;
        std::vector<zes_power_limit_ext_desc_t> limits(requestedCount);
        EXPECT_EQ(ZE_RESULT_SUCCESS, pPowerImp->getLimitsExt(&requestedCount, limits.data()));
        EXPECT_EQ(requestedCount, 1u);
        EXPECT_EQ(limits[0].level, ZES_POWER_LEVEL_SUSTAINED);

        // Request 2 limits
        requestedCount = 2;
        limits.resize(requestedCount);
        EXPECT_EQ(ZE_RESULT_SUCCESS, pPowerImp->getLimitsExt(&requestedCount, limits.data()));
        EXPECT_EQ(requestedCount, 2u);
        EXPECT_EQ(limits[0].level, ZES_POWER_LEVEL_SUSTAINED);
        EXPECT_EQ(limits[1].level, ZES_POWER_LEVEL_BURST);

        // Request more than available
        requestedCount = 5;
        limits.resize(requestedCount);
        EXPECT_EQ(ZE_RESULT_SUCCESS, pPowerImp->getLimitsExt(&requestedCount, limits.data()));
        EXPECT_EQ(requestedCount, 2u);
        EXPECT_EQ(limits[0].level, ZES_POWER_LEVEL_SUSTAINED);
        EXPECT_EQ(limits[1].level, ZES_POWER_LEVEL_BURST);
    }
}

TEST_F(SysmanXeProductHelperPowerTestCri, GivenValidPowerHandleWhenCallingGetPropertiesThenVerifyCorrectValuesAreReturned) {
    auto handles = getPowerHandles();
    for (auto handle : handles) {
        ASSERT_NE(nullptr, handle);

        zes_power_properties_t properties = {};
        EXPECT_EQ(ZE_RESULT_SUCCESS, zesPowerGetProperties(handle, &properties));
        EXPECT_EQ(static_cast<int32_t>(xeMockDefaultPowerLimitVal / milliFactor), properties.defaultLimit);
        EXPECT_EQ(static_cast<int32_t>(xeMockDefaultPowerLimitVal / milliFactor), properties.maxLimit);
        EXPECT_EQ(static_cast<int32_t>((xeMockDefaultPowerLimitVal / milliFactor) * minPowerLimitFactor), properties.minLimit);
    }
}

TEST_F(SysmanXeProductHelperPowerTestCri, GivenDefaultPowerLimitReadFailsWhenCallingGetPropertiesThenDefaultMinAndMaxLimitsAreReturnedAsUnsupported) {
    pFsAccess->defaultReadResult = ZE_RESULT_ERROR_NOT_AVAILABLE;
    auto handles = getPowerHandles();
    for (auto handle : handles) {
        ASSERT_NE(nullptr, handle);

        zes_power_properties_t properties = {};
        EXPECT_EQ(ZE_RESULT_SUCCESS, zesPowerGetProperties(handle, &properties));
        EXPECT_EQ(-1, properties.defaultLimit);
        EXPECT_EQ(-1, properties.maxLimit);
        EXPECT_EQ(-1, properties.minLimit);
    }
}

using SysmanXeProductHelperPowerTestNotCRI = SysmanPlatformParamFixture<SysmanXeProductHelperPowerTest>;
SYSMAN_INSTANTIATE_FOR_PRODUCTS(SysmanXeProductHelperPowerTestNotCRI, IsNotCRI);

TEST_P(SysmanXeProductHelperPowerTestNotCRI, GivenValidProductHelperHandleWhenCallingGetAndSetLimitsExt2ThenUnsupportedFeatureErrorIsReturned) {
    auto handles = getPowerHandles();
    for (auto handle : handles) {
        ASSERT_NE(nullptr, handle);
        uint32_t limit = 0u;
        EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, zesPowerGetLimitsExt2(handle, &limit));

        uint32_t testLimit = 100u;
        EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, zesPowerSetLimitsExt2(handle, testLimit));
    }
}

TEST_F(SysmanXeProductHelperPowerTestCri, GivenVariousPowerLimitFileExistanceStatesWhenGetLimitsExt2IsCalledThenCorrectValuesAreReturnedForCardAndPackageDomains) {
    std::vector<zes_power_domain_t> powerDomains = {ZES_POWER_DOMAIN_CARD, ZES_POWER_DOMAIN_PACKAGE};
    for (auto powerDomain : powerDomains) {
        // Loop through all combinations of PL1 (sustained) and PL2 (burst) file existences
        for (bool sustainedLimitFilePresent : {false, true}) {
            for (bool burstLimitFilePresent : {false, true}) {
                // Set the file existence flags based on the current combination
                pFsAccess->isCardSustainedPowerLimitFilePresent = sustainedLimitFilePresent;
                pFsAccess->isCardBurstPowerLimitFilePresent = burstLimitFilePresent;
                pFsAccess->isPackageSustainedPowerLimitFilePresent = sustainedLimitFilePresent;
                pFsAccess->isPackageBurstPowerLimitFilePresent = burstLimitFilePresent;

                auto pPowerImp = std::make_unique<XePublicLinuxPowerImp>(pOsSysman, false, 0, powerDomain);

                for (ze_result_t sustainedLimitResult : {ZE_RESULT_ERROR_NOT_AVAILABLE, ZE_RESULT_SUCCESS}) {
                    for (ze_result_t burstLimitResult : {ZE_RESULT_ERROR_NOT_AVAILABLE, ZE_RESULT_SUCCESS}) {
                        // Set the Read/Write results based on the current combination
                        pFsAccess->sustainedReadResult = sustainedLimitResult;
                        pFsAccess->burstReadResult = burstLimitResult;
                        pFsAccess->sustainedWriteResult = sustainedLimitResult;
                        pFsAccess->burstWriteResult = burstLimitResult;

                        ze_result_t expectedResult = ZE_RESULT_ERROR_DEPENDENCY_UNAVAILABLE;

                        if (sustainedLimitFilePresent) {
                            expectedResult = (sustainedLimitResult == ZE_RESULT_SUCCESS) ? ZE_RESULT_SUCCESS : ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
                        } else if (burstLimitFilePresent) {
                            expectedResult = (burstLimitResult == ZE_RESULT_SUCCESS) ? ZE_RESULT_SUCCESS : ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
                        }

                        uint32_t limit = 0;
                        ze_result_t result = pPowerImp->getLimitsExt2(&limit);
                        EXPECT_EQ(expectedResult, result);

                        if (result != ZE_RESULT_SUCCESS) {
                            continue;
                        }

                        if (sustainedLimitFilePresent && (sustainedLimitResult == ZE_RESULT_SUCCESS)) {
                            EXPECT_EQ(static_cast<uint32_t>(pFsAccess->sustainedPowerLimitVal / milliFactor), limit);
                        } else if (burstLimitFilePresent && (burstLimitResult == ZE_RESULT_SUCCESS)) {
                            EXPECT_EQ(static_cast<uint32_t>(pFsAccess->burstPowerLimitVal / milliFactor), limit);
                        }
                    }
                }
            }
        }
    }
}

TEST_F(SysmanXeProductHelperPowerTestCri, GivenVariousPowerLimitFileExistanceStatesWhenSetLimitsExt2IsCalledThenSuccessIsReturned) {
    std::vector<zes_power_domain_t> powerDomains = {ZES_POWER_DOMAIN_CARD, ZES_POWER_DOMAIN_PACKAGE};
    for (auto powerDomain : powerDomains) {
        for (bool sustainedLimitFilePresent : {false, true}) {
            for (bool burstLimitFilePresent : {false, true}) {
                for (bool criticalLimitFilePresent : {false, true}) {
                    // Set the file existence flags based on the current combination
                    pFsAccess->isCardSustainedPowerLimitFilePresent = sustainedLimitFilePresent;
                    pFsAccess->isCardBurstPowerLimitFilePresent = burstLimitFilePresent;
                    pFsAccess->isCardCriticalPowerLimitFilePresent = criticalLimitFilePresent;
                    pFsAccess->isPackageSustainedPowerLimitFilePresent = sustainedLimitFilePresent;
                    pFsAccess->isPackageBurstPowerLimitFilePresent = burstLimitFilePresent;

                    ze_result_t expectedReasult = ZE_RESULT_ERROR_DEPENDENCY_UNAVAILABLE;
                    if ((powerDomain == ZES_POWER_DOMAIN_CARD) && (sustainedLimitFilePresent || burstLimitFilePresent || criticalLimitFilePresent)) {
                        expectedReasult = ZE_RESULT_SUCCESS;
                    } else if ((powerDomain == ZES_POWER_DOMAIN_PACKAGE) && (sustainedLimitFilePresent || burstLimitFilePresent)) {
                        expectedReasult = ZE_RESULT_SUCCESS;
                    }

                    auto pPowerImp = std::make_unique<XePublicLinuxPowerImp>(pOsSysman, false, 0, powerDomain);
                    uint32_t testLimit = 300u; // 300 Watts
                    EXPECT_EQ(expectedReasult, pPowerImp->setLimitsExt2(testLimit));
                }
            }
        }
    }
}

TEST_F(SysmanXeProductHelperPowerTestCri, GivenVariousPowerLimitFileReadStatusesWhenSetLimitsExt2IsCalledThenCorrectValuesAreAppliedForCardAndPackageDomains) {
    std::vector<zes_power_domain_t> powerDomains = {ZES_POWER_DOMAIN_CARD, ZES_POWER_DOMAIN_PACKAGE};
    for (auto powerDomain : powerDomains) {

        // Loop through all combinations of PL1, PL2, and PsysCRIT file Read statuses
        for (ze_result_t sustainedLimitResult : {ZE_RESULT_ERROR_NOT_AVAILABLE, ZE_RESULT_SUCCESS}) {
            for (ze_result_t burstLimitResult : {ZE_RESULT_ERROR_NOT_AVAILABLE, ZE_RESULT_SUCCESS}) {
                for (ze_result_t peakLimitResult : {ZE_RESULT_ERROR_NOT_AVAILABLE, ZE_RESULT_SUCCESS}) {
                    pFsAccess->sustainedReadResult = sustainedLimitResult;
                    pFsAccess->burstReadResult = burstLimitResult;
                    pFsAccess->criticalReadResult = peakLimitResult;
                    pFsAccess->sustainedWriteResult = sustainedLimitResult;
                    pFsAccess->burstWriteResult = burstLimitResult;
                    pFsAccess->criticalWriteResult = peakLimitResult;

                    ze_result_t expectedResult = ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
                    if (powerDomain == ZES_POWER_DOMAIN_CARD) {
                        // For CARD domain, setting limit is supported only if either of PL1, PL2 or Critical files is present
                        if (sustainedLimitResult == ZE_RESULT_SUCCESS && burstLimitResult == ZE_RESULT_SUCCESS && peakLimitResult == ZE_RESULT_SUCCESS) {
                            expectedResult = ZE_RESULT_SUCCESS;
                        }
                    } else if (powerDomain == ZES_POWER_DOMAIN_PACKAGE) {
                        // For PACKAGE domain, setting limit is supported only if either of PL1 and PL2 files is present
                        if (sustainedLimitResult == ZE_RESULT_SUCCESS && burstLimitResult == ZE_RESULT_SUCCESS) {
                            expectedResult = ZE_RESULT_SUCCESS;
                        }
                    }

                    auto pPowerImp = std::make_unique<XePublicLinuxPowerImp>(pOsSysman, false, 0, powerDomain);
                    uint32_t testLimit = 300u; // 300 Watts
                    EXPECT_EQ(expectedResult, pPowerImp->setLimitsExt2(testLimit));
                    if (expectedResult != ZE_RESULT_SUCCESS) {
                        continue;
                    }

                    uint32_t testLimitRetrieved = 0;
                    EXPECT_EQ(ZE_RESULT_SUCCESS, pPowerImp->getLimitsExt2(&testLimitRetrieved));

                    if (sustainedLimitResult == ZE_RESULT_SUCCESS) {
                        EXPECT_EQ(static_cast<uint32_t>(pFsAccess->sustainedPowerLimitVal / milliFactor), testLimitRetrieved);
                    } else if (burstLimitResult == ZE_RESULT_SUCCESS) {
                        EXPECT_EQ(static_cast<uint32_t>(pFsAccess->burstPowerLimitVal / milliFactor), testLimitRetrieved);
                    }
                }
            }
        }
    }
}

TEST_F(SysmanXeProductHelperPowerTestCri, GivenCardDomainAndOnlyCriticalLimitFilePresentWhenSetLimitsExt2IsCalledThenCriticalLimitIsUpdatedWithMultiplier) {
    pFsAccess->isCardSustainedPowerLimitFilePresent = false;
    pFsAccess->isCardBurstPowerLimitFilePresent = false;
    pFsAccess->isCardCriticalPowerLimitFilePresent = true;

    auto pPowerImp = std::make_unique<XePublicLinuxPowerImp>(pOsSysman, false, 0, ZES_POWER_DOMAIN_CARD);

    constexpr uint32_t testLimit = 300u;
    const uint64_t convertedLimit = (static_cast<uint64_t>(testLimit) / milliFactor) * criticalLimitMultiplyFactor;
    const uint64_t expectedLimit = std::max(convertedLimit, xeMockMinPowerLimitVal);
    const uint64_t sustainedLimitBeforeSet = pFsAccess->sustainedPowerLimitVal;
    const uint64_t burstLimitBeforeSet = pFsAccess->burstPowerLimitVal;

    EXPECT_EQ(ZE_RESULT_SUCCESS, pPowerImp->setLimitsExt2(testLimit));
    EXPECT_EQ(expectedLimit, pFsAccess->criticalPowerLimitVal);
    EXPECT_EQ(sustainedLimitBeforeSet, pFsAccess->sustainedPowerLimitVal);
    EXPECT_EQ(burstLimitBeforeSet, pFsAccess->burstPowerLimitVal);
}

TEST_F(SysmanXeProductHelperPowerTestCri, GivenCardDomainAndCriticalLimitWriteFailsWhenSetLimitsExt2IsCalledThenMappedErrorIsReturned) {
    pFsAccess->isCardSustainedPowerLimitFilePresent = false;
    pFsAccess->isCardBurstPowerLimitFilePresent = false;
    pFsAccess->isCardCriticalPowerLimitFilePresent = true;
    pFsAccess->criticalWriteResult = ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS;

    auto pPowerImp = std::make_unique<XePublicLinuxPowerImp>(pOsSysman, false, 0, ZES_POWER_DOMAIN_CARD);

    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pPowerImp->setLimitsExt2(300u));
}

TEST_F(SysmanXeProductHelperPowerTestCri, GivenPackageDomainAndOnlyCriticalLimitFilePresentWhenSetLimitsExt2IsCalledThenDependencyUnavailableIsReturned) {
    pFsAccess->isPackageSustainedPowerLimitFilePresent = false;
    pFsAccess->isPackageBurstPowerLimitFilePresent = false;
    pFsAccess->isPackageCriticalPowerLimitFilePresent = true;

    auto pPowerImp = std::make_unique<XePublicLinuxPowerImp>(pOsSysman, false, 0, ZES_POWER_DOMAIN_PACKAGE);
    const uint64_t criticalLimitBeforeSet = pFsAccess->criticalPowerLimitVal;

    EXPECT_EQ(ZE_RESULT_ERROR_DEPENDENCY_UNAVAILABLE, pPowerImp->setLimitsExt2(300u));
    EXPECT_EQ(criticalLimitBeforeSet, pFsAccess->criticalPowerLimitVal);
}

TEST_F(SysmanXeProductHelperPowerTestCri, GivenPowerHandlesWhenGetAndSetLimitsExt2AreCalledThenUnsupportedFeatureErrorIsReturnedForGpuAndMemoryDomains) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsStat)> mockStat(&NEO::SysCalls::sysCallsStat, &mockStatSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<bool> allowFakeDevicePathBackup(&NEO::SysCalls::allowFakeDevicePath, true);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        constexpr uint64_t telemOffset = 0;
        constexpr std::string_view validOobmsmGuid = "0x5e2fa230";

        if (fd == 4) {
            memcpy(buf, &telemOffset, count);
        } else if (fd == 5) {
            memcpy(buf, validOobmsmGuid.data(), count);
        }
        return count;
    });

    auto handles = getPowerHandles();
    for (auto handle : handles) {
        ASSERT_NE(nullptr, handle);

        zes_power_properties_t properties = {};
        zes_power_ext_properties_t extProperties = {};
        properties.pNext = &extProperties;
        extProperties.stype = ZES_STRUCTURE_TYPE_POWER_EXT_PROPERTIES;

        EXPECT_EQ(ZE_RESULT_SUCCESS, zesPowerGetProperties(handle, &properties));

        if (extProperties.domain == ZES_POWER_DOMAIN_GPU || extProperties.domain == ZES_POWER_DOMAIN_MEMORY) {
            uint32_t testLimit = 0;
            EXPECT_EQ(ZE_RESULT_ERROR_DEPENDENCY_UNAVAILABLE, zesPowerGetLimitsExt2(handle, &testLimit));

            testLimit = 100u;
            EXPECT_EQ(ZE_RESULT_ERROR_DEPENDENCY_UNAVAILABLE, zesPowerSetLimitsExt2(handle, testLimit));
        }
    }
}

TEST_F(SysmanXeProductHelperPowerTestCri, GivenSysfsReadFailsWithVariousErrorCodesWhenGetLimitsExt2IsCalledThenCorrectErrorCodesAreReturned) {
    std::vector<zes_power_domain_t> powerDomains = {ZES_POWER_DOMAIN_CARD, ZES_POWER_DOMAIN_PACKAGE};
    std::vector<ze_result_t> errorCodes = {
        ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS,
        ZE_RESULT_ERROR_DEVICE_LOST,
        ZE_RESULT_ERROR_UNKNOWN};

    for (auto powerDomain : powerDomains) {
        for (auto errorCode : errorCodes) {
            pFsAccess->isCardSustainedPowerLimitFilePresent = true;
            pFsAccess->isPackageSustainedPowerLimitFilePresent = true;
            pFsAccess->sustainedReadResult = errorCode;
            pFsAccess->mockRead64Result = errorCode;

            auto pPowerImp = std::make_unique<XePublicLinuxPowerImp>(pOsSysman, false, 0, powerDomain);

            uint32_t limit = 0;
            // When error is NOT ZE_RESULT_ERROR_NOT_AVAILABLE, getErrorCode should return the error as-is
            EXPECT_EQ(errorCode, pPowerImp->getLimitsExt2(&limit));
        }
    }
}

TEST_P(SysmanXeProductHelperPowerTestBmgOrCri, GivenValidProductHelperHandleWhenCheckingIfPmtBasedPowerIsSupportedThenTrueIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    EXPECT_TRUE(pSysmanProductHelper->isPmtBasedPowerSupported());
}

using SysmanXeProductHelperPowerTestNotDg2BmgOrCri = SysmanPlatformParamFixture<SysmanXeProductHelperPowerTest>;
SYSMAN_INSTANTIATE_FOR_PRODUCTS(SysmanXeProductHelperPowerTestNotDg2BmgOrCri, IsNotDg2BmgOrCri);

TEST_P(SysmanXeProductHelperPowerTestNotDg2BmgOrCri, GivenValidProductHelperHandleWhenCheckingIfPmtBasedPowerIsSupportedThenFalseIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    EXPECT_FALSE(pSysmanProductHelper->isPmtBasedPowerSupported());
}

using SysmanXeProductHelperPowerTestNotBmgOrCri = SysmanPlatformParamFixture<SysmanXeProductHelperPowerTest>;
SYSMAN_INSTANTIATE_FOR_PRODUCTS(SysmanXeProductHelperPowerTestNotBmgOrCri, IsNotBmgOrCri);

TEST_P(SysmanXeProductHelperPowerTestNotBmgOrCri, GivenValidPowerHandleWhenCallingGetPowerUsageThenUnsupportedFeatureIsReturned) {
    auto handles = getPowerHandles();
    for (auto handle : handles) {
        ASSERT_NE(nullptr, handle);

        uint32_t instantPower = 0u;
        uint32_t averagePower = 0u;
        EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, zesPowerGetUsage(handle, &instantPower, &averagePower));
    }
}

TEST_P(SysmanXeProductHelperPowerTestBmgOrCri, GivenSysmanProductHelperInstanceWhenCallingGetPowerUsageAndNoTelemDataFoundThenUnsupportedFeatureIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    uint32_t instantPower = 0u;
    uint32_t averagePower = 0u;
    auto result = pSysmanProductHelper->getPowerUsage(pLinuxSysmanImp, ZES_POWER_DOMAIN_CARD, &instantPower, &averagePower);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, result);
}

TEST_P(SysmanXeProductHelperPowerTestBmgOrCri, GivenSysmanProductHelperInstanceWhenCallingGetPowerUsageAndReadGuidFailsFromPmtUtilThenFailureIsReturned) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsStat)> mockStat(&NEO::SysCalls::sysCallsStat, &mockStatSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<bool> allowFakeDevicePathBackup(&NEO::SysCalls::allowFakeDevicePath, true);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        if (fd == 5 || fd == 6) {
            count = -1;
        }
        return count;
    });

    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    uint32_t instantPower = 0u;
    uint32_t averagePower = 0u;
    auto result = pSysmanProductHelper->getPowerUsage(pLinuxSysmanImp, ZES_POWER_DOMAIN_CARD, &instantPower, &averagePower);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, result);
}

TEST_P(SysmanXeProductHelperPowerTestBmgOrCri, GivenSysmanProductHelperInstanceWhenCallingGetPowerUsageAndKeyOffsetMapIsNotAvailableThenFailureIsReturned) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsStat)> mockStat(&NEO::SysCalls::sysCallsStat, &mockStatSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<bool> allowFakeDevicePathBackup(&NEO::SysCalls::allowFakeDevicePath, true);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        constexpr uint64_t telemOffset = 0;
        constexpr std::string_view dummyGuid = "0xABCDEF";

        if (fd == 4) {
            memcpy(buf, &telemOffset, count);
        } else if (fd == 5 || fd == 6) {
            memcpy(buf, dummyGuid.data(), count);
        }
        return count;
    });

    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    uint32_t instantPower = 0u;
    uint32_t averagePower = 0u;
    auto result = pSysmanProductHelper->getPowerUsage(pLinuxSysmanImp, ZES_POWER_DOMAIN_CARD, &instantPower, &averagePower);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, result);
}

TEST_P(SysmanXeProductHelperPowerTestBmgOrCri, GivenSysmanProductHelperInstanceWhenCallingGetPowerUsageAndReadValueFailsThenFailureIsReturned) {
    static int readFailCount = 1;
    static int energyCounterReadCount = 0;

    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsStat)> mockStat(&NEO::SysCalls::sysCallsStat, &mockStatSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<bool> allowFakeDevicePathBackup(&NEO::SysCalls::allowFakeDevicePath, true);
    VariableBackup<int> mockErrno(&errno);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        constexpr uint64_t telemOffset = 0;
        std::string_view validPunitGuid = "";
        constexpr uint64_t instantPowerContainerOffset = 128;
        constexpr uint64_t accumPsysEnergyOffset = 52; // ACCUM_PSYS_ENERGY for CARD domain
        ssize_t ret = count;

        if (defaultHwInfo->platform.eProductFamily == IGFX_BMG) {
            validPunitGuid = "0x1e2f8201";
        } else {
            validPunitGuid = "0x1e2fa030";
        }

        if (fd == 4) {
            memcpy(buf, &telemOffset, count);
        } else if (fd == 6) {
            memcpy(buf, validPunitGuid.data(), count);
        } else if (fd == 8) {
            if (offset == instantPowerContainerOffset && readFailCount == 1) {
                // readFailCount == 1: fail the instantaneous power read of the lower 32 bits.
                errno = ENOENT;
                ret = -1;
            } else if (offset == (instantPowerContainerOffset + sizeof(uint32_t)) && readFailCount == 2) {
                // readFailCount == 2: fail the instantaneous power read of the upper 32 bits.
                errno = ENOENT;
                ret = -1;
            } else if (offset == accumPsysEnergyOffset && readFailCount >= 3) {
                // readFailCount == 3: fail the 1st energy read; == 4: fail the 2nd energy read.
                // The energy counter is read twice, before and after the sampling interval, so the
                // target index selects which of the two reads fails.
                if (energyCounterReadCount == (readFailCount - 3)) {
                    errno = ENOENT;
                    ret = -1;
                }
                energyCounterReadCount++;
            }
        }
        return ret;
    });

    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    uint32_t instantPower = 0u;
    uint32_t averagePower = 0u;
    for (readFailCount = 1; readFailCount <= 4; readFailCount++) {
        energyCounterReadCount = 0; // Reset energy read counter before each getPowerUsage call
        auto result = pSysmanProductHelper->getPowerUsage(pLinuxSysmanImp, ZES_POWER_DOMAIN_CARD, &instantPower, &averagePower);
        EXPECT_NE(ZE_RESULT_SUCCESS, result);
    }
}

TEST_F(SysmanXeProductHelperPowerTestCri, GivenSysmanProductHelperInstanceWhenCallingGetPowerUsageForMemoryDomainAndVramEnergyReadValueFailsThenFailureIsReturned) {
    static int readFailCount = 1;
    static int energyCounterReadCount = 0;

    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsStat)> mockStat(&NEO::SysCalls::sysCallsStat, &mockStatSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<bool> allowFakeDevicePathBackup(&NEO::SysCalls::allowFakeDevicePath, true);
    VariableBackup<int> mockErrno(&errno);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        constexpr uint64_t telemOffset = 0;
        constexpr std::string_view validPunitGuid = "0x1e2fa030";
        constexpr uint64_t instantPowerContainerOffset = 128;
        constexpr uint64_t instantPowerContainerValue = 0x5678ABCD12344321;
        constexpr uint64_t vramEnergyAccumContainerOffset = 200; // VRAM_ENERGY_ACCUM_CONTAINER for MEMORY domain
        ssize_t ret = count;

        if (fd == 4) {
            memcpy(buf, &telemOffset, count);
        } else if (fd == 6) {
            memcpy(buf, validPunitGuid.data(), count);
        } else if (fd == 8) {
            if (offset == instantPowerContainerOffset || offset == (instantPowerContainerOffset + sizeof(uint32_t))) {
                copyFromMockContainer(buf, count, offset, instantPowerContainerOffset, instantPowerContainerValue);
            } else if (offset == vramEnergyAccumContainerOffset || offset == (vramEnergyAccumContainerOffset + sizeof(uint32_t))) {
                // The lower and upper 32 bits of the VRAM energy container are read before and after the
                // sampling interval, so readFailCount selects which of the four reads fails.
                if (energyCounterReadCount == (readFailCount - 1)) {
                    errno = ENOENT;
                    ret = -1;
                }
                energyCounterReadCount++;
            }
        }
        return ret;
    });

    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    uint32_t instantPower = 0u;
    uint32_t averagePower = 0u;
    for (readFailCount = 1; readFailCount <= 4; readFailCount++) {
        energyCounterReadCount = 0; // Reset energy read counter before each getPowerUsage call
        auto result = pSysmanProductHelper->getPowerUsage(pLinuxSysmanImp, ZES_POWER_DOMAIN_MEMORY, &instantPower, &averagePower);
        EXPECT_EQ(ZE_RESULT_ERROR_NOT_AVAILABLE, result);
    }
}

TEST_P(SysmanXeProductHelperPowerTestBmgOrCri, GivenSysmanProductHelperInstanceWhenCallingGetPowerUsageThenProperValuesAreReturned) {
    static int energyReadCount = 0;

    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsStat)> mockStat(&NEO::SysCalls::sysCallsStat, &mockStatSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<bool> allowFakeDevicePathBackup(&NEO::SysCalls::allowFakeDevicePath, true);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        constexpr uint64_t telemOffset = 0;
        std::string_view validPunitGuid = "";
        constexpr uint64_t instantPowerContainerOffset = 128;
        constexpr uint64_t instantPowerContainerValue = 0x5678ABCD12344321;
        // Energy counter offsets (BMG PUNIT rev2: 0x1e2f8201, CRI PUNIT rev0: 0x1e2fa030) and mock values
        constexpr uint64_t accumPackageEnergyOffset = 48;
        constexpr uint64_t accumPsysEnergyOffset = 52;
        constexpr uint64_t bmgVccgtEnergyOffset = 1628;
        constexpr uint64_t bmgVccddrEnergyOffset = 1640;
        constexpr uint64_t criVramEnergyAccumContainerOffset = 200;
        constexpr uint32_t mockEnergyCounterE1 = 0x10000;
        constexpr uint32_t mockEnergyCounterE2 = 0x18000;
        // CRI packs two VRAM energy accumulators into a single 64 bit container, both are mocked with the same value
        constexpr uint64_t mockVramEnergyContainerE1 = (static_cast<uint64_t>(mockEnergyCounterE1) << 32) | mockEnergyCounterE1;
        constexpr uint64_t mockVramEnergyContainerE2 = (static_cast<uint64_t>(mockEnergyCounterE2) << 32) | mockEnergyCounterE2;

        if (defaultHwInfo->platform.eProductFamily == IGFX_BMG) {
            validPunitGuid = "0x1e2f8201";
        } else {
            validPunitGuid = "0x1e2fa030";
        }

        if (fd == 4) {
            memcpy(buf, &telemOffset, count);
        } else if (fd == 6) {
            memcpy(buf, validPunitGuid.data(), count);
        } else if (fd == 8) {
            if (offset == instantPowerContainerOffset || offset == (instantPowerContainerOffset + sizeof(uint32_t))) {
                // 64 bit container must be read as two 32 bit values, 64 bit PMT reads are not reliable
                EXPECT_EQ(sizeof(uint32_t), count);
                copyFromMockContainer(buf, count, offset, instantPowerContainerOffset, instantPowerContainerValue);
            } else if (offset == criVramEnergyAccumContainerOffset || offset == (criVramEnergyAccumContainerOffset + sizeof(uint32_t))) {
                // 64 bit container must be read as two 32 bit values, 64 bit PMT reads are not reliable
                EXPECT_EQ(sizeof(uint32_t), count);
                // VRAM energy container reads: first sample returns e1, second returns e2. The lower 32 bits are
                // read first, so the sample index is advanced on the lower read and reused for the upper read.
                if (offset == criVramEnergyAccumContainerOffset) {
                    energyReadCount++;
                }
                const uint64_t vramEnergyContainer = ((energyReadCount - 1) % 2 == 0) ? mockVramEnergyContainerE1 : mockVramEnergyContainerE2;
                copyFromMockContainer(buf, count, offset, criVramEnergyAccumContainerOffset, vramEnergyContainer);
            } else if (offset == accumPackageEnergyOffset || offset == accumPsysEnergyOffset || offset == bmgVccgtEnergyOffset || offset == bmgVccddrEnergyOffset) {
                // Energy counter reads: first read returns e1, second returns e2
                if (energyReadCount % 2 == 0) {
                    memcpy(buf, &mockEnergyCounterE1, count);
                } else {
                    memcpy(buf, &mockEnergyCounterE2, count);
                }
                energyReadCount++;
            }
        }
        return count;
    });

    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    uint32_t instantPower = 0u;
    uint32_t averagePower = 0u;

    constexpr uint64_t instantPowerContainerValue = 0x5678ABCD12344321;
    // Energy counter samples in U18.14 format: e1 = 0x10000 is 4 J, e2 = 0x18000 is 6 J, so 2 J are
    // consumed during the 100ms sampling interval: 2 J / 0.1 s = 20 W = 20000 mW
    constexpr uint32_t expectedAveragePower = 20000u;
    // CRI memory average power accumulates the deltas of both VRAM energy accumulators, both mocked with
    // the same samples: (2 J + 2 J) / 0.1 s = 40 W = 40000 mW
    constexpr uint32_t expectedCriMemoryAveragePower = 40000u;

    std::vector<zes_power_domain_t> powerDomains = {ZES_POWER_DOMAIN_PACKAGE, ZES_POWER_DOMAIN_MEMORY, ZES_POWER_DOMAIN_CARD, ZES_POWER_DOMAIN_GPU, ZES_POWER_DOMAIN_UNKNOWN};

    for (const auto &powerDomain : powerDomains) {
        energyReadCount = 0; // Reset energy read counter before each getPowerUsage call
        auto result = pSysmanProductHelper->getPowerUsage(pLinuxSysmanImp, powerDomain, &instantPower, &averagePower);

        switch (powerDomain) {
        case ZES_POWER_DOMAIN_PACKAGE:
            EXPECT_EQ(ZE_RESULT_SUCCESS, result);
            EXPECT_EQ(static_cast<uint32_t>(convertU13p3(instantPowerContainerValue & 0xFFFF) * milliFactor), instantPower); // instantaneous package power: bits [0:15]
            EXPECT_EQ(expectedAveragePower, averagePower);                                                                   // average power from energy counter delta
            break;
        case ZES_POWER_DOMAIN_MEMORY:
            EXPECT_EQ(ZE_RESULT_SUCCESS, result);
            if (defaultHwInfo->platform.eProductFamily == IGFX_BMG) {
                EXPECT_EQ(static_cast<uint32_t>(convertU13p3((instantPowerContainerValue >> 16) & 0xFFFF) * milliFactor), instantPower); // instantaneous memory power: bits [16:31]
                EXPECT_EQ(expectedAveragePower, averagePower);                                                                           // average power from energy counter delta
            } else {
                EXPECT_EQ(static_cast<uint32_t>((convertU13p3((instantPowerContainerValue >> 16) & 0xFFFF) + convertU13p3((instantPowerContainerValue >> 48) & 0xFFFF)) * milliFactor), instantPower); // instantaneous memory power: bits [16:31] + bits [48:63]
                EXPECT_EQ(expectedCriMemoryAveragePower, averagePower);                                                                                                                                // average power from both VRAM energy counter deltas
            }
            break;
        case ZES_POWER_DOMAIN_CARD:
            EXPECT_EQ(ZE_RESULT_SUCCESS, result);
            EXPECT_EQ(static_cast<uint32_t>(convertU13p3((instantPowerContainerValue >> 32) & 0xFFFF) * milliFactor), instantPower); // instantaneous card power: bits [32:47]
            EXPECT_EQ(expectedAveragePower, averagePower);                                                                           // average power from energy counter delta
            break;
        case ZES_POWER_DOMAIN_GPU:
            if (defaultHwInfo->platform.eProductFamily == IGFX_BMG) {
                EXPECT_EQ(ZE_RESULT_SUCCESS, result);
                EXPECT_EQ(0u, instantPower);
                EXPECT_EQ(expectedAveragePower, averagePower); // average power from energy counter delta
            } else {
                EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, result);
            }
            break;
        default:
            EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, result);
            break;
        }
    }
}

TEST_P(SysmanXeProductHelperPowerTestBmgOrCri, GivenSysmanProductHelperInstanceWhenCallingGetPowerUsageWithNullOutputPointerThenOnlyRequestedPowerValueIsRetrieved) {
    static int energyReadCount = 0;
    static int instantPowerContainerReadCount = 0;

    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsStat)> mockStat(&NEO::SysCalls::sysCallsStat, &mockStatSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<bool> allowFakeDevicePathBackup(&NEO::SysCalls::allowFakeDevicePath, true);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        constexpr uint64_t telemOffset = 0;
        std::string_view validPunitGuid = "";
        constexpr uint64_t instantPowerContainerOffset = 128;
        constexpr uint64_t instantPowerContainerValue = 0x5678ABCD12344321;
        constexpr uint64_t accumPsysEnergyOffset = 52; // ACCUM_PSYS_ENERGY for CARD domain
        constexpr uint32_t mockEnergyCounterE1 = 0x10000;
        constexpr uint32_t mockEnergyCounterE2 = 0x18000;

        if (defaultHwInfo->platform.eProductFamily == IGFX_BMG) {
            validPunitGuid = "0x1e2f8201";
        } else {
            validPunitGuid = "0x1e2fa030";
        }

        if (fd == 4) {
            memcpy(buf, &telemOffset, count);
        } else if (fd == 6) {
            memcpy(buf, validPunitGuid.data(), count);
        } else if (fd == 8) {
            if (offset == instantPowerContainerOffset || offset == (instantPowerContainerOffset + sizeof(uint32_t))) {
                copyFromMockContainer(buf, count, offset, instantPowerContainerOffset, instantPowerContainerValue);
                instantPowerContainerReadCount++;
            } else if (offset == accumPsysEnergyOffset) {
                // Energy counter reads: first read returns e1, second returns e2
                if (energyReadCount % 2 == 0) {
                    memcpy(buf, &mockEnergyCounterE1, count);
                } else {
                    memcpy(buf, &mockEnergyCounterE2, count);
                }
                energyReadCount++;
            }
        }
        return count;
    });

    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);

    constexpr uint64_t instantPowerContainerValue = 0x5678ABCD12344321;
    constexpr uint32_t unsetPowerValue = 0xFFFFFFFFu;

    // instantaneous card power: bits [32:47]
    const uint32_t expectedInstantPower = static_cast<uint32_t>(convertU13p3((instantPowerContainerValue >> 32) & 0xFFFF) * milliFactor);
    // Average card power from the energy counter delta, samples in U18.14 format: e1 = 0x10000 is 4 J and
    // e2 = 0x18000 is 6 J, so 2 J are consumed during the 100ms sampling interval: 2 J / 0.1 s = 20 W = 20000 mW
    constexpr uint32_t expectedAveragePower = 20000u;

    // Null instantaneous power pointer: only average power is retrieved
    energyReadCount = 0;
    instantPowerContainerReadCount = 0;
    uint32_t averagePower = unsetPowerValue;
    EXPECT_EQ(ZE_RESULT_SUCCESS, pSysmanProductHelper->getPowerUsage(pLinuxSysmanImp, ZES_POWER_DOMAIN_CARD, nullptr, &averagePower));
    EXPECT_EQ(expectedAveragePower, averagePower);
    EXPECT_EQ(0, instantPowerContainerReadCount);

    // Null average power pointer: only instantaneous power is retrieved
    energyReadCount = 0;
    instantPowerContainerReadCount = 0;
    uint32_t instantPower = unsetPowerValue;
    EXPECT_EQ(ZE_RESULT_SUCCESS, pSysmanProductHelper->getPowerUsage(pLinuxSysmanImp, ZES_POWER_DOMAIN_CARD, &instantPower, nullptr));
    EXPECT_EQ(expectedInstantPower, instantPower);
    EXPECT_EQ(0, energyReadCount);
}

} // namespace ult
} // namespace Sysman
} // namespace L0
