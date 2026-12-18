/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/mocks/linux/mock_ioctl_helper.h"
#include "shared/test/common/os_interface/linux/sys_calls_linux_ult.h"

#include "level_zero/sysman/source/shared/linux/product_helper/sysman_product_helper.h"
#include "level_zero/sysman/test/unit_tests/common/sysman_platform_fixture.h"
#include "level_zero/sysman/test/unit_tests/common/sysman_platform_param_fixture.h"
#include "level_zero/sysman/test/unit_tests/sources/linux/mock_sysman_fixture.h"
#include "level_zero/sysman/test/unit_tests/sources/memory/linux/mock_memory.h"
#include "level_zero/sysman/test/unit_tests/sources/shared/linux/kmd_interface/mock_sysman_kmd_interface_xe.h"

#include <bit>
#include <limits>

namespace L0 {
namespace Sysman {
namespace ult {

using SysmanProductHelperMemoryXeTest = SysmanDeviceFixture;

static MockMemoryNeoDrm *setUpMemoryDrmForXeProductHelperTest(SysmanDeviceImp *pSysmanDeviceImp) {
    auto pDrm = new MockMemoryNeoDrm(const_cast<NEO::RootDeviceEnvironment &>(pSysmanDeviceImp->getRootDeviceEnvironment()));
    auto &osInterface = pSysmanDeviceImp->getRootDeviceEnvironment().osInterface;
    osInterface->setDriverModel(std::unique_ptr<MockMemoryNeoDrm>(pDrm));
    pDrm->ioctlHelper = std::make_unique<NEO::MockIoctlHelper>(*pDrm);
    return pDrm;
}

constexpr uint32_t mockOffsetMsuBitmask = 3688;

constexpr uint32_t mockCriOffsetMsuBitmask = 108;
constexpr uint32_t mockCriMsuBitmask = 0b11111111111111110111;
constexpr uint32_t mockCriMsuBitmaskWithReservedBit = mockCriMsuBitmask | (1u << 20);
constexpr uint32_t mockCriOffsetNumOfMemChannel = 80;
constexpr uint32_t mockCriChannelCountPerMsu = 4;
constexpr uint32_t mockMemVendorIdOffset = 132;
constexpr uint32_t mockMemVendorId = 0xADu;
const std::string mockGfspGuid("0x5e2fa270");
const std::string mockNonGfspGuid("0xABCDEF");

static int mockReadLinkSuccess(const char *path, char *buf, size_t bufsize) {
    std::map<std::string, std::string> fileNameLinkMap = {
        {telem1NodeName, "../../devices/pci0000:00/0000:00:0a.0/intel-vsec.telemetry.0/intel_pmt/telem1/"},
        {telem2NodeName, "../../devices/pci0000:00/0000:00:01.0/0000:01:00.0/0000:02:01.0/0000:03:00.0/intel-vsec.telemetry.1/intel_pmt/telem2/"},
        {telem3NodeName, "../../devices/pci0000:00/0000:00:01.0/0000:01:00.0/0000:02:01.0/0000:03:00.0/intel-vsec.telemetry.2/intel_pmt/telem3/"}};
    auto it = fileNameLinkMap.find(std::string(path));
    if (it != fileNameLinkMap.end()) {
        if (bufsize == 0) {
            return -1;
        }
        size_t copySize = (bufsize - 1 < it->second.size()) ? (bufsize - 1) : it->second.size();
        std::memcpy(buf, it->second.c_str(), copySize);
        buf[copySize] = '\0';
        return static_cast<int>(copySize);
    }
    return -1;
}

static int mockOpenSuccess(const char *pathname, int flags) {

    int returnValue = -1;
    std::string strPathName(pathname);
    if (strPathName == telem1OffsetFileName) {
        returnValue = 4;
    } else if (strPathName == telem1GuidFileName) {
        returnValue = 5;
    } else if (strPathName == telem1TelemFileName) {
        returnValue = 6;
    } else if (strPathName == telem2OffsetFileName) {
        returnValue = 7;
    } else if (strPathName == telem2GuidFileName) {
        returnValue = 8;
    } else if (strPathName == telem2TelemFileName) {
        returnValue = 9;
    } else if (strPathName == telem3OffsetFileName) {
        returnValue = 10;
    } else if (strPathName == telem3GuidFileName) {
        returnValue = 11;
    } else if (strPathName == telem3TelemFileName) {
        returnValue = 12;
    }
    return returnValue;
}

using SysmanProductHelperMemoryXeTestWithinXeCoreAndXe2HpgCore = SysmanPlatformParamFixture<SysmanProductHelperMemoryXeTest>;
SYSMAN_INSTANTIATE_FOR_PRODUCTS(SysmanProductHelperMemoryXeTestWithinXeCoreAndXe2HpgCore, IsWithinXeCoreAndXe2HpgCore);

TEST_P(SysmanProductHelperMemoryXeTestWithinXeCoreAndXe2HpgCore, GivenSysmanProductHelperInstanceWhenCallingGetMemoryPropertiesThenVerifyCallSucceeds) {
    auto pDrm = setUpMemoryDrmForXeProductHelperTest(pSysmanDeviceImp);
    pDrm->setMemoryType(NEO::DeviceBlobConstants::MemoryType::hbm2e);
    pDrm->setMemoryInfoWithDefaultRegions();
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    zes_mem_properties_t properties = {};
    bool isSubdevice = true;
    uint32_t subDeviceId = 0;

    auto pSysmanKmdInterface = new MockSysmanKmdInterfaceXe(pLinuxSysmanImp->getSysmanProductHelper());
    MockMemorySysFsAccessInterface *pSysfsAccess = new MockMemorySysFsAccessInterface();
    MockMemoryFsAccessInterface *pFsAccess = new MockMemoryFsAccessInterface();
    pLinuxSysmanImp->pSysmanKmdInterface.reset(pSysmanKmdInterface);
    pSysmanKmdInterface->pSysfsAccess.reset(pSysfsAccess);
    pSysmanKmdInterface->pFsAccess.reset(pFsAccess);
    pLinuxSysmanImp->pFsAccess = pLinuxSysmanImp->pSysmanKmdInterface->getFsAccess();

    ze_result_t result = pSysmanProductHelper->getMemoryProperties(&properties, pLinuxSysmanImp, pDrm, pLinuxSysmanImp->getSysmanKmdInterface(), subDeviceId, isSubdevice);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
    if (sysmanHwInfo.capabilityTable.isIntegratedDevice) {
        EXPECT_EQ(properties.location, ZES_MEM_LOC_SYSTEM);
        EXPECT_EQ(properties.numChannels, -1);
        EXPECT_EQ(properties.busWidth, -1);
        EXPECT_EQ(properties.type, ZES_MEM_TYPE_FORCE_UINT32);
        EXPECT_EQ(properties.physicalSize, mockIntegratedDevicePhysicalSize);
    } else {
        EXPECT_EQ(properties.location, ZES_MEM_LOC_DEVICE);
        EXPECT_EQ(properties.numChannels, numMemoryChannels);
        EXPECT_EQ(properties.busWidth, memoryBusWidth);
        EXPECT_EQ(properties.type, ZES_MEM_TYPE_HBM);
        EXPECT_EQ(properties.subdeviceId, 0u);
        EXPECT_EQ(properties.physicalSize, NEO::probedSizeRegionOne);
    }
}

TEST_F(SysmanProductHelperMemoryXeTest, GivenSysmanProductHelperInstanceAndNoMemoryInfoAvailableWhenCallingGetMemoryPropertiesThenPhysicalSizeIsZero) {
    auto pDrm = setUpMemoryDrmForXeProductHelperTest(pSysmanDeviceImp);
    pDrm->setMemoryType(NEO::DeviceBlobConstants::MemoryType::hbm2e);
    pDrm->memoryInfo.reset(nullptr);
    auto previousErrno = errno;
    errno = ENODEV;

    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    zes_mem_properties_t properties = {};
    bool isSubdevice = true;
    uint32_t subDeviceId = 0;

    auto pSysmanKmdInterface = new MockSysmanKmdInterfaceXe(pLinuxSysmanImp->getSysmanProductHelper());
    auto pSysfsAccess = new MockMemorySysFsAccessInterface();
    auto pFsAccess = new MockMemoryFsAccessInterface();
    pLinuxSysmanImp->pSysmanKmdInterface.reset(pSysmanKmdInterface);
    pSysmanKmdInterface->pSysfsAccess.reset(pSysfsAccess);
    pSysmanKmdInterface->pFsAccess.reset(pFsAccess);
    pLinuxSysmanImp->pFsAccess = pLinuxSysmanImp->pSysmanKmdInterface->getFsAccess();

    ze_result_t result = pSysmanProductHelper->getMemoryProperties(&properties, pLinuxSysmanImp, pDrm, pLinuxSysmanImp->getSysmanKmdInterface(), subDeviceId, isSubdevice);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
    EXPECT_EQ(properties.physicalSize, 0u);
    EXPECT_EQ(properties.location, ZES_MEM_LOC_DEVICE);
    errno = previousErrno;
}

TEST_F(SysmanProductHelperMemoryXeTest, GivenSysmanProductHelperInstanceAndNoMemoryInfoAvailableWithNonEnodevWhenCallingGetMemoryPropertiesThenPhysicalSizeIsZero) {
    auto pDrm = setUpMemoryDrmForXeProductHelperTest(pSysmanDeviceImp);
    pDrm->setMemoryType(NEO::DeviceBlobConstants::MemoryType::hbm2e);
    pDrm->memoryInfo.reset(nullptr);
    auto previousErrno = errno;
    errno = EINVAL;

    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    zes_mem_properties_t properties = {};
    bool isSubdevice = true;
    uint32_t subDeviceId = 0;

    auto pSysmanKmdInterface = new MockSysmanKmdInterfaceXe(pLinuxSysmanImp->getSysmanProductHelper());
    auto pSysfsAccess = new MockMemorySysFsAccessInterface();
    auto pFsAccess = new MockMemoryFsAccessInterface();
    pLinuxSysmanImp->pSysmanKmdInterface.reset(pSysmanKmdInterface);
    pSysmanKmdInterface->pSysfsAccess.reset(pSysfsAccess);
    pSysmanKmdInterface->pFsAccess.reset(pFsAccess);
    pLinuxSysmanImp->pFsAccess = pLinuxSysmanImp->pSysmanKmdInterface->getFsAccess();

    ze_result_t result = pSysmanProductHelper->getMemoryProperties(&properties, pLinuxSysmanImp, pDrm, pLinuxSysmanImp->getSysmanKmdInterface(), subDeviceId, isSubdevice);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
    EXPECT_EQ(properties.physicalSize, 0u);
    EXPECT_EQ(properties.location, ZES_MEM_LOC_DEVICE);
    errno = previousErrno;
}

using SysmanProductHelperMemoryXeTestBmg = SysmanPlatformFixture<SysmanProductHelperMemoryXeTest, IGFX_BMG>;

TEST_F(SysmanProductHelperMemoryXeTestBmg, GivenSysmanProductHelperInstanceWhenCallingGetMemoryBandwidthAndNoTelemNodesAvailableThenFailureIsReturned) {
    uint32_t subdeviceId = 0;
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    zes_mem_bandwidth_t memBandwidth;
    ze_result_t result = pSysmanProductHelper->getMemoryBandwidth(&memBandwidth, pLinuxSysmanImp, subdeviceId);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, result);
}

TEST_F(SysmanProductHelperMemoryXeTestBmg, GivenSysmanProductHelperInstanceWhenCallingGetMemoryBandwidthAndReadGuidFailsFromPmtUtilThenFailureIsReturned) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        if (fd == 5 || fd == 8) {
            return -1;
        }
        return count;
    });

    uint32_t subdeviceId = 0;
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    zes_mem_bandwidth_t memBandwidth;
    ze_result_t result = pSysmanProductHelper->getMemoryBandwidth(&memBandwidth, pLinuxSysmanImp, subdeviceId);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, result);
}

