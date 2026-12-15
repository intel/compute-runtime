/*
 * Copyright (C) 2024-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/common/helpers/default_hw_info.h"
#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/os_interface/linux/sys_calls_linux_ult.h"

#include "level_zero/sysman/source/shared/linux/pmt/sysman_pmt.h"
#include "level_zero/sysman/source/shared/linux/product_helper/sysman_product_helper.h"
#include "level_zero/sysman/test/unit_tests/common/sysman_platform_fixture.h"
#include "level_zero/sysman/test/unit_tests/common/sysman_platform_param_fixture.h"
#include "level_zero/sysman/test/unit_tests/sources/linux/mock_sysman_fixture.h"
#include "level_zero/sysman/test/unit_tests/sources/linux/mocks/mock_sysman_product_helper.h"
#include "level_zero/sysman/test/unit_tests/sources/temperature/linux/mock_sysfs_temperature.h"

namespace L0 {
namespace Sysman {
namespace ult {

using SysmanProductHelperPmtTest = SysmanDeviceFixture;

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
    return 3;
}

using SysmanProductHelperPmtTestDg1 = SysmanPlatformFixture<SysmanProductHelperPmtTest, IGFX_DG1>;

TEST_F(SysmanProductHelperPmtTestDg1, GivenSysmanProductHelperInstanceWhenGetGuidToKeyOffsetMapIsCalledThenValidMapIsReturned) {
    const std::map<std::string, std::map<std::string, uint64_t>> mockDg1GuidToKeyOffsetMap = {{"0x490e01",
                                                                                               {{"SOC_TEMPERATURES", 0x60},
                                                                                                {"COMPUTE_TEMPERATURES", 0x68}}}};

    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    auto pGuidToKeyOffsetMap = pSysmanProductHelper->getGuidToKeyOffsetMap();
    EXPECT_NE(nullptr, pGuidToKeyOffsetMap);
    EXPECT_EQ(mockDg1GuidToKeyOffsetMap.at("0x490e01").at("SOC_TEMPERATURES"), (*pGuidToKeyOffsetMap).at("0x490e01").at("SOC_TEMPERATURES"));
    EXPECT_EQ(mockDg1GuidToKeyOffsetMap.at("0x490e01").at("COMPUTE_TEMPERATURES"), (*pGuidToKeyOffsetMap).at("0x490e01").at("COMPUTE_TEMPERATURES"));
}

using SysmanProductHelperPmtTestDg2 = SysmanPlatformFixture<SysmanProductHelperPmtTest, IGFX_DG2>;

TEST_F(SysmanProductHelperPmtTestDg2, GivenSysmanProductHelperInstanceWhenGetGuidToKeyOffsetMapIsCalledThenValidMapIsReturned) {
    const std::map<std::string, std::map<std::string, uint64_t>> mockDg2GuidToKeyOffsetMap = {{"0x4f95",
                                                                                               {{"PACKAGE_ENERGY", 1032},
                                                                                                {"SOC_TEMPERATURES", 56}}}};

    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    auto pGuidToKeyOffsetMap = pSysmanProductHelper->getGuidToKeyOffsetMap();
    EXPECT_NE(nullptr, pGuidToKeyOffsetMap);
    EXPECT_EQ(mockDg2GuidToKeyOffsetMap.at("0x4f95").at("PACKAGE_ENERGY"), (*pGuidToKeyOffsetMap).at("0x4f95").at("PACKAGE_ENERGY"));
    EXPECT_EQ(mockDg2GuidToKeyOffsetMap.at("0x4f95").at("SOC_TEMPERATURES"), (*pGuidToKeyOffsetMap).at("0x4f95").at("SOC_TEMPERATURES"));
}

using SysmanProductHelperPmtTestPvc = SysmanPlatformFixture<SysmanProductHelperPmtTest, IGFX_PVC>;

TEST_F(SysmanProductHelperPmtTestPvc, GivenSysmanProductHelperInstanceWhenGetGuidToKeyOffsetMapIsCalledThenValidMapIsReturned) {
    const std::map<std::string, std::map<std::string, uint64_t>> mockPvcGuidToKeyOffsetMap = {{"0xb15a0edc",
                                                                                               {{"HBM0MaxDeviceTemperature", 28},
                                                                                                {"HBM1MaxDeviceTemperature", 36},
                                                                                                {"TileMinTemperature", 40},
                                                                                                {"TileMaxTemperature", 44}}}};

    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    auto pGuidToKeyOffsetMap = pSysmanProductHelper->getGuidToKeyOffsetMap();
    EXPECT_NE(nullptr, pGuidToKeyOffsetMap);
    EXPECT_EQ(mockPvcGuidToKeyOffsetMap.at("0xb15a0edc").at("HBM0MaxDeviceTemperature"), (*pGuidToKeyOffsetMap).at("0xb15a0edc").at("HBM0MaxDeviceTemperature"));
    EXPECT_EQ(mockPvcGuidToKeyOffsetMap.at("0xb15a0edc").at("HBM1MaxDeviceTemperature"), (*pGuidToKeyOffsetMap).at("0xb15a0edc").at("HBM1MaxDeviceTemperature"));
    EXPECT_EQ(mockPvcGuidToKeyOffsetMap.at("0xb15a0edc").at("TileMinTemperature"), (*pGuidToKeyOffsetMap).at("0xb15a0edc").at("TileMinTemperature"));
    EXPECT_EQ(mockPvcGuidToKeyOffsetMap.at("0xb15a0edc").at("TileMaxTemperature"), (*pGuidToKeyOffsetMap).at("0xb15a0edc").at("TileMaxTemperature"));
}

using SysmanProductHelperPmtTestBmg = SysmanPlatformFixture<SysmanProductHelperPmtTest, IGFX_BMG>;

TEST_F(SysmanProductHelperPmtTestBmg, GivenSysmanProductHelperInstanceWhenGetGuidToKeyOffsetMapIsCalledThenValidMapIsReturned) {
    const std::map<std::string, std::map<std::string, uint64_t>> mockBmgGuidToKeyOffsetMap = {{"0x5e2f8210",
                                                                                               {{"reg_PCIESS_rx_bytecount_lsb", 280},
                                                                                                {"reg_PCIESS_tx_bytecount_msb", 284}}}};

    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    auto pGuidToKeyOffsetMap = pSysmanProductHelper->getGuidToKeyOffsetMap();
    EXPECT_NE(nullptr, pGuidToKeyOffsetMap);
    EXPECT_EQ(mockBmgGuidToKeyOffsetMap.at("0x5e2f8210").at("reg_PCIESS_rx_bytecount_lsb"), (*pGuidToKeyOffsetMap).at("0x5e2f8210").at("reg_PCIESS_rx_bytecount_lsb"));
    EXPECT_EQ(mockBmgGuidToKeyOffsetMap.at("0x5e2f8210").at("reg_PCIESS_tx_bytecount_msb"), (*pGuidToKeyOffsetMap).at("0x5e2f8210").at("reg_PCIESS_tx_bytecount_msb"));
}

TEST_F(SysmanProductHelperPmtTestBmg, GivenSysmanProductHelperInstanceWhenGetGuidToKeyOffsetMapIsCalledForRev3PunitThenValidMapIsReturned) {
    const std::map<std::string, std::map<std::string, uint64_t>> mockBmgGuidToKeyOffsetMap = {{"0x1e2f8202",
                                                                                               {{"XTAL_CLK_FREQUENCY", 4},
                                                                                                {"ACCUM_PACKAGE_ENERGY", 48},
                                                                                                {"ACCUM_PSYS_ENERGY", 52},
                                                                                                {"VRAM_BANDWIDTH", 56},
                                                                                                {"XTAL_COUNT", 1024},
                                                                                                {"VCCGT_ENERGY_ACCUMULATOR", 1628},
                                                                                                {"VCCDDR_ENERGY_ACCUMULATOR", 1640}}}};

    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    auto pGuidToKeyOffsetMap = pSysmanProductHelper->getGuidToKeyOffsetMap();
    EXPECT_NE(nullptr, pGuidToKeyOffsetMap);
    EXPECT_EQ(mockBmgGuidToKeyOffsetMap.at("0x1e2f8202").at("XTAL_CLK_FREQUENCY"), (*pGuidToKeyOffsetMap).at("0x1e2f8202").at("XTAL_CLK_FREQUENCY"));
    EXPECT_EQ(mockBmgGuidToKeyOffsetMap.at("0x1e2f8202").at("ACCUM_PACKAGE_ENERGY"), (*pGuidToKeyOffsetMap).at("0x1e2f8202").at("ACCUM_PACKAGE_ENERGY"));
    EXPECT_EQ(mockBmgGuidToKeyOffsetMap.at("0x1e2f8202").at("ACCUM_PSYS_ENERGY"), (*pGuidToKeyOffsetMap).at("0x1e2f8202").at("ACCUM_PSYS_ENERGY"));
    EXPECT_EQ(mockBmgGuidToKeyOffsetMap.at("0x1e2f8202").at("VRAM_BANDWIDTH"), (*pGuidToKeyOffsetMap).at("0x1e2f8202").at("VRAM_BANDWIDTH"));
    EXPECT_EQ(mockBmgGuidToKeyOffsetMap.at("0x1e2f8202").at("XTAL_COUNT"), (*pGuidToKeyOffsetMap).at("0x1e2f8202").at("XTAL_COUNT"));
    EXPECT_EQ(mockBmgGuidToKeyOffsetMap.at("0x1e2f8202").at("VCCGT_ENERGY_ACCUMULATOR"), (*pGuidToKeyOffsetMap).at("0x1e2f8202").at("VCCGT_ENERGY_ACCUMULATOR"));
    EXPECT_EQ(mockBmgGuidToKeyOffsetMap.at("0x1e2f8202").at("VCCDDR_ENERGY_ACCUMULATOR"), (*pGuidToKeyOffsetMap).at("0x1e2f8202").at("VCCDDR_ENERGY_ACCUMULATOR"));
}

using SysmanProductHelperPmtTestBmgOrCri = SysmanPlatformParamFixture<SysmanProductHelperPmtTest>;
SYSMAN_INSTANTIATE_FOR_PRODUCTS(SysmanProductHelperPmtTestBmgOrCri, IsBmgOrCri);

TEST_P(SysmanProductHelperPmtTestBmgOrCri, GivenGuidToKeyOffsetMapIsEmptyWhenGettingTelemetryOffsetMapsThenErrorIsReturned) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)>
        mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSingleTelemetryNodesSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        return count;
    });

    std::string &rootPath = pLinuxSysmanImp->getPciRootPath();
    std::map<std::string, uint64_t> keyOffsetMap;
    std::unordered_map<std::string, std::string> keyTelemInfoMap;

    // Pass empty guidToKeyOffsetMap
    std::map<std::string, std::map<std::string, uint64_t>> emptyGuidToKeyOffsetMap;
    ze_result_t result = PlatformMonitoringTech::buildKeyOffsetMapFromTelemNodes(emptyGuidToKeyOffsetMap, rootPath, keyOffsetMap, keyTelemInfoMap);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, result);
}

} // namespace ult
} // namespace Sysman
} // namespace L0
