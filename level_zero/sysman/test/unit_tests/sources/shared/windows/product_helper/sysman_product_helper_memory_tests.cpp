/*
 * Copyright (C) 2024-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/os_interface/windows/mock_sys_calls.h"
#include "shared/test/common/test_macros/hw_test.h"

#include "level_zero/sysman/source/api/memory/windows/sysman_os_memory_imp.h"
#include "level_zero/sysman/test/unit_tests/common/sysman_platform_fixture.h"
#include "level_zero/sysman/test/unit_tests/common/sysman_platform_param_fixture.h"
#include "level_zero/sysman/test/unit_tests/sources/memory/windows/mock_memory.h"
#include "level_zero/sysman/test/unit_tests/sources/shared/windows/product_helper/mock_cri_pmt_telemetry.h"
#include "level_zero/sysman/test/unit_tests/sources/windows/mock_sysman_fixture.h"

#include <cstring>
#include <map>
#include <string>

namespace L0 {
namespace Sysman {
namespace ult {

const std::map<std::string, std::pair<uint32_t, uint32_t>> dummyKeyOffsetMap = {
    {{"MSU_BITMASK", {922, 1}},
     {"VRAM_BANDWIDTH", {14, 0}},
     {"GDDR0_CH0_GT_32B_RD_REQ_UPPER", {94, 1}},
     {"GDDR0_CH0_GT_32B_RD_REQ_LOWER", {95, 1}},
     {"GDDR0_CH1_GT_32B_RD_REQ_UPPER", {114, 1}},
     {"GDDR0_CH1_GT_32B_RD_REQ_LOWER", {115, 1}},
     {"GDDR0_CH0_DISPLAYVC0_32B_RD_REQ_UPPER", {102, 1}},
     {"GDDR0_CH0_DISPLAYVC0_32B_RD_REQ_LOWER", {103, 1}},
     {"GDDR0_CH1_DISPLAYVC0_32B_RD_REQ_UPPER", {122, 1}},
     {"GDDR0_CH1_DISPLAYVC0_32B_RD_REQ_LOWER", {123, 1}},
     {"GDDR0_CH0_SOC_32B_RD_REQ_UPPER", {106, 1}},
     {"GDDR0_CH0_SOC_32B_RD_REQ_LOWER", {107, 1}},
     {"GDDR0_CH1_SOC_32B_RD_REQ_UPPER", {126, 1}},
     {"GDDR0_CH1_SOC_32B_RD_REQ_LOWER", {127, 1}},
     {"GDDR0_CH0_SOC_32B_WR_REQ_UPPER", {110, 1}},
     {"GDDR0_CH0_SOC_32B_WR_REQ_LOWER", {111, 1}},
     {"GDDR0_CH1_SOC_32B_WR_REQ_UPPER", {130, 1}},
     {"GDDR0_CH1_SOC_32B_WR_REQ_LOWER", {131, 1}},
     {"GDDR_TELEM_CAPTURE_TIMESTAMP_UPPER", {93, 1}},
     {"GDDR_TELEM_CAPTURE_TIMESTAMP_LOWER", {92, 1}},
     {"GDDR0_CH0_GT_64B_RD_REQ_UPPER", {96, 1}},
     {"GDDR0_CH0_GT_64B_RD_REQ_LOWER", {97, 1}},
     {"GDDR0_CH1_GT_64B_RD_REQ_UPPER", {116, 1}},
     {"GDDR0_CH1_GT_64B_RD_REQ_LOWER", {117, 1}},
     {"GDDR0_CH0_DISPLAYVC0_64B_RD_REQ_UPPER", {104, 1}},
     {"GDDR0_CH0_DISPLAYVC0_64B_RD_REQ_LOWER", {105, 1}},
     {"GDDR0_CH1_DISPLAYVC0_64B_RD_REQ_UPPER", {124, 1}},
     {"GDDR0_CH1_DISPLAYVC0_64B_RD_REQ_LOWER", {125, 1}},
     {"GDDR0_CH0_SOC_64B_RD_REQ_UPPER", {108, 1}},
     {"GDDR0_CH0_SOC_64B_RD_REQ_LOWER", {109, 1}},
     {"GDDR0_CH1_SOC_64B_RD_REQ_UPPER", {128, 1}},
     {"GDDR0_CH1_SOC_64B_RD_REQ_LOWER", {129, 1}},
     {"GDDR0_CH0_SOC_64B_WR_REQ_UPPER", {112, 1}},
     {"GDDR0_CH0_SOC_64B_WR_REQ_LOWER", {113, 1}},
     {"GDDR0_CH1_SOC_64B_WR_REQ_UPPER", {132, 1}},
     {"GDDR0_CH1_SOC_64B_WR_REQ_LOWER", {133, 1}},
     {"GDDR0_CH0_GT_32B_WR_REQ_UPPER", {98, 1}},
     {"GDDR0_CH0_GT_32B_WR_REQ_LOWER", {99, 1}},
     {"GDDR0_CH1_GT_32B_WR_REQ_UPPER", {118, 1}},
     {"GDDR0_CH1_GT_32B_WR_REQ_LOWER", {119, 1}},
     {"GDDR0_CH0_GT_64B_WR_REQ_UPPER", {100, 1}},
     {"GDDR0_CH0_GT_64B_WR_REQ_LOWER", {101, 1}},
     {"GDDR0_CH1_GT_64B_WR_REQ_UPPER", {120, 1}},
     {"GDDR0_CH1_GT_64B_WR_REQ_LOWER", {121, 1}}}};

class SysmanDeviceMemoryHelperFixture : public SysmanDeviceFixture {
  protected:
    std::unique_ptr<MockMemoryKmdSysManager> pKmdSysManager;
    L0::Sysman::KmdSysManager *pOriginalKmdSysManager = nullptr;
    PublicPlatformMonitoringTech *pPmt = nullptr;

    void SetUp() override {
        SysmanDeviceFixture::SetUp();

        pKmdSysManager.reset(new MockMemoryKmdSysManager);

        pKmdSysManager->allowSetCalls = true;

        pOriginalKmdSysManager = pWddmSysmanImp->pKmdSysManager;
        pWddmSysmanImp->pKmdSysManager = pKmdSysManager.get();

        pPmt = new PublicPlatformMonitoringTech(pWddmSysmanImp->getSysmanProductHelper(), 0, 0, 0);
        pPmt->keyOffsetMap = dummyKeyOffsetMap;
        pPmt->deviceInterface = L0::Sysman::ult::deviceInterface;
        pWddmSysmanImp->pPmt.reset(pPmt);

        pSysmanDeviceImp->pMemoryHandleContext->handleList.clear();
        getMemoryHandles(0);
    }

    void TearDown() override {
        pWddmSysmanImp->pKmdSysManager = pOriginalKmdSysManager;
        SysmanDeviceFixture::TearDown();
    }

    std::vector<zes_mem_handle_t> getMemoryHandles(uint32_t count) {
        std::vector<zes_mem_handle_t> handles(count, nullptr);
        EXPECT_EQ(zesDeviceEnumMemoryModules(pSysmanDevice->toHandle(), &count, handles.data()), ZE_RESULT_SUCCESS);
        return handles;
    }

    MockMemoryManagerSysman *pMemoryManager = nullptr;
};

using SysmanDeviceMemoryHelperFixtureBmg = SysmanPlatformFixture<SysmanDeviceMemoryHelperFixture, IGFX_BMG>;

TEST_F(SysmanDeviceMemoryHelperFixtureBmg, GivenValidMemoryHandleWhenGettingBandwidthThenCallSucceeds) {
    static constexpr uint32_t mockPmtBandWidthVariableBackupValue = 100;
    VariableBackup<decltype(NEO::SysCalls::sysCallsCreateFile)> psysCallsCreateFile(&NEO::SysCalls::sysCallsCreateFile, [](LPCWSTR lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode, LPSECURITY_ATTRIBUTES lpSecurityAttributes, DWORD dwCreationDisposition, DWORD dwFlagsAndAttributes, HANDLE hTemplateFile) -> HANDLE {
        return reinterpret_cast<HANDLE>(static_cast<uintptr_t>(0x7));
    });
    VariableBackup<decltype(NEO::SysCalls::sysCallsDeviceIoControl)> psysCallsDeviceIoControl(&NEO::SysCalls::sysCallsDeviceIoControl, [](HANDLE hDevice, DWORD dwIoControlCode, LPVOID lpInBuffer, DWORD nInBufferSize, LPVOID lpOutBuffer, DWORD nOutBufferSize, LPDWORD lpBytesReturned, LPOVERLAPPED lpOverlapped) -> BOOL {
        PmtSysman::PmtTelemetryRead *readRequest = static_cast<PmtSysman::PmtTelemetryRead *>(lpInBuffer);
        switch (readRequest->offset) {
        case 922:
            *lpBytesReturned = 8;
            *static_cast<uint32_t *>(lpOutBuffer) = 1;
            return true;
        case 14:
            *lpBytesReturned = 8;
            *static_cast<uint32_t *>(lpOutBuffer) = 131072;
            return true;
        default:
            *lpBytesReturned = 8;
            if (readRequest->offset % 2 == 0) {
                *static_cast<uint32_t *>(lpOutBuffer) = 0;
            } else {
                *static_cast<uint32_t *>(lpOutBuffer) = mockPmtBandWidthVariableBackupValue;
            }
            return true;
        }
    });
    auto handles = getMemoryHandles(memoryHandleComponentCount);

    for (auto handle : handles) {
        zes_mem_bandwidth_t bandwidth;

        ze_result_t result = zesMemoryGetBandwidth(handle, &bandwidth);

        EXPECT_EQ(result, ZE_RESULT_SUCCESS);
        EXPECT_EQ(bandwidth.maxBandwidth, static_cast<uint64_t>(mockMemoryMaxBandwidth * mbpsToBytesPerSec * 100));
        EXPECT_EQ(bandwidth.readCounter, (6 * mockPmtBandWidthVariableBackupValue * 32) + (6 * mockPmtBandWidthVariableBackupValue * 64));
        EXPECT_EQ(bandwidth.writeCounter, (4 * mockPmtBandWidthVariableBackupValue * 32) + (4 * mockPmtBandWidthVariableBackupValue * 64));
        EXPECT_GT(bandwidth.timestamp, 0u);
    }
}

TEST_F(SysmanDeviceMemoryHelperFixtureBmg, GivenValidMemoryHandleWhenGettingBandwidthCoveringNegativePathsThenCallFails) {
    static uint32_t count = 6;
    VariableBackup<decltype(NEO::SysCalls::sysCallsCreateFile)> psysCallsCreateFile(&NEO::SysCalls::sysCallsCreateFile, [](LPCWSTR lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode, LPSECURITY_ATTRIBUTES lpSecurityAttributes, DWORD dwCreationDisposition, DWORD dwFlagsAndAttributes, HANDLE hTemplateFile) -> HANDLE {
        return reinterpret_cast<HANDLE>(static_cast<uintptr_t>(0x7));
    });
    VariableBackup<decltype(NEO::SysCalls::sysCallsDeviceIoControl)> psysCallsDeviceIoControl(&NEO::SysCalls::sysCallsDeviceIoControl, [](HANDLE hDevice, DWORD dwIoControlCode, LPVOID lpInBuffer, DWORD nInBufferSize, LPVOID lpOutBuffer, DWORD nOutBufferSize, LPDWORD lpBytesReturned, LPOVERLAPPED lpOverlapped) -> BOOL {
        PmtSysman::PmtTelemetryRead *readRequest = static_cast<PmtSysman::PmtTelemetryRead *>(lpInBuffer);
        switch (readRequest->offset) {
        case 922:
            *lpBytesReturned = 8;
            *static_cast<uint32_t *>(lpOutBuffer) = 1;
            return count == 1 ? false : true;
        case 14:
            *lpBytesReturned = 8;
            *static_cast<uint32_t *>(lpOutBuffer) = 131072;
            return count == 2 ? false : true;
        case 94:
            *lpBytesReturned = 8;
            *static_cast<uint32_t *>(lpOutBuffer) = 0;
            return count == 3 ? false : true;
        case 95:
            *lpBytesReturned = 8;
            *static_cast<uint32_t *>(lpOutBuffer) = 10000000;
            return count == 4 ? false : true;
        case 110:
            *lpBytesReturned = 8;
            *static_cast<uint32_t *>(lpOutBuffer) = 0;
            return count == 5 ? false : true;
        case 111:
            *lpBytesReturned = 8;
            *static_cast<uint32_t *>(lpOutBuffer) = 10000000;
            return count == 6 ? false : true;
        default:
            *lpBytesReturned = 8;
            if (readRequest->offset % 2 == 0) {
                *static_cast<uint32_t *>(lpOutBuffer) = 0;
            } else {
                *static_cast<uint32_t *>(lpOutBuffer) = 10000000;
            }
            return true;
        }
    });
    auto handles = getMemoryHandles(memoryHandleComponentCount);

    for (auto handle : handles) {
        zes_mem_bandwidth_t bandwidth;

        while (count) {
            ze_result_t result = zesMemoryGetBandwidth(handle, &bandwidth);
            ASSERT_EQ(ZE_RESULT_ERROR_UNKNOWN, result);
            count--;
        }
    }
}

TEST_F(SysmanDeviceMemoryHelperFixtureBmg, GivenNullPmtHandleWhenGettingBandwidthThenCallFails) {
    pWddmSysmanImp->pPmt.reset(nullptr);
    auto handles = getMemoryHandles(memoryHandleComponentCount);
    for (auto handle : handles) {
        zes_mem_bandwidth_t bandwidth;
        ASSERT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, zesMemoryGetBandwidth(handle, &bandwidth));
    }
}

using SysmanDeviceMemoryHelperFixtureAtMostDg2 = SysmanPlatformParamFixture<SysmanDeviceMemoryHelperFixture>;
SYSMAN_INSTANTIATE_FOR_PRODUCTS(SysmanDeviceMemoryHelperFixtureAtMostDg2, IsAtMostDg2);

TEST_P(SysmanDeviceMemoryHelperFixtureAtMostDg2, GivenValidMemoryHandleWhenGettingBandwidthThenCallSucceeds) {
    auto handles = getMemoryHandles(memoryHandleComponentCount);

    for (auto handle : handles) {
        zes_mem_bandwidth_t bandwidth;

        ze_result_t result = zesMemoryGetBandwidth(handle, &bandwidth);

        if (defaultHwInfo->capabilityTable.isIntegratedDevice) {
            EXPECT_EQ(result, ZE_RESULT_ERROR_UNSUPPORTED_FEATURE);
        } else {
            EXPECT_EQ(result, ZE_RESULT_SUCCESS);
            EXPECT_EQ(bandwidth.maxBandwidth, static_cast<uint64_t>(pKmdSysManager->mockMemoryMaxBandwidth) * mbpsToBytesPerSec);
            EXPECT_EQ(bandwidth.readCounter, pKmdSysManager->mockMemoryCurrentBandwidthRead);
            EXPECT_EQ(bandwidth.writeCounter, pKmdSysManager->mockMemoryCurrentBandwidthWrite);
            EXPECT_GT(bandwidth.timestamp, 0u);

            std::vector<uint32_t> requestId = {KmdSysman::Requests::Memory::MaxBandwidth, KmdSysman::Requests::Memory::CurrentBandwidthRead, KmdSysman::Requests::Memory::CurrentBandwidthWrite};
            for (auto it = requestId.begin(); it != requestId.end(); it++) {
                pKmdSysManager->mockMemoryFailure[*it] = 1;
                EXPECT_EQ(ZE_RESULT_SUCCESS, zesMemoryGetBandwidth(handle, &bandwidth));
                pKmdSysManager->mockMemoryFailure[*it] = 0;
            }
        }
    }
}

TEST_P(SysmanDeviceMemoryHelperFixtureAtMostDg2, GivenValidMemoryHandleWhenGettingBandwidthCoverningNegativePathsThenCallFails) {
    auto handles = getMemoryHandles(memoryHandleComponentCount);

    for (auto handle : handles) {
        zes_mem_bandwidth_t bandwidth;

        pKmdSysManager->mockRequestMultiple = true;
        if (defaultHwInfo->capabilityTable.isIntegratedDevice) {
            EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, zesMemoryGetBandwidth(handle, &bandwidth));
        } else {
            EXPECT_EQ(ZE_RESULT_ERROR_NOT_AVAILABLE, zesMemoryGetBandwidth(handle, &bandwidth));
        }
        pKmdSysManager->mockRequestMultiple = false;
    }
}

TEST_F(SysmanDeviceMemoryHelperFixtureBmg, GivenProductWithoutMemoryVendorIdSupportWhenGettingVendorInfoPropertiesThenVendorIdIsZero) {
    auto handles = getMemoryHandles(memoryHandleComponentCount);
    zes_memory_vendor_info_ext_properties_t vendorInfo = {ZES_STRUCTURE_TYPE_MEMORY_VENDOR_INFO_EXT_PROPERTIES};
    vendorInfo.vendorId = 1;
    zes_mem_properties_t properties = {ZES_STRUCTURE_TYPE_MEM_PROPERTIES};
    properties.pNext = &vendorInfo;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesMemoryGetProperties(handles[0], &properties));
    EXPECT_EQ(0u, vendorInfo.vendorId);
    EXPECT_EQ(0u, vendorInfo.length);
}

constexpr uint32_t criVramBandwidthOffset = 14;
constexpr uint32_t criMsuBitmaskOffset = 27;
constexpr uint32_t criMemoryVendorIdOffset = 33;
constexpr uint32_t criMb0WriteRequestOffset = 85;
constexpr uint32_t criMb0ReadRequestOffset = 86;
constexpr uint32_t criMemssOffsetStride = 10;
constexpr uint32_t criMemoryBridgeOffsetStride = 5;
constexpr uint32_t criMaxMsuCount = 20;
constexpr uint32_t criMemoryBridgeCount = 2;
constexpr uint64_t criTransactionSize = 64;

constexpr uint32_t criMockFirstEnabledMsu = 0;
constexpr uint32_t criMockLastEnabledMsu = criMaxMsuCount - 1;
constexpr uint32_t criMockBitsAboveMsuMask = ~((1u << criMaxMsuCount) - 1);
constexpr uint32_t criMockMsuBitmask = criMockBitsAboveMsuMask | (1u << criMockFirstEnabledMsu) | (1u << criMockLastEnabledMsu);
constexpr uint32_t criMockMaxBandwidthInGigaBytes = 512;
constexpr uint32_t criVramBandwidthGigaBytesShift = 16;
constexpr uint32_t criMockVramBandwidthLowerBits = 0x1234u;
constexpr uint32_t criMockVramBandwidth = (criMockMaxBandwidthInGigaBytes << criVramBandwidthGigaBytesShift) | criMockVramBandwidthLowerBits;
constexpr uint64_t criMockReadRequestBase = 1000;
constexpr uint64_t criMockWriteRequestBase = 3000;
constexpr uint32_t criMockMicronVendorId = 0xFFu;
constexpr uint32_t criMockUnknownVendorId = 0x42u;

static std::string getCriRequestKey(uint32_t msuIndex, uint32_t memoryBridgeIndex, const std::string &requestType) {
    return "MEMSS" + std::to_string(msuIndex) + "_PERF_CTR_MB" + std::to_string(memoryBridgeIndex) + "_CFI_NUM_" + requestType + "_REQ";
}

static uint32_t getCriRequestOffset(uint32_t mb0Offset, uint32_t msuIndex, uint32_t memoryBridgeIndex) {
    return mb0Offset + msuIndex * criMemssOffsetStride + memoryBridgeIndex * criMemoryBridgeOffsetStride;
}

static uint64_t getCriMockRequests(uint64_t requestBase, uint32_t msuIndex, uint32_t memoryBridgeIndex) {
    return requestBase * (msuIndex + 1) + memoryBridgeIndex;
}

class SysmanProductHelperCriMemoryTest : public SysmanDeviceMemoryHelperFixture, public MockCriPmtTelemetry {
  protected:
    void SetUp() override {
        SysmanDeviceMemoryHelperFixture::SetUp();

        std::map<std::string, std::pair<uint32_t, uint32_t>> keyOffsetMap = {
            {"VRAM_BANDWIDTH", {criVramBandwidthOffset, criPunitTelemetryIndex}},
            {"MSU_BITMASK", {criMsuBitmaskOffset, criGfspTelemetryIndex}},
            {"MEM_VENDOR_ID", {criMemoryVendorIdOffset, criGfspTelemetryIndex}}};

        for (uint32_t msuIndex = 0; msuIndex < criMaxMsuCount; msuIndex++) {
            for (uint32_t memoryBridgeIndex = 0; memoryBridgeIndex < criMemoryBridgeCount; memoryBridgeIndex++) {
                keyOffsetMap[getCriRequestKey(msuIndex, memoryBridgeIndex, "READ")] = {getCriRequestOffset(criMb0ReadRequestOffset, msuIndex, memoryBridgeIndex), criOobmsmTelemetryIndex};
                keyOffsetMap[getCriRequestKey(msuIndex, memoryBridgeIndex, "WRITE")] = {getCriRequestOffset(criMb0WriteRequestOffset, msuIndex, memoryBridgeIndex), criOobmsmTelemetryIndex};
                setOobmsmValue(getCriRequestOffset(criMb0ReadRequestOffset, msuIndex, memoryBridgeIndex), getCriMockRequests(criMockReadRequestBase, msuIndex, memoryBridgeIndex));
                setOobmsmValue(getCriRequestOffset(criMb0WriteRequestOffset, msuIndex, memoryBridgeIndex), getCriMockRequests(criMockWriteRequestBase, msuIndex, memoryBridgeIndex));
            }
        }
        pPmt->keyOffsetMap = keyOffsetMap;

        setPunitValue(criVramBandwidthOffset, criMockVramBandwidth);
        setGfspValue(criMsuBitmaskOffset, criMockMsuBitmask);
        setGfspValue(criMemoryVendorIdOffset, criMockMicronVendorId);
    }

    ze_result_t getBandwidth(zes_mem_bandwidth_t *pBandwidth) {
        auto handles = getMemoryHandles(memoryHandleComponentCount);
        return zesMemoryGetBandwidth(handles[0], pBandwidth);
    }

    void getVendorInfo(zes_memory_vendor_info_ext_properties_t *pVendorInfo) {
        auto handles = getMemoryHandles(memoryHandleComponentCount);
        zes_mem_properties_t properties = {ZES_STRUCTURE_TYPE_MEM_PROPERTIES};
        properties.pNext = pVendorInfo;
        EXPECT_EQ(ZE_RESULT_SUCCESS, zesMemoryGetProperties(handles[0], &properties));
    }
};

using SysmanProductHelperCriMemoryTestCri = SysmanPlatformFixture<SysmanProductHelperCriMemoryTest, IGFX_CRI>;

TEST_F(SysmanProductHelperCriMemoryTestCri, GivenMsuBitmaskWithSubsetOfMsusEnabledWhenGettingBandwidthThenCountersOfEnabledMsusAreSummedAndMaxBandwidthIsReturned) {
    uint64_t expectedReadRequests = 0;
    uint64_t expectedWriteRequests = 0;
    for (auto msuIndex : {criMockFirstEnabledMsu, criMockLastEnabledMsu}) {
        for (uint32_t memoryBridgeIndex = 0; memoryBridgeIndex < criMemoryBridgeCount; memoryBridgeIndex++) {
            expectedReadRequests += getCriMockRequests(criMockReadRequestBase, msuIndex, memoryBridgeIndex);
            expectedWriteRequests += getCriMockRequests(criMockWriteRequestBase, msuIndex, memoryBridgeIndex);
        }
    }

    zes_mem_bandwidth_t bandwidth = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, getBandwidth(&bandwidth));
    EXPECT_EQ(expectedReadRequests * criTransactionSize, bandwidth.readCounter);
    EXPECT_EQ(expectedWriteRequests * criTransactionSize, bandwidth.writeCounter);
    EXPECT_EQ(static_cast<uint64_t>(criMockMaxBandwidthInGigaBytes) * gigaBytesToBytes, bandwidth.maxBandwidth);
    EXPECT_GT(bandwidth.timestamp, 0u);
}

TEST_F(SysmanProductHelperCriMemoryTestCri, GivenMsuBitmaskWithNoMsuEnabledWhenGettingBandwidthThenNotAvailableIsReturned) {
    setGfspValue(criMsuBitmaskOffset, criMockBitsAboveMsuMask);
    zes_mem_bandwidth_t bandwidth = {};
    EXPECT_EQ(ZE_RESULT_ERROR_NOT_AVAILABLE, getBandwidth(&bandwidth));
}

TEST_F(SysmanProductHelperCriMemoryTestCri, GivenMsuBitmaskReadFailsWhenGettingBandwidthThenErrorIsReturned) {
    removeGfspValue(criMsuBitmaskOffset);
    zes_mem_bandwidth_t bandwidth = {};
    EXPECT_EQ(ZE_RESULT_ERROR_UNKNOWN, getBandwidth(&bandwidth));
}

TEST_F(SysmanProductHelperCriMemoryTestCri, GivenReadOrWriteRequestCounterReadFailsWhenGettingBandwidthThenNotAvailableIsReturned) {
    for (uint32_t memoryBridgeIndex = 0; memoryBridgeIndex < criMemoryBridgeCount; memoryBridgeIndex++) {
        for (auto failingOffset : {getCriRequestOffset(criMb0ReadRequestOffset, criMockLastEnabledMsu, memoryBridgeIndex), getCriRequestOffset(criMb0WriteRequestOffset, criMockLastEnabledMsu, memoryBridgeIndex)}) {
            const MockPmtTelemetryKey failingKey(criOobmsmTelemetryIndex, failingOffset);
            auto counterNode = mockPmtTelemetry.extract(failingKey);
            ASSERT_FALSE(counterNode.empty());
            const uint64_t counterValue = counterNode.mapped();

            zes_mem_bandwidth_t bandwidth = {};
            EXPECT_EQ(ZE_RESULT_ERROR_NOT_AVAILABLE, getBandwidth(&bandwidth));

            mockPmtTelemetry[failingKey] = counterValue;
        }
    }
}

TEST_F(SysmanProductHelperCriMemoryTestCri, GivenVramBandwidthReadFailsWhenGettingBandwidthThenNotAvailableIsReturned) {
    removePunitValue(criVramBandwidthOffset);
    zes_mem_bandwidth_t bandwidth = {};
    EXPECT_EQ(ZE_RESULT_ERROR_NOT_AVAILABLE, getBandwidth(&bandwidth));
}

TEST_F(SysmanProductHelperCriMemoryTestCri, GivenPmtIsNotAvailableWhenGettingBandwidthThenUnsupportedFeatureIsReturned) {
    pWddmSysmanImp->pPmt.reset(nullptr);
    zes_mem_bandwidth_t bandwidth = {};
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, getBandwidth(&bandwidth));
}

TEST_F(SysmanProductHelperCriMemoryTestCri, GivenKnownMemoryVendorIdWhenGettingVendorInfoPropertiesThenVendorIdAndNameAreReturned) {
    zes_memory_vendor_info_ext_properties_t vendorInfo = {ZES_STRUCTURE_TYPE_MEMORY_VENDOR_INFO_EXT_PROPERTIES};
    getVendorInfo(&vendorInfo);
    EXPECT_EQ(criMockMicronVendorId, vendorInfo.vendorId);
    EXPECT_STREQ("Micron", vendorInfo.vendorName);
    EXPECT_EQ(std::strlen("Micron"), vendorInfo.length);
}

TEST_F(SysmanProductHelperCriMemoryTestCri, GivenUnknownMemoryVendorIdWhenGettingVendorInfoPropertiesThenVendorIdIsReturnedWithEmptyName) {
    setGfspValue(criMemoryVendorIdOffset, criMockUnknownVendorId);
    zes_memory_vendor_info_ext_properties_t vendorInfo = {ZES_STRUCTURE_TYPE_MEMORY_VENDOR_INFO_EXT_PROPERTIES};
    getVendorInfo(&vendorInfo);
    EXPECT_EQ(criMockUnknownVendorId, vendorInfo.vendorId);
    EXPECT_STREQ("", vendorInfo.vendorName);
    EXPECT_EQ(0u, vendorInfo.length);
}

TEST_F(SysmanProductHelperCriMemoryTestCri, GivenMemoryVendorIdReadFailsWhenGettingVendorInfoPropertiesThenVendorIdIsZero) {
    removeGfspValue(criMemoryVendorIdOffset);
    zes_memory_vendor_info_ext_properties_t vendorInfo = {ZES_STRUCTURE_TYPE_MEMORY_VENDOR_INFO_EXT_PROPERTIES};
    vendorInfo.vendorId = criMockMicronVendorId;
    getVendorInfo(&vendorInfo);
    EXPECT_EQ(0u, vendorInfo.vendorId);
    EXPECT_STREQ("", vendorInfo.vendorName);
    EXPECT_EQ(0u, vendorInfo.length);
}

TEST_F(SysmanProductHelperCriMemoryTestCri, GivenPmtIsNotAvailableWhenGettingVendorInfoPropertiesThenVendorIdIsZero) {
    pWddmSysmanImp->pPmt.reset(nullptr);
    zes_memory_vendor_info_ext_properties_t vendorInfo = {ZES_STRUCTURE_TYPE_MEMORY_VENDOR_INFO_EXT_PROPERTIES};
    vendorInfo.vendorId = criMockMicronVendorId;
    getVendorInfo(&vendorInfo);
    EXPECT_EQ(0u, vendorInfo.vendorId);
    EXPECT_EQ(0u, vendorInfo.length);
}

} // namespace ult
} // namespace Sysman
} // namespace L0