TEST_F(SysmanProductHelperMemoryXeTestBmg, GivenSysmanProductHelperInstanceWhenCallingGetMemoryBandwidthAndReadOffsetFailsFromPmtUtilThenFailureIsReturned) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        std::string dummyOobmsmGuid = "0xABCDEF";
        if (fd == 4 || fd == 8) {
            return -1;
        } else if (fd == 5) {
            memcpy(buf, dummyOobmsmGuid.data(), count);
        }
        return count;
    });

    uint32_t subdeviceId = 0;
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    zes_mem_bandwidth_t memBandwidth;
    ze_result_t result = pSysmanProductHelper->getMemoryBandwidth(&memBandwidth, pLinuxSysmanImp, subdeviceId);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, result);
}

TEST_F(SysmanProductHelperMemoryXeTestBmg, GivenSysmanProductHelperInstanceWhenCallingGetMemoryBandwidthAndKeyOffsetMapIsNotAvailableThenFailureIsReturned) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        uint64_t telem2Offset = 0;
        std::string dummyOobmsmGuid = "0xABCDEF";
        if (fd == 4) {
            memcpy(buf, &telem2Offset, count);
        } else if (fd == 5) {
            memcpy(buf, dummyOobmsmGuid.data(), count);
        } else if (fd == 8) {
            return -1;
        }
        return count;
    });

    uint32_t subdeviceId = 0;
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    zes_mem_bandwidth_t memBandwidth;
    ze_result_t result = pSysmanProductHelper->getMemoryBandwidth(&memBandwidth, pLinuxSysmanImp, subdeviceId);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, result);
}

TEST_F(SysmanProductHelperMemoryXeTestBmg, GivenSysmanProductHelperInstanceWhenCallingGetMemoryBandwidthAndReadValueFailsForOobmsmPathKeysThenFailureIsReturned) {
    static int readFailCount = 1;
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<int> mockErrno(&errno);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        uint64_t telem2Offset = 0;
        uint32_t mockMsuBitMask = 0x3;
        std::string validOobmsmGuid = "0x5e2f8210";
        if (fd == 4) {
            memcpy(buf, &telem2Offset, count);
        } else if (fd == 5) {
            memcpy(buf, validOobmsmGuid.data(), count);
        } else if (fd == 6) {
            switch (offset) {
            case 376:
                if (readFailCount == 2) {
                    errno = ENOENT;
                    return -1;
                }
                return sizeof(uint32_t);
            case 380:
                if (readFailCount == 3) {
                    errno = ENOENT;
                    return -1;
                }
                return sizeof(uint32_t);
            case 392:
                if (readFailCount == 4) {
                    errno = ENOENT;
                    return -1;
                }
                return sizeof(uint32_t);
            case 396:
                if (readFailCount == 5) {
                    errno = ENOENT;
                    return -1;
                }
                return sizeof(uint32_t);
            case 3688:
                memcpy(buf, &mockMsuBitMask, count);
                if (readFailCount == 1) {
                    errno = ENOENT;
                    return -1;
                }
                break;
            }
        } else if (fd == 8) {
            errno = ENOENT;
            return -1;
        }
        return count;
    });

    uint32_t subdeviceId = 0;
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    zes_mem_bandwidth_t memBandwidth;
    while (readFailCount <= 5) {
        EXPECT_EQ(ZE_RESULT_ERROR_NOT_AVAILABLE, pSysmanProductHelper->getMemoryBandwidth(&memBandwidth, pLinuxSysmanImp, subdeviceId));
        readFailCount++;
    }
}

TEST_F(SysmanProductHelperMemoryXeTestBmg, GivenSysmanProductHelperInstanceWhenCallingGetMemoryBandwidthAndReadValueFailsForPunitPathKeyThenFailureIsReturned) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<int> mockErrno(&errno);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        uint64_t telem1Offset = 0;
        uint64_t telem2Offset = 0;
        uint32_t mockKeyValue = 0x3;
        std::string validOobmsmGuid = "0x5e2f8210";
        std::string validPunitGuid = "0x1e2f8200";
        if (fd == 4) {
            memcpy(buf, &telem1Offset, count);
        } else if (fd == 5) {
            memcpy(buf, validOobmsmGuid.data(), count);
        } else if (fd == 6) {
            memcpy(buf, &mockKeyValue, count);
        } else if (fd == 7) {
            memcpy(buf, &telem2Offset, count);
        } else if (fd == 8) {
            memcpy(buf, validPunitGuid.data(), count);
        } else if (fd == 9) {
            errno = ENOENT;
            return -1;
        }
        return count;
    });

    uint32_t subdeviceId = 0;
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    zes_mem_bandwidth_t memBandwidth;
    EXPECT_EQ(ZE_RESULT_ERROR_NOT_AVAILABLE, pSysmanProductHelper->getMemoryBandwidth(&memBandwidth, pLinuxSysmanImp, subdeviceId));
}

TEST_F(SysmanProductHelperMemoryXeTestBmg, GivenSysmanProductHelperInstanceWhenCallingGetMemoryBandwidthThenValidValuesAreReturned) {
    static uint32_t readCounterUpper32Bit = 0x3;
    static uint32_t readCounterLower32Bit = 0xc;
    static uint32_t readCounterUpper64Bit = 0x4;
    static uint32_t readCounterLower64Bit = 0xd;
    static uint32_t writeCounterUpper32Bit = 0xe;
    static uint32_t writeCounterLower32Bit = 0xa;
    static uint32_t writeCounterUpper64Bit = 0xf;
    static uint32_t writeCounterLower64Bit = 0xb;
    static uint32_t vramBandwidth = 0x6abc0000;

    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        uint64_t telem2Offset = 0;
        uint64_t telem3Offset = 0;
        std::string validOobmsmGuid = "0x5e2f8210";
        std::string validPunitGuid = "0x1e2f8202";
        uint32_t mockMsuBitMask = 0x3;
        uint32_t mockKeyValue = 0;

        if (fd == 4) {
            memcpy(buf, &telem2Offset, count);
        } else if (fd == 5) {
            memcpy(buf, validOobmsmGuid.data(), count);
        } else if (fd == 6) {
            switch (offset) {
            case 376:
                memcpy(buf, &readCounterUpper32Bit, count);
                break;
            case 380:
                memcpy(buf, &readCounterLower32Bit, count);
                break;
            case 384:
                memcpy(buf, &readCounterUpper64Bit, count);
                break;
            case 388:
                memcpy(buf, &readCounterLower64Bit, count);
                break;
            case 392:
                memcpy(buf, &writeCounterUpper32Bit, count);
                break;
            case 396:
                memcpy(buf, &writeCounterLower32Bit, count);
                break;
            case 400:
                memcpy(buf, &writeCounterUpper64Bit, count);
                break;
            case 404:
                memcpy(buf, &writeCounterLower64Bit, count);
                break;
            case 3688:
                memcpy(buf, &mockMsuBitMask, count);
                break;
            default:
                memcpy(buf, &mockKeyValue, count);
                break;
            }
        } else if (fd == 7) {
            memcpy(buf, &telem3Offset, count);
        } else if (fd == 8) {
            memcpy(buf, validPunitGuid.data(), count);
        } else if (fd == 9) {
            memcpy(buf, &vramBandwidth, count);
        }
        return count;
    });

    uint32_t subdeviceId = 0;
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    zes_mem_bandwidth_t memBandwidth;
    EXPECT_EQ(ZE_RESULT_SUCCESS, pSysmanProductHelper->getMemoryBandwidth(&memBandwidth, pLinuxSysmanImp, subdeviceId));

    uint64_t outputReadCounter32Bit = packInto64Bit(readCounterUpper32Bit, readCounterLower32Bit) * 32;
    uint64_t outputReadCounter64Bit = packInto64Bit(readCounterUpper64Bit, readCounterLower64Bit) * 64;
    uint64_t outputWriteCounter32Bit = packInto64Bit(writeCounterUpper32Bit, writeCounterLower32Bit) * 32;
    uint64_t outputWriteCounter64Bit = packInto64Bit(writeCounterUpper64Bit, writeCounterLower64Bit) * 64;
    uint64_t outputMaxBandwidth = static_cast<uint64_t>(vramBandwidth >> 16);

    EXPECT_EQ((outputReadCounter32Bit + outputReadCounter64Bit), memBandwidth.readCounter);
    EXPECT_EQ((outputWriteCounter32Bit + outputWriteCounter64Bit), memBandwidth.writeCounter);
    EXPECT_GT(memBandwidth.timestamp, 0u);
    EXPECT_EQ(outputMaxBandwidth * mbpsToBytesPerSec * 100, memBandwidth.maxBandwidth);
}

TEST_F(SysmanProductHelperMemoryXeTestBmg, GivenSysmanProductHelperInstanceWhenCallingGetNumberOfMemoryChannelsAndTelemNodesAreNotAvailableThenErrorIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    uint32_t numChannels = 0;

    ze_result_t result = pSysmanProductHelper->getNumberOfMemoryChannels(pLinuxSysmanImp, &numChannels);
    EXPECT_EQ(result, ZE_RESULT_ERROR_UNSUPPORTED_FEATURE);
}

TEST_F(SysmanProductHelperMemoryXeTestBmg, GivenSysmanProductHelperInstanceWhenCallingGetNumberOfMemoryChannelsAndReadGuidFailsThenErrorIsReturned) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        if (fd == 5 || fd == 8) {
            return -1;
        }
        return count;
    });

    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    uint32_t numChannels = 0;

    ze_result_t result = pSysmanProductHelper->getNumberOfMemoryChannels(pLinuxSysmanImp, &numChannels);
    EXPECT_EQ(result, ZE_RESULT_ERROR_NOT_AVAILABLE);
}

