/*
 * Copyright (C) 2024-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/common/helpers/default_hw_info.h"
#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/os_interface/linux/sys_calls_linux_ult.h"

#include "level_zero/sysman/source/shared/linux/product_helper/sysman_product_helper.h"
#include "level_zero/sysman/test/unit_tests/common/sysman_platform_fixture.h"
#include "level_zero/sysman/test/unit_tests/common/sysman_platform_param_fixture.h"
#include "level_zero/sysman/test/unit_tests/sources/linux/mock_sysman_fixture.h"
#include "level_zero/sysman/test/unit_tests/sources/pci/linux/mock_sysfs_pci.h"

namespace L0 {
namespace Sysman {
namespace ult {

const std::string telem1NodePath("/sys/class/intel_pmt/telem1");
const std::string telem2NodePath("/sys/class/intel_pmt/telem2");
const std::string telem3NodePath("/sys/class/intel_pmt/telem3");
const std::string telem4NodePath("/sys/class/intel_pmt/telem4");

std::string mockValidGuid("0x5e2f8210");
const std::string telem3OffsetString = "10";
const std::string telem3GuidFile = "/sys/class/intel_pmt/telem3/guid";
const std::string telem3OffsetFile = "/sys/class/intel_pmt/telem3/offset";
const std::string telem3TelemFile = "/sys/class/intel_pmt/telem3/telem";

const std::unordered_map<std::string, int> telem3FileAndFdMap = {{telem3GuidFile, 1},
                                                                 {telem3OffsetFile, 2},
                                                                 {telem3TelemFile, 3}};

constexpr uint64_t telem3OffsetValue = 0;
constexpr uint64_t mockRxCounterLsbOffset = telem3OffsetValue + 280;
constexpr uint64_t mockRxCounterMsbOffset = telem3OffsetValue + 276;
constexpr uint64_t mockTxCounterLsbOffset = telem3OffsetValue + 288;
constexpr uint64_t mockTxCounterMsbOffset = telem3OffsetValue + 284;
constexpr uint64_t mockRxPacketCounterLsbOffset = telem3OffsetValue + 296;
constexpr uint64_t mockRxPacketCounterMsbOffset = telem3OffsetValue + 292;
constexpr uint64_t mockTxPacketCounterLsbOffset = telem3OffsetValue + 304;
constexpr uint64_t mockTxPacketCounterMsbOffset = telem3OffsetValue + 300;
constexpr uint64_t mockRxCounterOffset = telem3OffsetValue + 520;
constexpr uint64_t mockTxCounterOffset = telem3OffsetValue + 528;
constexpr uint64_t mockRxPacketCounterOffset = telem3OffsetValue + 536;
constexpr uint64_t mockTxPacketCounterOffset = telem3OffsetValue + 544;
constexpr uint64_t mockTimestampOffset = telem3OffsetValue + 664;
constexpr uint64_t mockDsParityErrorsOffset = telem3OffsetValue + 552;
constexpr uint64_t mockUsParityErrorsOffset = telem3OffsetValue + 556;
constexpr uint64_t mockLtssmStateOffset = telem3OffsetValue + 560;

constexpr uint32_t mockRxCounterLsb = 0xA2u;
constexpr uint32_t mockRxCounterMsb = 0xF5u;
constexpr uint32_t mockTxCounterLsb = 0xCDu;
constexpr uint32_t mockTxCounterMsb = 0xABu;
constexpr uint32_t mockRxPacketCounterLsb = 0xA0u;
constexpr uint32_t mockRxPacketCounterMsb = 0xBCu;
constexpr uint32_t mockTxPacketCounterLsb = 0xFAu;
constexpr uint32_t mockTxPacketCounterMsb = 0xFFu;
constexpr uint64_t mockTimestamp = 0xEF000000CDu;
constexpr uint32_t mockDsCommandParityErrors = 0x12u;
constexpr uint32_t mockDsDataParityErrors = 0x34u;
constexpr uint32_t mockUsCommandParityErrors = 0x56u;
constexpr uint32_t mockUsDataParityErrors = 0x78u;
constexpr uint32_t mockLtssmState = 0x11u;

using SysmanProductHelperPciTest = SysmanDeviceFixture;

static int mockReadLinkSuccess(const char *path, char *buf, size_t bufsize) {
    std::map<std::string, std::string> fileNameLinkMap = {
        {telem1NodePath, "../../devices/pci0000:00/0000:00:0a.0/intel-vsec.telemetry.0/intel_pmt/telem1/"},
        {telem2NodePath, "../../devices/pci0000:00/0000:00:0a.0/intel-vsec.telemetry.0/intel_pmt/telem2/"},
        {telem3NodePath, "../../devices/pci0000:00/0000:00:01.0/0000:01:00.0/0000:02:01.0/0000:03:00.0/intel-vsec.telemetry.1/intel_pmt/telem3/"},
        {telem4NodePath, "../../devices/pci0000:00/0000:00:01.0/0000:01:00.0/0000:02:01.0/0000:03:00.0/intel-vsec.telemetry.1/intel_pmt/telem4/"},
    };
    auto it = fileNameLinkMap.find(std::string(path));
    if (it != fileNameLinkMap.end()) {
        std::memcpy(buf, it->second.c_str(), it->second.size());
        return static_cast<int>(it->second.size());
    }
    return -1;
}

static int mockOpenSuccess(const char *pathname, int flags) {
    std::string strPathName(pathname);
    if (auto it = telem3FileAndFdMap.find(strPathName); it != telem3FileAndFdMap.end()) {
        return it->second;
    }
    return -1;
}

static ssize_t mockPreadSuccess(int fd, void *buf, size_t count, off_t offset) {
    if (fd == telem3FileAndFdMap.at(telem3GuidFile)) {
        memcpy(buf, mockValidGuid.data(), count);
    } else if (fd == telem3FileAndFdMap.at(telem3OffsetFile)) {
        memcpy(buf, telem3OffsetString.data(), count);
    } else if (fd == telem3FileAndFdMap.at(telem3TelemFile)) {
        switch (offset) {
        case mockRxCounterLsbOffset:
            memcpy(buf, &mockRxCounterLsb, count);
            break;
        case mockRxCounterMsbOffset:
            memcpy(buf, &mockRxCounterMsb, count);
            break;
        case mockTxCounterLsbOffset:
            memcpy(buf, &mockTxCounterLsb, count);
            break;
        case mockTxCounterMsbOffset:
            memcpy(buf, &mockTxCounterMsb, count);
            break;
        case mockRxPacketCounterLsbOffset:
            memcpy(buf, &mockRxPacketCounterLsb, count);
            break;
        case mockRxPacketCounterMsbOffset:
            memcpy(buf, &mockRxPacketCounterMsb, count);
            break;
        case mockTxPacketCounterLsbOffset:
            memcpy(buf, &mockTxPacketCounterLsb, count);
            break;
        case mockTxPacketCounterMsbOffset:
            memcpy(buf, &mockTxPacketCounterMsb, count);
            break;
        case mockRxCounterOffset: {
            uint64_t rxCounter = packInto64Bit(mockRxCounterMsb, mockRxCounterLsb);
            memcpy(buf, &rxCounter, count);
            break;
        }
        case mockTxCounterOffset: {
            uint64_t txCounter = packInto64Bit(mockTxCounterMsb, mockTxCounterLsb);
            memcpy(buf, &txCounter, count);
            break;
        }
        case mockRxPacketCounterOffset: {
            uint64_t rxPacketCounter = packInto64Bit(mockRxPacketCounterMsb, mockRxPacketCounterLsb);
            memcpy(buf, &rxPacketCounter, count);
            break;
        }
        case mockTxPacketCounterOffset: {
            uint64_t txPacketCounter = packInto64Bit(mockTxPacketCounterMsb, mockTxPacketCounterLsb);
            memcpy(buf, &txPacketCounter, count);
            break;
        }
        case mockTimestampOffset: {
            uint64_t timeStamp = mockTimestamp;
            memcpy(buf, &timeStamp, count);
            break;
        }
        case mockDsParityErrorsOffset: {
            uint32_t dsParityErrors = (mockDsDataParityErrors << 16) | mockDsCommandParityErrors;
            memcpy(buf, &dsParityErrors, count);
            break;
        }
        case mockUsParityErrorsOffset: {
            uint32_t usParityErrors = (mockUsDataParityErrors << 16) | mockUsCommandParityErrors;
            memcpy(buf, &usParityErrors, count);
            break;
        }
        case mockLtssmStateOffset: {
            // Set the bits above the 6 bit LTSSM state field to verify they are masked out
            uint32_t ltssmState = 0xFFFFFFC0u | mockLtssmState;
            memcpy(buf, &ltssmState, count);
            break;
        }
        }
    }
    return count;
}

using SysmanProductHelperPciTestBmg = SysmanPlatformFixture<SysmanProductHelperPciTest, IGFX_BMG>;

TEST_F(SysmanProductHelperPciTestBmg, GivenSysmanProductHelperInstanceWhenGetPciStatsIsCalledAndTelemNodesAreNotAvailableThenCallFails) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    zes_pci_stats_t stats = {};
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pSysmanProductHelper->getPciStats(&stats, pLinuxSysmanImp));
}

using SysmanProductHelperPciTestCri = SysmanPlatformFixture<SysmanProductHelperPciTest, IGFX_CRI>;

TEST_F(SysmanProductHelperPciTestCri, GivenSysmanProductHelperInstanceWhenGetPciStatsIsCalledAndTelemNodesAreNotAvailableThenCallFails) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    zes_pci_stats_t stats = {};
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pSysmanProductHelper->getPciStats(&stats, pLinuxSysmanImp));
}

TEST_F(SysmanProductHelperPciTestBmg, GivenSysmanProductHelperInstanceWhenGetPciStatsIsCalledAndReadGuidFromPmtUtilFailsThenCallFails) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);

    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    zes_pci_stats_t stats = {};
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pSysmanProductHelper->getPciStats(&stats, pLinuxSysmanImp));
}

TEST_F(SysmanProductHelperPciTestCri, GivenSysmanProductHelperInstanceWhenGetPciStatsIsCalledAndReadGuidFromPmtUtilFailsThenCallFails) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);

    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    zes_pci_stats_t stats = {};
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pSysmanProductHelper->getPciStats(&stats, pLinuxSysmanImp));
}

TEST_F(SysmanProductHelperPciTestBmg, GivenSysmanProductHelperInstanceWhenGetPciStatsIsCalledAndGuidIsNotPresentInGuidToKeyOffsetMapThenCallFails) {
    static std::string dummyGuid("dummyGuid");
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        if (fd == telem3FileAndFdMap.at(telem3GuidFile)) {
            memcpy(buf, dummyGuid.data(), count);
        }
        return count;
    });
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    zes_pci_stats_t stats = {};
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pSysmanProductHelper->getPciStats(&stats, pLinuxSysmanImp));
}

TEST_F(SysmanProductHelperPciTestCri, GivenSysmanProductHelperInstanceWhenGetPciStatsIsCalledAndGuidIsNotPresentInGuidToKeyOffsetMapThenCallFails) {
    static std::string dummyGuid("dummyGuid");
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        if (fd == telem3FileAndFdMap.at(telem3GuidFile)) {
            memcpy(buf, dummyGuid.data(), count);
        }
        return count;
    });
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    zes_pci_stats_t stats = {};
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pSysmanProductHelper->getPciStats(&stats, pLinuxSysmanImp));
}

TEST_F(SysmanProductHelperPciTestBmg, GivenSysmanProductHelperInstanceWhenGetPciStatsIsCalledAndTelemFileIsNotAvailableThenCallFails) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, &mockPreadSuccess);
    VariableBackup<int> mockErrno(&errno);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, [](const char *pathname, int flags) -> int {
        std::string strPathName(pathname);
        if (strPathName == telem3TelemFile) {
            errno = ENOENT;
            return -1;
        }
        auto it = telem3FileAndFdMap.find(strPathName);
        return it != telem3FileAndFdMap.end() ? it->second : -1;
    });

    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    zes_pci_stats_t stats = {};
    EXPECT_EQ(ZE_RESULT_ERROR_NOT_AVAILABLE, pSysmanProductHelper->getPciStats(&stats, pLinuxSysmanImp));
}

TEST_F(SysmanProductHelperPciTestCri, GivenSysmanProductHelperInstanceWhenGetPciStatsIsCalledAndTelemFileIsNotAvailableThenCallFails) {
    mockValidGuid = "0x5e2fa230"; // Guid present in guidToKeyOffsetMap for CRI
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, &mockPreadSuccess);
    VariableBackup<int> mockErrno(&errno);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, [](const char *pathname, int flags) -> int {
        std::string strPathName(pathname);
        if (strPathName == telem3TelemFile) {
            errno = ENOENT;
            return -1;
        }
        auto it = telem3FileAndFdMap.find(strPathName);
        return it != telem3FileAndFdMap.end() ? it->second : -1;
    });

    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    zes_pci_stats_t stats = {};
    EXPECT_EQ(ZE_RESULT_ERROR_NOT_AVAILABLE, pSysmanProductHelper->getPciStats(&stats, pLinuxSysmanImp));
}

TEST_F(SysmanProductHelperPciTestBmg, GivenSysmanProductHelperInstanceWhenGetPciStatsIsCalledAndReadValueFromPmtUtilFailsThenCallFails) {
    static int readFailCount = 1;
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<int> mockErrno(&errno);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        if (fd == telem3FileAndFdMap.at(telem3GuidFile)) {
            memcpy(buf, mockValidGuid.data(), count);
        } else if (fd == telem3FileAndFdMap.at(telem3OffsetFile)) {
            memcpy(buf, telem3OffsetString.data(), count);
        } else if (fd == telem3FileAndFdMap.at(telem3TelemFile)) {
            switch (offset) {
            case mockRxCounterLsbOffset:
                if (readFailCount == 1) {
                    errno = ENOENT;
                    count = -1;
                } else {
                    count = sizeof(uint32_t);
                }
                break;
            case mockRxCounterMsbOffset:
                if (readFailCount == 2) {
                    errno = ENOENT;
                    count = -1;
                } else {
                    count = sizeof(uint32_t);
                }
                break;
            case mockTxCounterLsbOffset:
                if (readFailCount == 3) {
                    errno = ENOENT;
                    count = -1;
                } else {
                    count = sizeof(uint32_t);
                }
                break;
            case mockTxCounterMsbOffset:
                if (readFailCount == 4) {
                    errno = ENOENT;
                    count = -1;
                } else {
                    count = sizeof(uint32_t);
                }
                break;
            case mockRxPacketCounterLsbOffset:
                if (readFailCount == 5) {
                    errno = ENOENT;
                    count = -1;
                } else {
                    count = sizeof(uint32_t);
                }
                break;
            case mockRxPacketCounterMsbOffset:
                if (readFailCount == 6) {
                    errno = ENOENT;
                    count = -1;
                } else {
                    count = sizeof(uint32_t);
                }
                break;
            case mockTxPacketCounterLsbOffset:
                if (readFailCount == 7) {
                    errno = ENOENT;
                    count = -1;
                } else {
                    count = sizeof(uint32_t);
                }
                break;
            case mockTxPacketCounterMsbOffset:
                if (readFailCount == 8) {
                    errno = ENOENT;
                    count = -1;
                } else {
                    count = sizeof(uint32_t);
                }
                break;
            }
        }
        return count;
    });

    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    zes_pci_stats_t stats = {};
    while (readFailCount <= 8) {
        EXPECT_EQ(ZE_RESULT_ERROR_NOT_AVAILABLE, pSysmanProductHelper->getPciStats(&stats, pLinuxSysmanImp));
        readFailCount++;
    }
}

TEST_F(SysmanProductHelperPciTestBmg, GivenSysmanProductHelperInstanceWhenGetPciStatsIsCalledThenCallSucceeds) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, &mockPreadSuccess);

    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);

    zes_pci_stats_t stats = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, pSysmanProductHelper->getPciStats(&stats, pLinuxSysmanImp));

    uint64_t mockRxCounter = packInto64Bit(mockRxCounterMsb, mockRxCounterLsb);
    EXPECT_EQ(mockRxCounter, stats.rxCounter);

    uint64_t mockTxCounter = packInto64Bit(mockTxCounterMsb, mockTxCounterLsb);
    EXPECT_EQ(mockTxCounter, stats.txCounter);

    uint64_t mockRxPacketCounter = packInto64Bit(mockRxPacketCounterMsb, mockRxPacketCounterLsb);
    uint64_t mockTxPacketCounter = packInto64Bit(mockTxPacketCounterMsb, mockTxPacketCounterLsb);
    EXPECT_EQ(mockRxPacketCounter + mockTxPacketCounter, stats.packetCounter);
}

TEST_F(SysmanProductHelperPciTestBmg, GivenValidSysmanDeviceHandleWhenDeviceGetPciStatsIsCalledThenCallSucceeds) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, &mockPreadSuccess);

    zes_pci_stats_t stats = {};
    uint64_t initialTimestamp = SysmanDevice::getSysmanTimestamp();
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDevicePciGetStats(pSysmanDevice->toHandle(), &stats));

    uint64_t mockRxCounter = packInto64Bit(mockRxCounterMsb, mockRxCounterLsb);
    EXPECT_EQ(mockRxCounter, stats.rxCounter);

    uint64_t mockTxCounter = packInto64Bit(mockTxCounterMsb, mockTxCounterLsb);
    EXPECT_EQ(mockTxCounter, stats.txCounter);

    uint64_t mockRxPacketCounter = packInto64Bit(mockRxPacketCounterMsb, mockRxPacketCounterLsb);
    uint64_t mockTxPacketCounter = packInto64Bit(mockTxPacketCounterMsb, mockTxPacketCounterLsb);
    EXPECT_EQ(mockRxPacketCounter + mockTxPacketCounter, stats.packetCounter);

    EXPECT_GE(stats.timestamp, initialTimestamp);
}

TEST_F(SysmanProductHelperPciTestBmg, GivenValidDeviceHandleWhenDeviceGetPciPropertiesIsCalledThenCallSucceeds) {
    zes_pci_properties_t properties = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDevicePciGetProperties(pSysmanDevice->toHandle(), &properties));
    EXPECT_TRUE(properties.haveBandwidthCounters);
    EXPECT_TRUE(properties.havePacketCounters);
    EXPECT_FALSE(properties.haveReplayCounters);
}

TEST_F(SysmanProductHelperPciTestCri, GivenSysmanProductHelperInstanceWhenGetPciStatsIsCalledAndReadValueFromPmtUtilFailsThenCallFails) {
    static int readFailCount = 1;
    mockValidGuid = "0x5e2fa230"; // Guid present in guidToKeyOffsetMap for CRI
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<int> mockErrno(&errno);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        if (fd == telem3FileAndFdMap.at(telem3GuidFile)) {
            memcpy(buf, mockValidGuid.data(), count);
        } else if (fd == telem3FileAndFdMap.at(telem3OffsetFile)) {
            memcpy(buf, telem3OffsetString.data(), count);
        } else if (fd == telem3FileAndFdMap.at(telem3TelemFile)) {
            switch (offset) {
            case mockRxCounterOffset:
                if (readFailCount == 1) {
                    errno = ENOENT;
                    count = -1;
                } else {
                    count = sizeof(uint64_t);
                }
                break;
            case mockTxCounterOffset:
                if (readFailCount == 2) {
                    errno = ENOENT;
                    count = -1;
                } else {
                    count = sizeof(uint64_t);
                }
                break;
            case mockRxPacketCounterOffset:
                if (readFailCount == 3) {
                    errno = ENOENT;
                    count = -1;
                } else {
                    count = sizeof(uint64_t);
                }
                break;
            case mockTxPacketCounterOffset:
                if (readFailCount == 4) {
                    errno = ENOENT;
                    count = -1;
                } else {
                    count = sizeof(uint64_t);
                }
                break;
            case mockTimestampOffset:
                if (readFailCount == 5) {
                    errno = ENOENT;
                    count = -1;
                } else {
                    count = sizeof(uint64_t);
                }
                break;
            }
        }
        return count;
    });

    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    zes_pci_stats_t stats = {};
    while (readFailCount <= 5) {
        EXPECT_EQ(ZE_RESULT_ERROR_NOT_AVAILABLE, pSysmanProductHelper->getPciStats(&stats, pLinuxSysmanImp));
        readFailCount++;
    }
}

TEST_F(SysmanProductHelperPciTestCri, GivenValidSysmanDeviceHandleWhenDeviceGetPciStatsIsCalledThenCallSucceeds) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, &mockPreadSuccess);

    zes_pci_stats_t stats = {};
    mockValidGuid = "0x5e2fa230"; // Guid present in guidToKeyOffsetMap for CRI
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDevicePciGetStats(pSysmanDevice->toHandle(), &stats));

    uint64_t mockRxCounter = packInto64Bit(mockRxCounterMsb, mockRxCounterLsb);
    EXPECT_EQ(mockRxCounter, stats.rxCounter);

    uint64_t mockTxCounter = packInto64Bit(mockTxCounterMsb, mockTxCounterLsb);
    EXPECT_EQ(mockTxCounter, stats.txCounter);

    uint64_t mockRxPacketCounter = packInto64Bit(mockRxPacketCounterMsb, mockRxPacketCounterLsb);
    uint64_t mockTxPacketCounter = packInto64Bit(mockTxPacketCounterMsb, mockTxPacketCounterLsb);
    EXPECT_EQ(mockRxPacketCounter + mockTxPacketCounter, stats.packetCounter);

    constexpr uint64_t lpddrTelemCaptureTimestampTickToMicroSecs = 100;
    uint64_t mockFinalTimestamp = mockTimestamp * lpddrTelemCaptureTimestampTickToMicroSecs;
    EXPECT_EQ(mockFinalTimestamp, stats.timestamp);
}

TEST_F(SysmanProductHelperPciTestCri, GivenValidDeviceHandleWhenDeviceGetPciPropertiesIsCalledThenCallSucceeds) {
    zes_pci_properties_t properties = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDevicePciGetProperties(pSysmanDevice->toHandle(), &properties));
    EXPECT_TRUE(properties.haveBandwidthCounters);
    EXPECT_TRUE(properties.havePacketCounters);
    EXPECT_FALSE(properties.haveReplayCounters);
}

TEST_F(SysmanProductHelperPciTestCri, GivenSysmanProductHelperInstanceWhenGetPciConfigStateIsCalledAndTelemNodesAreNotAvailableThenCallFails) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    zes_intel_pci_config_exp_state_t configState = {};
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pSysmanProductHelper->getPciConfigState(&configState, pLinuxSysmanImp));
}

TEST_F(SysmanProductHelperPciTestCri, GivenSysmanProductHelperInstanceWhenGetPciConfigStateIsCalledAndGuidIsNotPresentInGuidToKeyOffsetMapThenCallFails) {
    static std::string dummyGuid("dummyGuid");
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        if (fd == telem3FileAndFdMap.at(telem3GuidFile)) {
            memcpy(buf, dummyGuid.data(), count);
        }
        return count;
    });
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    zes_intel_pci_config_exp_state_t configState = {};
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pSysmanProductHelper->getPciConfigState(&configState, pLinuxSysmanImp));
}

TEST_F(SysmanProductHelperPciTestCri, GivenSysmanProductHelperInstanceWhenGetPciConfigStateIsCalledAndReadValueFromPmtUtilFailsThenCallFails) {
    static int readFailCount = 1;
    mockValidGuid = "0x5e2fa230"; // Guid present in guidToKeyOffsetMap for CRI
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<int> mockErrno(&errno);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        if (fd == telem3FileAndFdMap.at(telem3GuidFile)) {
            memcpy(buf, mockValidGuid.data(), count);
        } else if (fd == telem3FileAndFdMap.at(telem3OffsetFile)) {
            memcpy(buf, telem3OffsetString.data(), count);
        } else if (fd == telem3FileAndFdMap.at(telem3TelemFile)) {
            int failingRead = 0;
            switch (offset) {
            case mockDsParityErrorsOffset:
                failingRead = 1;
                break;
            case mockUsParityErrorsOffset:
                failingRead = 2;
                break;
            case mockLtssmStateOffset:
                failingRead = 3;
                break;
            }
            if (failingRead == readFailCount) {
                errno = ENOENT;
                return -1;
            }
            return sizeof(uint32_t);
        }
        return count;
    });

    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    zes_intel_pci_config_exp_state_t configState = {};
    while (readFailCount <= 3) {
        EXPECT_EQ(ZE_RESULT_ERROR_NOT_AVAILABLE, pSysmanProductHelper->getPciConfigState(&configState, pLinuxSysmanImp));
        readFailCount++;
    }
}

TEST_F(SysmanProductHelperPciTestCri, GivenValidSysmanDeviceHandleWhenDeviceGetPciStateIsCalledWithPciConfigStateExtensionThenCallSucceeds) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, &mockPreadSuccess);

    zes_pci_state_t pciState = {};
    zes_intel_pci_config_exp_state_t configState = {};
    configState.stype = ZES_INTEL_STRUCTURE_TYPE_PCI_CONFIG_EXP_STATE;
    pciState.pNext = &configState;
    mockValidGuid = "0x5e2fa230"; // Guid present in guidToKeyOffsetMap for CRI
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDevicePciGetState(pSysmanDevice->toHandle(), &pciState));

    EXPECT_EQ(mockDsCommandParityErrors, configState.dsCommandParityErrors);
    EXPECT_EQ(mockDsDataParityErrors, configState.dsDataParityErrors);
    EXPECT_EQ(mockUsCommandParityErrors, configState.usCommandParityErrors);
    EXPECT_EQ(mockUsDataParityErrors, configState.usDataParityErrors);
    EXPECT_EQ(mockLtssmState, configState.linkPresentState);
}

using SysmanProductHelperPciTestNotCRI = SysmanPlatformParamFixture<SysmanProductHelperPciTest>;
SYSMAN_INSTANTIATE_FOR_PRODUCTS(SysmanProductHelperPciTestNotCRI, IsNotCRI);

TEST_P(SysmanProductHelperPciTestNotCRI, GivenSysmanProductHelperInstanceWhenGetPciConfigStateIsCalledThenCallFails) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    zes_intel_pci_config_exp_state_t configState = {};
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pSysmanProductHelper->getPciConfigState(&configState, pLinuxSysmanImp));
}

using SysmanProductHelperPciTestNotBmgOrCri = SysmanPlatformParamFixture<SysmanProductHelperPciTest>;
SYSMAN_INSTANTIATE_FOR_PRODUCTS(SysmanProductHelperPciTestNotBmgOrCri, IsNotBmgOrCri);

TEST_P(SysmanProductHelperPciTestNotBmgOrCri, GivenSysmanProductHelperInstanceWhenGetPciStatsIsCalledThenCallFails) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    zes_pci_stats_t stats;
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pSysmanProductHelper->getPciStats(&stats, pLinuxSysmanImp));
}

TEST_P(SysmanProductHelperPciTestNotBmgOrCri, GivenSysmanProductHelperInstanceWhenGetPciPropertiesIsCalledThenCallFails) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);

    zes_pci_properties_t properties = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, pSysmanProductHelper->getPciProperties(&properties));

    EXPECT_FALSE(properties.haveBandwidthCounters);
    EXPECT_FALSE(properties.havePacketCounters);
    EXPECT_FALSE(properties.haveReplayCounters);
}

} // namespace ult
} // namespace Sysman
} // namespace L0