TEST_F(SysmanProductHelperMemoryXeTestBmg, GivenSysmanProductHelperInstanceWhenCallingGetNumberOfMemoryChannelsAndGuidNotFoundInMapThenErrorIsReturned) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        uint64_t telem2Offset = 0;
        std::string invalidGuid = "0x12345678"; // This GUID doesn't exist in BMG's guidToKeyOffsetMap

        if (fd == 4 || fd == 7) {
            memcpy(buf, &telem2Offset, count);
        } else if (fd == 5 || fd == 8) {
            memcpy(buf, invalidGuid.data(), count);
        }
        return count;
    });

    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    uint32_t numChannels = 0;

    ze_result_t result = pSysmanProductHelper->getNumberOfMemoryChannels(pLinuxSysmanImp, &numChannels);
    EXPECT_EQ(result, ZE_RESULT_ERROR_NOT_AVAILABLE);
}

TEST_F(SysmanProductHelperMemoryXeTestBmg, GivenSysmanProductHelperInstanceWhenCallingGetNumberOfMemoryChannelsAndKeyOffsetMapIsEmptyThenErrorIsReturned) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        uint64_t telem2Offset = 0;
        std::string validButEmptyGuid = "0x1e2f8200"; // Valid GUID but no NUM_OF_MEM_CHANNEL key

        if (fd == 4 || fd == 7) {
            memcpy(buf, &telem2Offset, count);
        } else if (fd == 5 || fd == 8) {
            memcpy(buf, validButEmptyGuid.data(), count);
        }
        return count;
    });

    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    uint32_t numChannels = 0;

    ze_result_t result = pSysmanProductHelper->getNumberOfMemoryChannels(pLinuxSysmanImp, &numChannels);
    EXPECT_EQ(result, ZE_RESULT_ERROR_UNSUPPORTED_FEATURE);
}

TEST_F(SysmanProductHelperMemoryXeTestBmg, GivenSysmanProductHelperInstanceWhenCallingGetNumberOfMemoryChannelsAndReadValueFailsThenErrorIsReturned) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<int> mockErrno(&errno);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        uint64_t telem2Offset = 0;
        std::string validOobmsmGuid = "0x5e2f8210";

        if (fd == 4 || fd == 7) {
            memcpy(buf, &telem2Offset, count);
        } else if (fd == 5 || fd == 8) {
            memcpy(buf, validOobmsmGuid.data(), count);
        } else if (fd == 6 || fd == 9) {
            switch (offset) {
            case mockOffsetMsuBitmask:
                errno = ENOENT;
                count = -1;
                break;
            }
        }
        return count;
    });

    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    uint32_t numChannels = 0;

    EXPECT_EQ(ZE_RESULT_ERROR_NOT_AVAILABLE, pSysmanProductHelper->getNumberOfMemoryChannels(pLinuxSysmanImp, &numChannels));
}

TEST_F(SysmanProductHelperMemoryXeTestBmg, GivenSysmanProductHelperInstanceWhenCallingGetMemoryPropertiesWithGddr6AndGetNumberOfMemoryChannelsSucceedsThenValidPropertiesAreReturned) {
    static uint32_t mockMsuBitMask = 0b111111;
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        uint64_t telem2Offset = 0;
        std::string validOobmsmGuid = "0x5e2f8311";

        if (fd == 4 || fd == 7) {
            memcpy(buf, &telem2Offset, count);
        } else if (fd == 5 || fd == 8) {
            memcpy(buf, validOobmsmGuid.data(), count);
        } else if (fd == 6 || fd == 9) {
            switch (offset) {
            case mockOffsetMsuBitmask:
                memcpy(buf, &mockMsuBitMask, count);
                break;
            }
        }
        return count;
    });

    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    zes_mem_properties_t properties = {};
    bool isSubdevice = false;
    uint32_t subDeviceId = 0;

    std::unique_ptr<MockMemoryNeoDrm> pDrm = std::make_unique<MockMemoryNeoDrm>(const_cast<NEO::RootDeviceEnvironment &>(pSysmanDeviceImp->getRootDeviceEnvironment()));
    pDrm->setMemoryType(NEO::DeviceBlobConstants::MemoryType::gddr6);

    ze_result_t result = pSysmanProductHelper->getMemoryProperties(&properties, pLinuxSysmanImp, pDrm.get(), pLinuxSysmanImp->getSysmanKmdInterface(), subDeviceId, isSubdevice);

    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
    EXPECT_EQ(properties.type, ZES_MEM_TYPE_GDDR6);
    int32_t expectedNumChannels = std::popcount(mockMsuBitMask);
    EXPECT_EQ(properties.numChannels, expectedNumChannels);
    EXPECT_EQ(properties.busWidth, properties.numChannels * 32);
}

TEST_F(SysmanProductHelperMemoryXeTestBmg, GivenSysmanProductHelperInstanceWhenCallingGetMemoryPropertiesWithGddr6AndGetNumberOfMemoryChannelsFailsThenDefaultValuesAreReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    zes_mem_properties_t properties = {};
    bool isSubdevice = false;
    uint32_t subDeviceId = 0;

    std::unique_ptr<MockMemoryNeoDrm> pDrm = std::make_unique<MockMemoryNeoDrm>(const_cast<NEO::RootDeviceEnvironment &>(pSysmanDeviceImp->getRootDeviceEnvironment()));
    pDrm->setMemoryType(NEO::DeviceBlobConstants::MemoryType::gddr6);

    ze_result_t result = pSysmanProductHelper->getMemoryProperties(&properties, pLinuxSysmanImp, pDrm.get(), pLinuxSysmanImp->getSysmanKmdInterface(), subDeviceId, isSubdevice);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
    EXPECT_EQ(properties.type, ZES_MEM_TYPE_GDDR6);
    EXPECT_EQ(properties.numChannels, -1);
    EXPECT_EQ(properties.busWidth, -1);
}

TEST_F(SysmanProductHelperMemoryXeTest, GivenSysmanProductHelperInstanceWhenCallingGetNumberOfMemoryChannelsAndDeviceIsNotBMGThenErrorIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    uint32_t numChannels = 0;
    ze_result_t result = pSysmanProductHelper->getNumberOfMemoryChannels(pLinuxSysmanImp, &numChannels);
    EXPECT_EQ(result, ZE_RESULT_ERROR_NOT_AVAILABLE);
}

TEST_F(SysmanProductHelperMemoryXeTest, GivenUnsupportedProductWhenCallingGetMemoryBandwidthThenUnsupportedFeatureIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    zes_mem_bandwidth_t memBandwidth = {};
    uint32_t subdeviceId = 0;

    ze_result_t result = pSysmanProductHelper->getMemoryBandwidth(&memBandwidth, pLinuxSysmanImp, subdeviceId);
    EXPECT_EQ(result, ZE_RESULT_ERROR_UNSUPPORTED_FEATURE);
}

using SysmanProductHelperMemoryXeTestCri = SysmanPlatformFixture<SysmanProductHelperMemoryXeTest, IGFX_CRI>;

TEST_F(SysmanProductHelperMemoryXeTestCri, GivenSysmanProductHelperInstanceAndReadGuidFailsWhenCallingGetMemoryBandwidthThenErrorIsReturned) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, [](const char *pathname, int flags) -> int {
        return -1;
    });

    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    zes_mem_bandwidth_t memBandwidth = {};
    uint32_t subdeviceId = 0;

    ze_result_t result = pSysmanProductHelper->getMemoryBandwidth(&memBandwidth, pLinuxSysmanImp, subdeviceId);
    EXPECT_EQ(result, ZE_RESULT_ERROR_UNSUPPORTED_FEATURE);
}

TEST_F(SysmanProductHelperMemoryXeTestCri, GivenSysmanProductHelperInstanceAndKeyOffsetMapIsNotAvailableWhenCallingGetMemoryBandwidthThenErrorIsReturned) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        uint64_t telem1Offset = 0;
        std::string invalidGuid = "0xABCDEF";

        if (fd == 4) {
            memcpy(buf, &telem1Offset, count);
        } else if (fd == 5) {
            memcpy(buf, invalidGuid.data(), count);
        }
        return count;
    });

    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    zes_mem_bandwidth_t memBandwidth = {};
    uint32_t subdeviceId = 0;

    ze_result_t result = pSysmanProductHelper->getMemoryBandwidth(&memBandwidth, pLinuxSysmanImp, subdeviceId);
    EXPECT_EQ(result, ZE_RESULT_ERROR_UNSUPPORTED_FEATURE);
}

TEST_F(SysmanProductHelperMemoryXeTestCri, GivenSysmanProductHelperInstanceAndReadValueFailsForMemoryBandwidthCountersWhenCallingGetMemoryBandwidthThenErrorIsReturned) {
    static int readFailCount = 1;
    static uint64_t mb0ReadCounterValue = 100;
    static uint64_t mb1ReadCounterValue = 200;
    static uint64_t mb0WriteCounterValue = 300;

    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        uint64_t telem1Offset = 0;
        std::string validGuid = "0x5e2fa230";

        if (fd == 4) {
            memcpy(buf, &telem1Offset, count);
        } else if (fd == 5) {
            memcpy(buf, validGuid.data(), count);
        } else if (fd == 6) {
            switch (offset) {
            case 688:
                if (readFailCount == 1) {
                    return -1;
                }
                memcpy(buf, &mb0ReadCounterValue, count);
                break;
            case 728:
                if (readFailCount == 2) {
                    return -1;
                }
                memcpy(buf, &mb1ReadCounterValue, count);
                break;
            case 680:
                if (readFailCount == 3) {
                    return -1;
                }
                memcpy(buf, &mb0WriteCounterValue, count);
                break;
            case 720:
                if (readFailCount == 4) {
                    return -1;
                }
                break;
            }
        } else if (fd == 11) {
            memcpy(buf, mockGfspGuid.data(), count);
        } else if (fd == 12 && offset == mockCriOffsetMsuBitmask) {
            memcpy(buf, &mockCriMsuBitmask, count);
        }
        return count;
    });

    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    zes_mem_bandwidth_t memBandwidth = {};
    uint32_t subdeviceId = 0;

    while (readFailCount <= 4) {
        EXPECT_EQ(ZE_RESULT_ERROR_NOT_AVAILABLE, pSysmanProductHelper->getMemoryBandwidth(&memBandwidth, pLinuxSysmanImp, subdeviceId));
        readFailCount++;
    }
}

TEST_F(SysmanProductHelperMemoryXeTestCri, GivenSysmanProductHelperInstanceAndReadValueFailsForVramBandwidthWhenCallingGetMemoryBandwidthThenErrorIsReturned) {

    static uint64_t readCounterValue = 1000000;
    static uint64_t writeCounterValue = 2000000;
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        uint64_t telem1Offset = 0;
        std::string validOobsmGuid = "0x5e2fa230";
        std::string validPunitGuid = "0x1e2fa030";

        if (fd == 4) {
            memcpy(buf, &telem1Offset, count);
        } else if (fd == 5) {
            memcpy(buf, validOobsmGuid.data(), count);
        } else if (fd == 6) {
            switch (offset) {
            case 688:
                memcpy(buf, &readCounterValue, count);
                break;
            case 680:
                memcpy(buf, &writeCounterValue, count);
                break;
            default:
                uint64_t zeroValue = 0;
                memcpy(buf, &zeroValue, count);
                break;
            }
        } else if (fd == 8) {
            memcpy(buf, validPunitGuid.data(), count);
        } else if (fd == 9) {
            if (offset == 56) {
                return -1;
            } else {
                uint64_t zeroValue = 0;
                memcpy(buf, &zeroValue, count);
            }
        } else if (fd == 11) {
            memcpy(buf, mockGfspGuid.data(), count);
        } else if (fd == 12 && offset == mockCriOffsetMsuBitmask) {
            memcpy(buf, &mockCriMsuBitmask, count);
        }
        return count;
    });

    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    zes_mem_bandwidth_t memBandwidth = {};
    uint32_t subdeviceId = 0;

    ze_result_t result = pSysmanProductHelper->getMemoryBandwidth(&memBandwidth, pLinuxSysmanImp, subdeviceId);
    EXPECT_EQ(result, ZE_RESULT_ERROR_NOT_AVAILABLE);
}

TEST_F(SysmanProductHelperMemoryXeTestCri, GivenSysmanProductHelperInstanceWhenCallingGetMemoryBandwidthThenValidValuesAreReturned) {

    static uint64_t readCounterValue = 1000000;
    static uint64_t writeCounterValue = 2000000;
    static uint64_t disabledMsuCounterValue = 3000000;
    static uint32_t vramBandwidth = 0x6abc0000;
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        uint64_t telem1Offset = 0;
        std::string validOobsmGuid = "0x5e2fa230";
        std::string validPunitGuid = "0x1e2fa030";

        if (fd == 4) {
            memcpy(buf, &telem1Offset, count);
        } else if (fd == 5) {
            memcpy(buf, validOobsmGuid.data(), count);
        } else if (fd == 6) {
            switch (offset) {
            case 688:
                memcpy(buf, &readCounterValue, count);
                break;
            case 680:
                memcpy(buf, &writeCounterValue, count);
                break;
            case 928:
            case 968:
            case 920:
            case 960:
                // MSU 3 is disabled in mockCriMsuBitmask, so its counters must not be summed
                memcpy(buf, &disabledMsuCounterValue, count);
                break;
            default:
                uint64_t zeroValue = 0;
                memcpy(buf, &zeroValue, count);
                break;
            }
        } else if (fd == 8) {
            memcpy(buf, validPunitGuid.data(), count);
        } else if (fd == 9) {
            if (offset == 56) {
                memcpy(buf, &vramBandwidth, count);
            } else {
                uint64_t zeroValue = 0;
                memcpy(buf, &zeroValue, count);
            }
        } else if (fd == 11) {
            memcpy(buf, mockGfspGuid.data(), count);
        } else if (fd == 12 && offset == mockCriOffsetMsuBitmask) {
            memcpy(buf, &mockCriMsuBitmask, count);
        }
        return count;
    });

    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    zes_mem_bandwidth_t memBandwidth = {};
    uint32_t subdeviceId = 0;
    uint64_t transactionSize = 64;
    uint64_t expectedReadCounter = readCounterValue * transactionSize;
    uint64_t expectedWriteCounter = writeCounterValue * transactionSize;
    // vramBandwidth = 0x6abc0000, and the upper 16 bits hold the bandwidth in GB/s:
    // 0x6abc0000 >> 16 = 0x6abc = 27324 GB/s, and 27324 x 1000^3 = 27324000000000 bytes/s
    uint64_t expectedMaxBandwidth = 27324000000000u;
    ze_result_t result = pSysmanProductHelper->getMemoryBandwidth(&memBandwidth, pLinuxSysmanImp, subdeviceId);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
    EXPECT_EQ(memBandwidth.readCounter, expectedReadCounter);
    EXPECT_EQ(memBandwidth.writeCounter, expectedWriteCounter);
    EXPECT_EQ(memBandwidth.maxBandwidth, expectedMaxBandwidth);
    EXPECT_GT(memBandwidth.timestamp, 0u);
}

TEST_F(SysmanProductHelperMemoryXeTestCri, GivenSysmanProductHelperInstanceAndReadValueFailsForMsuBitmaskWhenCallingGetMemoryBandwidthThenErrorIsReturned) {

    static uint64_t readCounterValue = 1000000;
    static uint64_t writeCounterValue = 2000000;
    static uint32_t vramBandwidth = 0x6abc0000;
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<int> mockErrno(&errno);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        uint64_t telem1Offset = 0;
        std::string validOobsmGuid = "0x5e2fa230";
        std::string validPunitGuid = "0x1e2fa030";

        if (fd == 4) {
            memcpy(buf, &telem1Offset, count);
        } else if (fd == 5) {
            memcpy(buf, validOobsmGuid.data(), count);
        } else if (fd == 6) {
            switch (offset) {
            case 688:
                memcpy(buf, &readCounterValue, count);
                break;
            case 680:
                memcpy(buf, &writeCounterValue, count);
                break;
            default:
                uint64_t zeroValue = 0;
                memcpy(buf, &zeroValue, count);
                break;
            }
        } else if (fd == 8) {
            memcpy(buf, validPunitGuid.data(), count);
        } else if (fd == 9) {
            if (offset == 56) {
                memcpy(buf, &vramBandwidth, count);
            } else {
                uint64_t zeroValue = 0;
                memcpy(buf, &zeroValue, count);
            }
        } else if (fd == 11) {
            memcpy(buf, mockGfspGuid.data(), count);
        } else if (fd == 12 && offset == mockCriOffsetMsuBitmask) {
            errno = ENOENT;
            return -1;
        }
        return count;
    });

    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    zes_mem_bandwidth_t memBandwidth = {};
    uint32_t subdeviceId = 0;

    ze_result_t result = pSysmanProductHelper->getMemoryBandwidth(&memBandwidth, pLinuxSysmanImp, subdeviceId);
    EXPECT_EQ(result, ZE_RESULT_ERROR_NOT_AVAILABLE);
    EXPECT_EQ(memBandwidth.readCounter, 0u);
    EXPECT_EQ(memBandwidth.writeCounter, 0u);
    EXPECT_EQ(memBandwidth.maxBandwidth, 0u);
    EXPECT_EQ(memBandwidth.timestamp, 0u);
}

TEST_F(SysmanProductHelperMemoryXeTestCri, GivenSysmanProductHelperInstanceAndMsuBitmaskIsZeroWhenCallingGetMemoryBandwidthThenErrorIsReturned) {

    static uint64_t readCounterValue = 1000000;
    static uint64_t writeCounterValue = 2000000;
    static uint32_t vramBandwidth = 0x6abc0000;
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        uint64_t telem1Offset = 0;
        std::string validOobsmGuid = "0x5e2fa230";
        std::string validPunitGuid = "0x1e2fa030";

        if (fd == 4) {
            memcpy(buf, &telem1Offset, count);
        } else if (fd == 5) {
            memcpy(buf, validOobsmGuid.data(), count);
        } else if (fd == 6) {
            switch (offset) {
            case 688:
                memcpy(buf, &readCounterValue, count);
                break;
            case 680:
                memcpy(buf, &writeCounterValue, count);
                break;
            default:
                uint64_t zeroValue = 0;
                memcpy(buf, &zeroValue, count);
                break;
            }
        } else if (fd == 8) {
            memcpy(buf, validPunitGuid.data(), count);
        } else if (fd == 9) {
            if (offset == 56) {
                memcpy(buf, &vramBandwidth, count);
            } else {
                uint64_t zeroValue = 0;
                memcpy(buf, &zeroValue, count);
            }
        } else if (fd == 11) {
            memcpy(buf, mockGfspGuid.data(), count);
        } else if (fd == 12 && offset == mockCriOffsetMsuBitmask) {
            uint32_t msuBitmask = 0;
            memcpy(buf, &msuBitmask, count);
        }
        return count;
    });

    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    zes_mem_bandwidth_t memBandwidth = {};
    uint32_t subdeviceId = 0;

    ze_result_t result = pSysmanProductHelper->getMemoryBandwidth(&memBandwidth, pLinuxSysmanImp, subdeviceId);
    EXPECT_EQ(result, ZE_RESULT_ERROR_NOT_AVAILABLE);
    EXPECT_EQ(memBandwidth.readCounter, 0u);
    EXPECT_EQ(memBandwidth.writeCounter, 0u);
    EXPECT_EQ(memBandwidth.maxBandwidth, 0u);
    EXPECT_EQ(memBandwidth.timestamp, 0u);
}

static MockMemoryNeoDrm *setUpMemoryPropertiesForCriProductHelperTest(SysmanDeviceImp *pSysmanDeviceImp, PublicLinuxSysmanImp *pLinuxSysmanImp) {
    auto pDrm = setUpMemoryDrmForXeProductHelperTest(pSysmanDeviceImp);
    pDrm->setMemoryInfoWithDefaultRegions();

    auto pSysmanKmdInterface = new MockSysmanKmdInterfaceXe(pLinuxSysmanImp->getSysmanProductHelper());
    pSysmanKmdInterface->pSysfsAccess.reset(new MockMemorySysFsAccessInterface());
    pSysmanKmdInterface->pFsAccess.reset(new MockMemoryFsAccessInterface());
    pLinuxSysmanImp->pSysmanKmdInterface.reset(pSysmanKmdInterface);
    pLinuxSysmanImp->pFsAccess = pLinuxSysmanImp->pSysmanKmdInterface->getFsAccess();
    return pDrm;
}

TEST_F(SysmanProductHelperMemoryXeTestCri, GivenSysmanProductHelperInstanceWhenCallingGetMemoryPropertiesThenValidPropertiesAreReturned) {
    // 19 enabled MSUs x 4 channels per MSU
    const int32_t expectedNumChannels = 76;
    // 19 enabled MSUs x 64 bit data width per MSU
    const int32_t expectedBusWidth = 1216;

    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        if (fd == 5) {
            memcpy(buf, mockGfspGuid.data(), count);
        } else if (fd == 6 && offset == mockCriOffsetMsuBitmask) {
            memcpy(buf, &mockCriMsuBitmask, count);
        } else if (fd == 6 && offset == mockCriOffsetNumOfMemChannel) {
            memcpy(buf, &mockCriChannelCountPerMsu, count);
        }
        return count;
    });

    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    zes_mem_properties_t properties = {};
    bool isSubdevice = true;
    uint32_t subDeviceId = 1;

    auto pDrm = setUpMemoryPropertiesForCriProductHelperTest(pSysmanDeviceImp, pLinuxSysmanImp);

    ze_result_t result = pSysmanProductHelper->getMemoryProperties(&properties, pLinuxSysmanImp, pDrm, pLinuxSysmanImp->getSysmanKmdInterface(), subDeviceId, isSubdevice);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
    EXPECT_EQ(properties.location, ZES_MEM_LOC_DEVICE);
    EXPECT_EQ(properties.type, ZES_MEM_TYPE_LPDDR5X);
    EXPECT_TRUE(properties.onSubdevice);
    EXPECT_EQ(properties.subdeviceId, subDeviceId);
    EXPECT_EQ(properties.numChannels, expectedNumChannels);
    EXPECT_EQ(properties.busWidth, expectedBusWidth);
    EXPECT_EQ(properties.physicalSize, NEO::probedSizeRegionFour);
}

TEST_F(SysmanProductHelperMemoryXeTestCri, GivenSysmanProductHelperInstanceAndNoTelemNodesAvailableWhenCallingGetMemoryPropertiesThenChannelCountAndBusWidthAreUnknown) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    zes_mem_properties_t properties = {};
    bool isSubdevice = true;
    uint32_t subDeviceId = 1;

    auto pDrm = setUpMemoryPropertiesForCriProductHelperTest(pSysmanDeviceImp, pLinuxSysmanImp);

    ze_result_t result = pSysmanProductHelper->getMemoryProperties(&properties, pLinuxSysmanImp, pDrm, pLinuxSysmanImp->getSysmanKmdInterface(), subDeviceId, isSubdevice);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
    EXPECT_EQ(properties.numChannels, -1);
    EXPECT_EQ(properties.busWidth, -1);
    EXPECT_EQ(properties.type, ZES_MEM_TYPE_LPDDR5X);
    EXPECT_EQ(properties.physicalSize, NEO::probedSizeRegionFour);
}

TEST_F(SysmanProductHelperMemoryXeTestCri, GivenSysmanProductHelperInstanceAndReadValueFailsForMsuBitmaskWhenCallingGetMemoryPropertiesThenChannelCountAndBusWidthAreUnknown) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<int> mockErrno(&errno);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        if (fd == 5) {
            memcpy(buf, mockGfspGuid.data(), count);
        } else if (fd == 6 && offset == mockCriOffsetMsuBitmask) {
            errno = ENOENT;
            return -1;
        }
        return count;
    });

    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    zes_mem_properties_t properties = {};
    bool isSubdevice = true;
    uint32_t subDeviceId = 1;

    auto pDrm = setUpMemoryPropertiesForCriProductHelperTest(pSysmanDeviceImp, pLinuxSysmanImp);

    ze_result_t result = pSysmanProductHelper->getMemoryProperties(&properties, pLinuxSysmanImp, pDrm, pLinuxSysmanImp->getSysmanKmdInterface(), subDeviceId, isSubdevice);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
    EXPECT_EQ(properties.numChannels, -1);
    EXPECT_EQ(properties.busWidth, -1);
    EXPECT_EQ(properties.type, ZES_MEM_TYPE_LPDDR5X);
    EXPECT_EQ(properties.physicalSize, NEO::probedSizeRegionFour);
}

TEST_F(SysmanProductHelperMemoryXeTestCri, GivenSysmanProductHelperInstanceAndMsuBitmaskIsZeroWhenCallingGetMemoryPropertiesThenChannelCountAndBusWidthAreUnknown) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        if (fd == 5) {
            memcpy(buf, mockGfspGuid.data(), count);
        } else if (fd == 6 && offset == mockCriOffsetMsuBitmask) {
            uint32_t msuBitmask = 0;
            memcpy(buf, &msuBitmask, count);
        } else if (fd == 6 && offset == mockCriOffsetNumOfMemChannel) {
            memcpy(buf, &mockCriChannelCountPerMsu, count);
        }
        return count;
    });

    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    zes_mem_properties_t properties = {};
    bool isSubdevice = true;
    uint32_t subDeviceId = 1;

    auto pDrm = setUpMemoryPropertiesForCriProductHelperTest(pSysmanDeviceImp, pLinuxSysmanImp);

    ze_result_t result = pSysmanProductHelper->getMemoryProperties(&properties, pLinuxSysmanImp, pDrm, pLinuxSysmanImp->getSysmanKmdInterface(), subDeviceId, isSubdevice);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
    EXPECT_EQ(properties.numChannels, -1);
    EXPECT_EQ(properties.busWidth, -1);
    EXPECT_EQ(properties.type, ZES_MEM_TYPE_LPDDR5X);
    EXPECT_EQ(properties.physicalSize, NEO::probedSizeRegionFour);
}

TEST_F(SysmanProductHelperMemoryXeTestCri, GivenSysmanProductHelperInstanceAndReadValueFailsForNumOfMemChannelWhenCallingGetMemoryPropertiesThenChannelCountAndBusWidthAreUnknown) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<int> mockErrno(&errno);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        if (fd == 5) {
            memcpy(buf, mockGfspGuid.data(), count);
        } else if (fd == 6 && offset == mockCriOffsetMsuBitmask) {
            memcpy(buf, &mockCriMsuBitmask, count);
        } else if (fd == 6 && offset == mockCriOffsetNumOfMemChannel) {
            errno = ENOENT;
            return -1;
        }
        return count;
    });

    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    zes_mem_properties_t properties = {};
    bool isSubdevice = true;
    uint32_t subDeviceId = 1;

    auto pDrm = setUpMemoryPropertiesForCriProductHelperTest(pSysmanDeviceImp, pLinuxSysmanImp);

    ze_result_t result = pSysmanProductHelper->getMemoryProperties(&properties, pLinuxSysmanImp, pDrm, pLinuxSysmanImp->getSysmanKmdInterface(), subDeviceId, isSubdevice);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
    EXPECT_EQ(properties.numChannels, -1);
    EXPECT_EQ(properties.busWidth, -1);
    EXPECT_EQ(properties.type, ZES_MEM_TYPE_LPDDR5X);
    EXPECT_EQ(properties.physicalSize, NEO::probedSizeRegionFour);
}

TEST_F(SysmanProductHelperMemoryXeTestCri, GivenSysmanProductHelperInstanceAndNumOfMemChannelIsZeroWhenCallingGetMemoryPropertiesThenChannelCountAndBusWidthAreUnknown) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        if (fd == 5) {
            memcpy(buf, mockGfspGuid.data(), count);
        } else if (fd == 6 && offset == mockCriOffsetMsuBitmask) {
            memcpy(buf, &mockCriMsuBitmask, count);
        } else if (fd == 6 && offset == mockCriOffsetNumOfMemChannel) {
            uint32_t channelCountPerMsu = 0;
            memcpy(buf, &channelCountPerMsu, count);
        }
        return count;
    });

    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    zes_mem_properties_t properties = {};
    bool isSubdevice = true;
    uint32_t subDeviceId = 1;

    auto pDrm = setUpMemoryPropertiesForCriProductHelperTest(pSysmanDeviceImp, pLinuxSysmanImp);

    ze_result_t result = pSysmanProductHelper->getMemoryProperties(&properties, pLinuxSysmanImp, pDrm, pLinuxSysmanImp->getSysmanKmdInterface(), subDeviceId, isSubdevice);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
    EXPECT_EQ(properties.numChannels, -1);
    EXPECT_EQ(properties.busWidth, -1);
    EXPECT_EQ(properties.type, ZES_MEM_TYPE_LPDDR5X);
    EXPECT_EQ(properties.physicalSize, NEO::probedSizeRegionFour);
}

TEST_F(SysmanProductHelperMemoryXeTestCri, GivenNumOfMemChannelIsOutOfRangeWhenCallingGetMemoryPropertiesThenChannelCountAndBusWidthAreUnknown) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        if (fd == 5) {
            memcpy(buf, mockGfspGuid.data(), count);
        } else if (fd == 6 && offset == mockCriOffsetMsuBitmask) {
            memcpy(buf, &mockCriMsuBitmask, count);
        } else if (fd == 6 && offset == mockCriOffsetNumOfMemChannel) {
            // 19 enabled MSUs x this value overflows a 32 bit multiply, which would report a
            // negative channel count instead of reporting the value as unknown.
            uint32_t channelCountPerMsu = std::numeric_limits<uint32_t>::max();
            memcpy(buf, &channelCountPerMsu, count);
        }
        return count;
    });

    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    zes_mem_properties_t properties = {};
    bool isSubdevice = true;
    uint32_t subDeviceId = 1;

    auto pDrm = setUpMemoryPropertiesForCriProductHelperTest(pSysmanDeviceImp, pLinuxSysmanImp);

    ze_result_t result = pSysmanProductHelper->getMemoryProperties(&properties, pLinuxSysmanImp, pDrm, pLinuxSysmanImp->getSysmanKmdInterface(), subDeviceId, isSubdevice);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
    EXPECT_EQ(properties.numChannels, -1);
    EXPECT_EQ(properties.busWidth, -1);
    EXPECT_EQ(properties.type, ZES_MEM_TYPE_LPDDR5X);
    EXPECT_EQ(properties.physicalSize, NEO::probedSizeRegionFour);
}

TEST_F(SysmanProductHelperMemoryXeTestCri, GivenMsuBitmaskWithBitsBeyondMaxMsuCountWhenCallingGetMemoryPropertiesThenReservedBitsAreIgnored) {
    // 19 enabled MSUs once bit 20 is masked off, x 4 channels per MSU
    const int32_t expectedNumChannels = 76;
    // 19 enabled MSUs x 64 bit data width per MSU
    const int32_t expectedBusWidth = 1216;

    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        if (fd == 5) {
            memcpy(buf, mockGfspGuid.data(), count);
        } else if (fd == 6 && offset == mockCriOffsetMsuBitmask) {
            memcpy(buf, &mockCriMsuBitmaskWithReservedBit, count);
        } else if (fd == 6 && offset == mockCriOffsetNumOfMemChannel) {
            memcpy(buf, &mockCriChannelCountPerMsu, count);
        }
        return count;
    });

    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    zes_mem_properties_t properties = {};
    bool isSubdevice = true;
    uint32_t subDeviceId = 1;

    auto pDrm = setUpMemoryPropertiesForCriProductHelperTest(pSysmanDeviceImp, pLinuxSysmanImp);

    ze_result_t result = pSysmanProductHelper->getMemoryProperties(&properties, pLinuxSysmanImp, pDrm, pLinuxSysmanImp->getSysmanKmdInterface(), subDeviceId, isSubdevice);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
    EXPECT_EQ(properties.numChannels, expectedNumChannels);
    EXPECT_EQ(properties.busWidth, expectedBusWidth);
}

static std::vector<zes_mem_handle_t> getMemoryHandlesForXeProductHelperTest(zes_device_handle_t device) {
    uint32_t count = 0;
    EXPECT_EQ(zesDeviceEnumMemoryModules(device, &count, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_GT(count, 0u);

    std::vector<zes_mem_handle_t> handles(count, nullptr);
    EXPECT_EQ(zesDeviceEnumMemoryModules(device, &count, handles.data()), ZE_RESULT_SUCCESS);
    return handles;
}

TEST_F(SysmanProductHelperMemoryXeTestCri, GivenMemoryVendorIdExtensionWhenCallingZesMemoryGetPropertiesThenValidVendorIdIsReturned) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        if (fd == 5) {
            memcpy(buf, mockGfspGuid.data(), count);
        } else if (fd == 8) {
            memcpy(buf, mockNonGfspGuid.data(), count);
        } else if (fd == 6 && offset == mockMemVendorIdOffset) {
            uint32_t vendorId = mockMemVendorId;
            memcpy(buf, &vendorId, count);
        }
        return count;
    });

    debugManager.flags.EnableLocalMemory.set(1);
    auto pDrm = setUpMemoryDrmForXeProductHelperTest(pSysmanDeviceImp);
    pDrm->setMemoryInfoWithDefaultRegions();
    auto handles = getMemoryHandlesForXeProductHelperTest(pSysmanDevice->toHandle());

    for (auto handle : handles) {
        ASSERT_NE(nullptr, handle);
        zes_mem_properties_t properties = {};
        zes_memory_vendor_info_ext_properties_t vendorIdProperties = {ZES_STRUCTURE_TYPE_MEMORY_VENDOR_INFO_EXT_PROPERTIES};
        properties.pNext = &vendorIdProperties;

        EXPECT_EQ(zesMemoryGetProperties(handle, &properties), ZE_RESULT_SUCCESS);
        EXPECT_EQ(properties.pNext, &vendorIdProperties);
        EXPECT_EQ(vendorIdProperties.vendorId, mockMemVendorId);
        EXPECT_EQ(vendorIdProperties.length, 0u);
        EXPECT_STREQ(vendorIdProperties.vendorName, "");
    }
}

TEST_F(SysmanProductHelperMemoryXeTestCri, GivenMemoryVendorIdExtensionAndNoTelemNodesAvailableWhenCallingZesMemoryGetPropertiesThenZeroVendorIdAndSuccessIsReturned) {
    debugManager.flags.EnableLocalMemory.set(1);
    auto pDrm = setUpMemoryDrmForXeProductHelperTest(pSysmanDeviceImp);
    pDrm->setMemoryInfoWithDefaultRegions();
    auto handles = getMemoryHandlesForXeProductHelperTest(pSysmanDevice->toHandle());

    for (auto handle : handles) {
        ASSERT_NE(nullptr, handle);
        zes_mem_properties_t properties = {};
        zes_memory_vendor_info_ext_properties_t vendorIdProperties = {ZES_STRUCTURE_TYPE_MEMORY_VENDOR_INFO_EXT_PROPERTIES};
        vendorIdProperties.vendorId = mockMemVendorId;
        properties.pNext = &vendorIdProperties;

        EXPECT_EQ(zesMemoryGetProperties(handle, &properties), ZE_RESULT_SUCCESS);
        EXPECT_EQ(vendorIdProperties.vendorId, 0u);
    }
}

TEST_F(SysmanProductHelperMemoryXeTestCri, GivenChainedExtensionsWhenCallingZesMemoryGetPropertiesThenVendorIdIsFilledAndSuccessIsReturned) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        if (fd == 5) {
            memcpy(buf, mockGfspGuid.data(), count);
        } else if (fd == 8) {
            memcpy(buf, mockNonGfspGuid.data(), count);
        } else if (fd == 6 && offset == mockMemVendorIdOffset) {
            uint32_t vendorId = mockMemVendorId;
            memcpy(buf, &vendorId, count);
        }
        return count;
    });

    debugManager.flags.EnableLocalMemory.set(1);
    auto pDrm = setUpMemoryDrmForXeProductHelperTest(pSysmanDeviceImp);
    pDrm->setMemoryInfoWithDefaultRegions();
    auto handles = getMemoryHandlesForXeProductHelperTest(pSysmanDevice->toHandle());

    for (auto handle : handles) {
        ASSERT_NE(nullptr, handle);
        zes_mem_properties_t properties = {};
        zes_memory_vendor_info_ext_properties_t vendorIdProperties = {ZES_STRUCTURE_TYPE_MEMORY_VENDOR_INFO_EXT_PROPERTIES};
        zes_base_properties_t unsupportedProperties = {ZES_STRUCTURE_TYPE_MEM_PROPERTIES};
        unsupportedProperties.pNext = &vendorIdProperties;
        properties.pNext = &unsupportedProperties;

        EXPECT_EQ(zesMemoryGetProperties(handle, &properties), ZE_RESULT_SUCCESS);
        EXPECT_EQ(vendorIdProperties.vendorId, mockMemVendorId);
    }
}

TEST_F(SysmanProductHelperMemoryXeTestCri, GivenSysmanProductHelperInstanceAndKeyOffsetMapIsNotAvailableWhenCallingGetMemoryVendorIdThenErrorIsReturned) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        if (fd == 5 || fd == 8) {
            memcpy(buf, mockNonGfspGuid.data(), count);
        }
        return count;
    });

    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    uint32_t vendorId = 0;

    ze_result_t result = pSysmanProductHelper->getMemoryVendorId(pLinuxSysmanImp, &vendorId);
    EXPECT_EQ(result, ZE_RESULT_ERROR_UNSUPPORTED_FEATURE);
}

TEST_F(SysmanProductHelperMemoryXeTestCri, GivenSysmanProductHelperInstanceAndReadValueFailsWhenCallingGetMemoryVendorIdThenErrorIsReturned) {
    VariableBackup<int> mockErrno(&errno);
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        if (fd == 5) {
            memcpy(buf, mockGfspGuid.data(), count);
        } else if (fd == 8) {
            memcpy(buf, mockNonGfspGuid.data(), count);
        } else if (fd == 6 && offset == mockMemVendorIdOffset) {
            errno = ENOENT;
            return -1;
        }
        return count;
    });

    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    uint32_t vendorId = 0;

    ze_result_t result = pSysmanProductHelper->getMemoryVendorId(pLinuxSysmanImp, &vendorId);
    EXPECT_EQ(result, ZE_RESULT_ERROR_NOT_AVAILABLE);
}

constexpr uint64_t mockCriTransactionSize = 64;
constexpr uint64_t mockCriCounterUpperBits = 0x12345678ull << 32;
constexpr off_t mockCriMsu0Mb0WriteOffset = 680;
constexpr off_t mockCriMsu0Mb0ReadOffset = 688;
constexpr off_t mockCriMsu1Mb1WriteOffset = 800;
constexpr off_t mockCriMsu1Mb1ReadOffset = 808;
constexpr off_t mockCriDisabledMsu3Mb0WriteOffset = 920;
constexpr off_t mockCriDisabledMsu3Mb0ReadOffset = 928;
constexpr uint64_t mockCriExpectedReadRequests = 0x200 + 0x300;
constexpr uint64_t mockCriExpectedWriteRequests = 0x200 + 0x100;
constexpr off_t mockCriLpddrTimestampOffset = 664;
constexpr uint64_t mockCriLpddrTimestampTickToMicroSecs = 100;

static uint32_t mockBandwidthSampleIndex = 0;
static uint32_t mockBandwidthSampleMsuBitmask = mockCriMsuBitmask;
static bool mockBandwidthSampleCounterReadFails = false;
static std::vector<uint64_t> mockLpddrTimestamps = {};
static uint32_t mockLpddrTimestampReadCount = 0;
static uint32_t mockLpddrTimestampFailingRead = 0;
static uint32_t mockMsu0Mb0ReadCounterReadCount = 0;

static uint64_t getMockLpddrTimestamp() {
    const uint32_t readIndex = mockLpddrTimestampReadCount++;
    if (mockLpddrTimestamps.empty()) {
        return 0u;
    }
    return mockLpddrTimestamps[std::min<size_t>(readIndex, mockLpddrTimestamps.size() - 1)];
}

static uint64_t getMockCriBandwidthCounterValue(off_t offset) {
    const bool isEndSample = mockBandwidthSampleIndex > 0;
    switch (offset) {
    case mockCriMsu0Mb0ReadOffset:
        return mockCriCounterUpperBits | (isEndSample ? 0x100u : 0xFFFFFF00u);
    case mockCriMsu0Mb0WriteOffset:
        return isEndSample ? 0x100u : 0x7FFFFF00u;
    case mockCriMsu1Mb1ReadOffset:
        return isEndSample ? 1000u + 0x300u : 1000u;
    case mockCriMsu1Mb1WriteOffset:
        return isEndSample ? 2000u + 0x100u : 2000u;
    case mockCriDisabledMsu3Mb0ReadOffset:
    case mockCriDisabledMsu3Mb0WriteOffset:
        return isEndSample ? 0x70000000u : 0u;
    default:
        return 0u;
    }
}

static ssize_t mockCriBandwidthSamplePread(int fd, void *buf, size_t count, off_t offset) {
    const std::string oobmsmGuid = "0x5e2fa230";
    if (fd == 4) {
        uint64_t telemOffset = 0;
        memcpy(buf, &telemOffset, count);
    } else if (fd == 5) {
        memcpy(buf, oobmsmGuid.data(), count);
    } else if (fd == 6 && offset == mockCriLpddrTimestampOffset) {
        if (mockLpddrTimestampReadCount + 1 == mockLpddrTimestampFailingRead) {
            mockLpddrTimestampReadCount++;
            return -1;
        }
        uint64_t timestamp = getMockLpddrTimestamp();
        memcpy(buf, &timestamp, count);
    } else if (fd == 6) {
        if (mockBandwidthSampleCounterReadFails) {
            return -1;
        }
        if (offset == mockCriMsu0Mb0ReadOffset) {
            mockMsu0Mb0ReadCounterReadCount++;
        }
        uint64_t counterValue = getMockCriBandwidthCounterValue(offset);
        memcpy(buf, &counterValue, count);
    } else if (fd == 11) {
        memcpy(buf, mockGfspGuid.data(), count);
    } else if (fd == 12 && offset == mockCriOffsetMsuBitmask) {
        memcpy(buf, &mockBandwidthSampleMsuBitmask, count);
    }
    return count;
}

class SysmanProductHelperMemoryBandwidthSampleTest : public SysmanProductHelperMemoryXeTest {
  protected:
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink{&NEO::SysCalls::sysCallsReadlink, &mockReadLinkSuccess};
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen{&NEO::SysCalls::sysCallsOpen, &mockOpenSuccess};
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread{&NEO::SysCalls::sysCallsPread, &mockCriBandwidthSamplePread};
    VariableBackup<uint32_t> backupSampleIndex{&mockBandwidthSampleIndex, 0u};
    VariableBackup<uint32_t> backupMsuBitmask{&mockBandwidthSampleMsuBitmask, uint32_t{mockCriMsuBitmask}};
    VariableBackup<bool> backupCounterReadFails{&mockBandwidthSampleCounterReadFails, false};
    VariableBackup<std::vector<uint64_t>> backupLpddrTimestamps{&mockLpddrTimestamps, {}};
    VariableBackup<uint32_t> backupLpddrTimestampReadCount{&mockLpddrTimestampReadCount, 0u};
    VariableBackup<uint32_t> backupLpddrTimestampFailingRead{&mockLpddrTimestampFailingRead, 0u};
    VariableBackup<uint32_t> backupMsu0Mb0ReadCounterReadCount{&mockMsu0Mb0ReadCounterReadCount, 0u};
    std::unique_ptr<SysmanProductHelper> pSysmanProductHelper;
    const uint32_t subdeviceId = 0;

    void SetUp() override {
        SysmanProductHelperMemoryXeTest::SetUp();
        pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    }

    static constexpr size_t sampleMagicOffset = 0;
    static constexpr size_t sampleLayoutVersionOffset = sampleMagicOffset + sizeof(uint32_t);
    static constexpr size_t sampleSourceIdOffset = sampleLayoutVersionOffset + sizeof(uint32_t);
    static constexpr size_t sampleSubdeviceIdOffset = sampleSourceIdOffset + sizeof(uint64_t);
    static constexpr size_t sampleMsuBitmaskOffset = sampleSubdeviceIdOffset + sizeof(uint32_t);
    static constexpr size_t sampleTimestampOffset = sampleMsuBitmaskOffset + sizeof(uint32_t);
    static constexpr uint64_t sampleIntervalUs = 1000000;

    zes_mem_bandwidth_sample_properties_t getSampleProperties() {
        zes_mem_bandwidth_sample_properties_t properties = {ZES_STRUCTURE_TYPE_MEM_BANDWIDTH_SAMPLE_PROPERTIES};
        pSysmanProductHelper->getMemoryBandwidthSampleProperties(&properties);
        return properties;
    }

    static uint64_t getSampleTimestamp(const std::vector<uint8_t> &sample) {
        uint64_t timestamp = 0;
        memcpy(&timestamp, sample.data() + sampleTimestampOffset, sizeof(timestamp));
        return timestamp;
    }

    static void setSampleTimestamp(std::vector<uint8_t> &sample, uint64_t timestamp) {
        memcpy(sample.data() + sampleTimestampOffset, &timestamp, sizeof(timestamp));
    }

    void takeStartAndEndSamples(std::vector<uint8_t> &startSample, std::vector<uint8_t> &endSample) {
        mockBandwidthSampleIndex = 0;
        EXPECT_EQ(ZE_RESULT_SUCCESS, pSysmanProductHelper->getMemoryBandwidthSample(pLinuxSysmanImp, subdeviceId, startSample.size(), startSample.data()));
        mockBandwidthSampleIndex = 1;
        EXPECT_EQ(ZE_RESULT_SUCCESS, pSysmanProductHelper->getMemoryBandwidthSample(pLinuxSysmanImp, subdeviceId, endSample.size(), endSample.data()));
        setSampleTimestamp(endSample, getSampleTimestamp(startSample) + sampleIntervalUs);
    }
};

using SysmanProductHelperMemoryBandwidthSampleTestCri = SysmanPlatformFixture<SysmanProductHelperMemoryBandwidthSampleTest, IGFX_CRI>;

TEST_F(SysmanProductHelperMemoryBandwidthSampleTestCri, GivenMemoryBandwidthSamplePropertiesWhenGettingThemThenSampleSizeAndSampleIntervalsAreReturned) {
    zes_mem_bandwidth_sample_properties_t properties = {ZES_STRUCTURE_TYPE_MEM_BANDWIDTH_SAMPLE_PROPERTIES};
    pSysmanProductHelper->getMemoryBandwidthSampleProperties(&properties);
    EXPECT_GT(properties.sampleSize, 0u);
    EXPECT_EQ(0u, properties.minSampleIntervalUs);
    EXPECT_EQ(2500000u, properties.maxSampleIntervalUs);
}

TEST_F(SysmanProductHelperMemoryBandwidthSampleTestCri, GivenTwoSamplesWithWrappedCountersWhenCalculatingMemoryBandwidthThenBandwidthOfEnabledMsusIsReturned) {
    std::vector<uint8_t> startSample(getSampleProperties().sampleSize);
    std::vector<uint8_t> endSample(getSampleProperties().sampleSize);
    takeStartAndEndSamples(startSample, endSample);

    zes_mem_bandwidth_sample_result_t bandwidth = {ZES_STRUCTURE_TYPE_MEM_BANDWIDTH_SAMPLE_RESULT};
    EXPECT_EQ(ZE_RESULT_SUCCESS, pSysmanProductHelper->calculateMemoryBandwidthFromSamples(pLinuxSysmanImp, subdeviceId, startSample.size(), startSample.data(), endSample.data(), &bandwidth));
    EXPECT_EQ(bandwidth.stype, ZES_STRUCTURE_TYPE_MEM_BANDWIDTH_SAMPLE_RESULT);
    EXPECT_EQ(bandwidth.intervalUs, sampleIntervalUs);
    EXPECT_EQ(bandwidth.readBandwidth, mockCriExpectedReadRequests * mockCriTransactionSize);
    EXPECT_EQ(bandwidth.writeBandwidth, mockCriExpectedWriteRequests * mockCriTransactionSize);
}

TEST_F(SysmanProductHelperMemoryBandwidthSampleTestCri, GivenSampleSizeSmallerThanRequiredWhenGettingOrCalculatingMemoryBandwidthSampleThenInvalidSizeIsReturned) {
    std::vector<uint8_t> sample(getSampleProperties().sampleSize);
    zes_mem_bandwidth_sample_result_t bandwidth = {ZES_STRUCTURE_TYPE_MEM_BANDWIDTH_SAMPLE_RESULT};
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_SIZE, pSysmanProductHelper->getMemoryBandwidthSample(pLinuxSysmanImp, subdeviceId, sample.size() - 1, sample.data()));
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_SIZE, pSysmanProductHelper->calculateMemoryBandwidthFromSamples(pLinuxSysmanImp, subdeviceId, sample.size() - 1, sample.data(), sample.data(), &bandwidth));
}

TEST_F(SysmanProductHelperMemoryBandwidthSampleTestCri, GivenNoTelemNodesAvailableWhenGettingMemoryBandwidthSampleThenUnsupportedFeatureIsReturned) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLinkFails(&NEO::SysCalls::sysCallsReadlink, [](const char *path, char *buf, size_t bufsize) -> int {
        return -1;
    });
    std::vector<uint8_t> sample(getSampleProperties().sampleSize);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pSysmanProductHelper->getMemoryBandwidthSample(pLinuxSysmanImp, subdeviceId, sample.size(), sample.data()));
}

TEST_F(SysmanProductHelperMemoryBandwidthSampleTestCri, GivenMsuBitmaskIsZeroWhenGettingMemoryBandwidthSampleThenNotAvailableIsReturned) {
    mockBandwidthSampleMsuBitmask = 0;
    std::vector<uint8_t> sample(getSampleProperties().sampleSize);
    EXPECT_EQ(ZE_RESULT_ERROR_NOT_AVAILABLE, pSysmanProductHelper->getMemoryBandwidthSample(pLinuxSysmanImp, subdeviceId, sample.size(), sample.data()));
}

TEST_F(SysmanProductHelperMemoryBandwidthSampleTestCri, GivenCounterReadFailsWhenGettingMemoryBandwidthSampleThenNotAvailableIsReturned) {
    mockBandwidthSampleCounterReadFails = true;
    std::vector<uint8_t> sample(getSampleProperties().sampleSize);
    EXPECT_EQ(ZE_RESULT_ERROR_NOT_AVAILABLE, pSysmanProductHelper->getMemoryBandwidthSample(pLinuxSysmanImp, subdeviceId, sample.size(), sample.data()));
}

TEST_F(SysmanProductHelperMemoryBandwidthSampleTestCri, GivenSamplesNotTakenWithGetMemoryBandwidthSampleWhenCalculatingMemoryBandwidthThenInvalidArgumentIsReturned) {
    std::vector<uint8_t> validSample(getSampleProperties().sampleSize);
    std::vector<uint8_t> zeroSample(getSampleProperties().sampleSize, 0);
    EXPECT_EQ(ZE_RESULT_SUCCESS, pSysmanProductHelper->getMemoryBandwidthSample(pLinuxSysmanImp, subdeviceId, validSample.size(), validSample.data()));
    const uint64_t validTimestamp = getSampleTimestamp(validSample);

    zes_mem_bandwidth_sample_result_t bandwidth = {ZES_STRUCTURE_TYPE_MEM_BANDWIDTH_SAMPLE_RESULT};
    setSampleTimestamp(zeroSample, validTimestamp - 1);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, pSysmanProductHelper->calculateMemoryBandwidthFromSamples(pLinuxSysmanImp, subdeviceId, zeroSample.size(), zeroSample.data(), validSample.data(), &bandwidth));
    setSampleTimestamp(zeroSample, validTimestamp + 1);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, pSysmanProductHelper->calculateMemoryBandwidthFromSamples(pLinuxSysmanImp, subdeviceId, zeroSample.size(), validSample.data(), zeroSample.data(), &bandwidth));
}

TEST_F(SysmanProductHelperMemoryBandwidthSampleTestCri, GivenSamplesOfAnotherSubdeviceWhenCalculatingMemoryBandwidthThenInvalidArgumentIsReturned) {
    std::vector<uint8_t> startSample(getSampleProperties().sampleSize);
    std::vector<uint8_t> endSample(getSampleProperties().sampleSize);
    takeStartAndEndSamples(startSample, endSample);

    zes_mem_bandwidth_sample_result_t bandwidth = {ZES_STRUCTURE_TYPE_MEM_BANDWIDTH_SAMPLE_RESULT};
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, pSysmanProductHelper->calculateMemoryBandwidthFromSamples(pLinuxSysmanImp, subdeviceId + 1, startSample.size(), startSample.data(), endSample.data(), &bandwidth));
}

TEST_F(SysmanProductHelperMemoryBandwidthSampleTestCri, GivenSampleWithSingleCorruptedHeaderFieldWhenCalculatingMemoryBandwidthThenInvalidArgumentIsReturned) {
    std::vector<uint8_t> startSample(getSampleProperties().sampleSize);
    std::vector<uint8_t> endSample(getSampleProperties().sampleSize);
    takeStartAndEndSamples(startSample, endSample);

    constexpr size_t headerFieldOffsets[] = {sampleMagicOffset, sampleLayoutVersionOffset, sampleSourceIdOffset, sampleSubdeviceIdOffset};

    zes_mem_bandwidth_sample_result_t bandwidth = {ZES_STRUCTURE_TYPE_MEM_BANDWIDTH_SAMPLE_RESULT};
    EXPECT_EQ(ZE_RESULT_SUCCESS, pSysmanProductHelper->calculateMemoryBandwidthFromSamples(pLinuxSysmanImp, subdeviceId, startSample.size(), startSample.data(), endSample.data(), &bandwidth));

    for (const auto offset : headerFieldOffsets) {
        for (auto *pCorruptedSample : {&startSample, &endSample}) {
            (*pCorruptedSample)[offset] ^= 0xFF;
            EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, pSysmanProductHelper->calculateMemoryBandwidthFromSamples(pLinuxSysmanImp, subdeviceId, startSample.size(), startSample.data(), endSample.data(), &bandwidth));
            (*pCorruptedSample)[offset] ^= 0xFF;
        }
    }
}

TEST_F(SysmanProductHelperMemoryBandwidthSampleTestCri, GivenEndSampleTakenBeforeStartSampleWhenCalculatingMemoryBandwidthThenInvalidArgumentIsReturned) {
    std::vector<uint8_t> startSample(getSampleProperties().sampleSize);
    std::vector<uint8_t> endSample(getSampleProperties().sampleSize);
    takeStartAndEndSamples(startSample, endSample);

    zes_mem_bandwidth_sample_result_t bandwidth = {ZES_STRUCTURE_TYPE_MEM_BANDWIDTH_SAMPLE_RESULT};
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, pSysmanProductHelper->calculateMemoryBandwidthFromSamples(pLinuxSysmanImp, subdeviceId, startSample.size(), endSample.data(), startSample.data(), &bandwidth));
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, pSysmanProductHelper->calculateMemoryBandwidthFromSamples(pLinuxSysmanImp, subdeviceId, startSample.size(), startSample.data(), startSample.data(), &bandwidth));
}

TEST_F(SysmanProductHelperMemoryBandwidthSampleTestCri, GivenSamplesTakenExactlyMaxSampleIntervalApartWhenCalculatingMemoryBandwidthThenSuccessIsReturned) {
    std::vector<uint8_t> startSample(getSampleProperties().sampleSize);
    std::vector<uint8_t> endSample(getSampleProperties().sampleSize);
    takeStartAndEndSamples(startSample, endSample);
    const uint64_t maxSampleIntervalUs = getSampleProperties().maxSampleIntervalUs;
    setSampleTimestamp(endSample, getSampleTimestamp(startSample) + maxSampleIntervalUs);

    zes_mem_bandwidth_sample_result_t bandwidth = {ZES_STRUCTURE_TYPE_MEM_BANDWIDTH_SAMPLE_RESULT};
    EXPECT_EQ(ZE_RESULT_SUCCESS, pSysmanProductHelper->calculateMemoryBandwidthFromSamples(pLinuxSysmanImp, subdeviceId, startSample.size(), startSample.data(), endSample.data(), &bandwidth));
    EXPECT_EQ(bandwidth.intervalUs, maxSampleIntervalUs);
}

TEST_F(SysmanProductHelperMemoryBandwidthSampleTestCri, GivenSamplesTakenMoreThanMaxSampleIntervalApartWhenCalculatingMemoryBandwidthThenInvalidArgumentIsReturned) {
    std::vector<uint8_t> startSample(getSampleProperties().sampleSize);
    std::vector<uint8_t> endSample(getSampleProperties().sampleSize);
    takeStartAndEndSamples(startSample, endSample);
    setSampleTimestamp(endSample, getSampleTimestamp(startSample) + getSampleProperties().maxSampleIntervalUs + 1);

    zes_mem_bandwidth_sample_result_t bandwidth = {ZES_STRUCTURE_TYPE_MEM_BANDWIDTH_SAMPLE_RESULT};
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, pSysmanProductHelper->calculateMemoryBandwidthFromSamples(pLinuxSysmanImp, subdeviceId, startSample.size(), startSample.data(), endSample.data(), &bandwidth));
}

TEST_F(SysmanProductHelperMemoryBandwidthSampleTestCri, GivenLpddrTimestampUnchangedWhileReadingCountersWhenGettingMemoryBandwidthSampleThenCountersAreReadOnceAndSampleTimestampIsLpddrTimestampInMicroseconds) {
    constexpr uint64_t lpddrTimestamp = 123456u;
    mockLpddrTimestamps = {lpddrTimestamp};
    std::vector<uint8_t> sample(getSampleProperties().sampleSize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, pSysmanProductHelper->getMemoryBandwidthSample(pLinuxSysmanImp, subdeviceId, sample.size(), sample.data()));
    EXPECT_EQ(lpddrTimestamp * mockCriLpddrTimestampTickToMicroSecs, getSampleTimestamp(sample));
    EXPECT_EQ(2u, mockLpddrTimestampReadCount);
    EXPECT_EQ(1u, mockMsu0Mb0ReadCounterReadCount);
}

TEST_F(SysmanProductHelperMemoryBandwidthSampleTestCri, GivenLpddrTimestampChangesWhileReadingCountersWhenGettingMemoryBandwidthSampleThenCountersAreReadAgainAndNewLpddrTimestampIsUsed) {
    constexpr uint64_t oldLpddrTimestamp = 1000u;
    constexpr uint64_t newLpddrTimestamp = 2031u;
    mockLpddrTimestamps = {oldLpddrTimestamp, newLpddrTimestamp};
    std::vector<uint8_t> sample(getSampleProperties().sampleSize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, pSysmanProductHelper->getMemoryBandwidthSample(pLinuxSysmanImp, subdeviceId, sample.size(), sample.data()));
    EXPECT_EQ(newLpddrTimestamp * mockCriLpddrTimestampTickToMicroSecs, getSampleTimestamp(sample));
    EXPECT_EQ(2u, mockLpddrTimestampReadCount);
    EXPECT_EQ(2u, mockMsu0Mb0ReadCounterReadCount);
}

TEST_F(SysmanProductHelperMemoryBandwidthSampleTestCri, GivenLpddrTimestampReadFailsBeforeReadingCountersWhenGettingMemoryBandwidthSampleThenErrorIsReturnedAndCountersAreNotRead) {
    mockLpddrTimestampFailingRead = 1;
    std::vector<uint8_t> sample(getSampleProperties().sampleSize);
    EXPECT_NE(ZE_RESULT_SUCCESS, pSysmanProductHelper->getMemoryBandwidthSample(pLinuxSysmanImp, subdeviceId, sample.size(), sample.data()));
    EXPECT_EQ(0u, mockMsu0Mb0ReadCounterReadCount);
}

TEST_F(SysmanProductHelperMemoryBandwidthSampleTestCri, GivenLpddrTimestampReadFailsAfterReadingCountersWhenGettingMemoryBandwidthSampleThenErrorIsReturned) {
    mockLpddrTimestampFailingRead = 2;
    std::vector<uint8_t> sample(getSampleProperties().sampleSize);
    EXPECT_NE(ZE_RESULT_SUCCESS, pSysmanProductHelper->getMemoryBandwidthSample(pLinuxSysmanImp, subdeviceId, sample.size(), sample.data()));
    EXPECT_EQ(1u, mockMsu0Mb0ReadCounterReadCount);
}

TEST_F(SysmanProductHelperMemoryBandwidthSampleTestCri, GivenCounterReadFailsAfterLpddrTimestampChangedWhenGettingMemoryBandwidthSampleThenNotAvailableIsReturned) {
    mockLpddrTimestamps = {1000u, 2031u};
    std::vector<uint8_t> sample(getSampleProperties().sampleSize);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> failSecondCounterRead(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        if (fd == 6 && offset == mockCriMsu0Mb0ReadOffset && mockMsu0Mb0ReadCounterReadCount == 1) {
            return -1;
        }
        return mockCriBandwidthSamplePread(fd, buf, count, offset);
    });
    EXPECT_EQ(ZE_RESULT_ERROR_NOT_AVAILABLE, pSysmanProductHelper->getMemoryBandwidthSample(pLinuxSysmanImp, subdeviceId, sample.size(), sample.data()));
}

TEST_F(SysmanProductHelperMemoryBandwidthSampleTestCri, GivenSamplesWithDifferentMsuBitmaskWhenCalculatingMemoryBandwidthThenInvalidArgumentIsReturned) {
    std::vector<uint8_t> startSample(getSampleProperties().sampleSize);
    std::vector<uint8_t> endSample(getSampleProperties().sampleSize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, pSysmanProductHelper->getMemoryBandwidthSample(pLinuxSysmanImp, subdeviceId, startSample.size(), startSample.data()));
    mockBandwidthSampleMsuBitmask = mockCriMsuBitmask & ~1u;
    EXPECT_EQ(ZE_RESULT_SUCCESS, pSysmanProductHelper->getMemoryBandwidthSample(pLinuxSysmanImp, subdeviceId, endSample.size(), endSample.data()));
    setSampleTimestamp(endSample, getSampleTimestamp(startSample) + sampleIntervalUs);

    zes_mem_bandwidth_sample_result_t bandwidth = {ZES_STRUCTURE_TYPE_MEM_BANDWIDTH_SAMPLE_RESULT};
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, pSysmanProductHelper->calculateMemoryBandwidthFromSamples(pLinuxSysmanImp, subdeviceId, startSample.size(), startSample.data(), endSample.data(), &bandwidth));
}

TEST_F(SysmanProductHelperMemoryXeTest, GivenSysmanProductHelperInstanceWhenCallingMemoryBandwidthSampleFunctionsThenZeroSampleSizeAndUnsupportedFeatureAreReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    zes_mem_bandwidth_sample_properties_t properties = {ZES_STRUCTURE_TYPE_MEM_BANDWIDTH_SAMPLE_PROPERTIES, nullptr, 1u, 1u, 1u};
    zes_mem_bandwidth_sample_result_t bandwidth = {ZES_STRUCTURE_TYPE_MEM_BANDWIDTH_SAMPLE_RESULT};
    std::vector<uint8_t> sample(64);
    pSysmanProductHelper->getMemoryBandwidthSampleProperties(&properties);
    EXPECT_EQ(0u, properties.sampleSize);
    EXPECT_EQ(0u, properties.minSampleIntervalUs);
    EXPECT_EQ(0u, properties.maxSampleIntervalUs);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pSysmanProductHelper->getMemoryBandwidthSample(pLinuxSysmanImp, 0, sample.size(), sample.data()));
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pSysmanProductHelper->calculateMemoryBandwidthFromSamples(pLinuxSysmanImp, 0, sample.size(), sample.data(), sample.data(), &bandwidth));
}

} // namespace ult
} // namespace Sysman
} // namespace L0
