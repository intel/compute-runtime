/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/os_interface/windows/mock_sys_calls.h"
#include "shared/test/common/test_macros/hw_test.h"

#include "level_zero/sysman/test/unit_tests/common/sysman_platform_fixture.h"
#include "level_zero/sysman/test/unit_tests/common/sysman_platform_param_fixture.h"
#include "level_zero/sysman/test/unit_tests/sources/pci/windows/mock_pci.h"
#include "level_zero/sysman/test/unit_tests/sources/windows/mock_sysman_fixture.h"

#include <map>
#include <string>
#include <utility>
#include <vector>

namespace L0 {
namespace Sysman {
namespace ult {

constexpr uint32_t criOobmsmTelemetryIndex = 1;
constexpr uint32_t criPcieReceiveBytesOffset = 65;
constexpr uint32_t criPcieTransmitBytesOffset = 66;
constexpr uint32_t criPcieReceivePacketsOffset = 67;
constexpr uint32_t criPcieTransmitPacketsOffset = 68;
constexpr uint32_t criTelemetryTimestampOffset = 83;
constexpr uint32_t criPcieDsParityErrorsOffset = 138;
constexpr uint32_t criPcieUsParityErrorsOffset = 139;
constexpr uint32_t criLtssmStateOffset = 140;

constexpr uint64_t criMockTimestamp = 123456u;
constexpr uint32_t criMockDsParityErrors = 0x00050003u;
constexpr uint32_t criMockUsParityErrors = 0x00090007u;
constexpr uint32_t criMockLtssmState = 0xC11u;

const std::map<std::string, std::pair<uint32_t, uint32_t>> criPciKeyOffsetMap = {
    {"PCIE_RECEIVE_BYTES", {criPcieReceiveBytesOffset, criOobmsmTelemetryIndex}},
    {"PCIE_TRANSMIT_BYTES", {criPcieTransmitBytesOffset, criOobmsmTelemetryIndex}},
    {"PCIE_RECEIVE_PACKETS", {criPcieReceivePacketsOffset, criOobmsmTelemetryIndex}},
    {"PCIE_TRANSMIT_PACKETS", {criPcieTransmitPacketsOffset, criOobmsmTelemetryIndex}},
    {"LPDDR_TELEM_CAPTURE_TIMESTAMP", {criTelemetryTimestampOffset, criOobmsmTelemetryIndex}},
    {"PCIE_DNS_PARITY_ERRORS", {criPcieDsParityErrorsOffset, criOobmsmTelemetryIndex}},
    {"PCIE_UPS_PARITY_ERRORS", {criPcieUsParityErrorsOffset, criOobmsmTelemetryIndex}},
    {"SMLH_LTSSM_STATE", {criLtssmStateOffset, criOobmsmTelemetryIndex}}};

const std::vector<uint32_t> criPciStatsOffsets = {criPcieReceiveBytesOffset, criPcieTransmitBytesOffset, criPcieReceivePacketsOffset, criPcieTransmitPacketsOffset, criTelemetryTimestampOffset};
const std::vector<uint32_t> criPciConfigStateOffsets = {criPcieDsParityErrorsOffset, criPcieUsParityErrorsOffset, criLtssmStateOffset};

static std::map<uint32_t, uint64_t> criMockOobmsmTelemetry;

static HANDLE mockCriPmtCreateFile(LPCWSTR lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode, LPSECURITY_ATTRIBUTES lpSecurityAttributes, DWORD dwCreationDisposition, DWORD dwFlagsAndAttributes, HANDLE hTemplateFile) {
    return reinterpret_cast<HANDLE>(static_cast<uintptr_t>(0x7));
}

static BOOL mockCriPmtDeviceIoControl(HANDLE hDevice, DWORD dwIoControlCode, LPVOID lpInBuffer, DWORD nInBufferSize, LPVOID lpOutBuffer, DWORD nOutBufferSize, LPDWORD lpBytesReturned, LPOVERLAPPED lpOverlapped) {
    auto readRequest = static_cast<PmtSysman::PmtTelemetryRead *>(lpInBuffer);
    if (readRequest->index != criOobmsmTelemetryIndex) {
        return FALSE;
    }
    auto telemetryEntry = criMockOobmsmTelemetry.find(readRequest->offset);
    if (telemetryEntry == criMockOobmsmTelemetry.end()) {
        return FALSE;
    }
    if (dwIoControlCode == PmtSysman::ioctlPmtGetTelemetryQword) {
        *static_cast<uint64_t *>(lpOutBuffer) = telemetryEntry->second;
        *lpBytesReturned = sizeof(uint64_t);
    } else {
        *static_cast<uint32_t *>(lpOutBuffer) = static_cast<uint32_t>(telemetryEntry->second);
        *lpBytesReturned = sizeof(uint32_t);
    }
    return TRUE;
}

class SysmanProductHelperPciTest : public SysmanDeviceFixture {
  protected:
    VariableBackup<decltype(NEO::SysCalls::sysCallsCreateFile)> createFileBackup{&NEO::SysCalls::sysCallsCreateFile, mockCriPmtCreateFile};
    VariableBackup<decltype(NEO::SysCalls::sysCallsDeviceIoControl)> deviceIoControlBackup{&NEO::SysCalls::sysCallsDeviceIoControl, mockCriPmtDeviceIoControl};

    std::unique_ptr<PciKmdSysManager> pKmdSysManager;
    KmdSysManager *pOriginalKmdSysManager = nullptr;
    PublicPlatformMonitoringTech *pPmt = nullptr;

    void SetUp() override {
        SysmanDeviceFixture::SetUp();

        pKmdSysManager = std::make_unique<PciKmdSysManager>();
        pOriginalKmdSysManager = pWddmSysmanImp->pKmdSysManager;
        pWddmSysmanImp->pKmdSysManager = pKmdSysManager.get();

        pPmt = new PublicPlatformMonitoringTech(pWddmSysmanImp->getSysmanProductHelper(), 0, 0, 0);
        pPmt->keyOffsetMap = criPciKeyOffsetMap;
        pPmt->deviceInterface = L0::Sysman::ult::deviceInterface;
        pWddmSysmanImp->pPmt.reset(pPmt);

        delete pSysmanDeviceImp->pPci;
        pSysmanDeviceImp->getRootDeviceEnvironment().getMutableHardwareInfo()->capabilityTable.isIntegratedDevice = false;
        pSysmanDeviceImp->pPci = new PciImp(pOsSysman);
        pSysmanDeviceImp->pPci->init();

        criMockOobmsmTelemetry = {
            {criPcieReceiveBytesOffset, mockRxCounter},
            {criPcieTransmitBytesOffset, mockTxCounter},
            {criPcieReceivePacketsOffset, mockRxPacketCounter},
            {criPcieTransmitPacketsOffset, mockTxPacketCounter},
            {criTelemetryTimestampOffset, criMockTimestamp},
            {criPcieDsParityErrorsOffset, criMockDsParityErrors},
            {criPcieUsParityErrorsOffset, criMockUsParityErrors},
            {criLtssmStateOffset, criMockLtssmState}};
    }

    void TearDown() override {
        criMockOobmsmTelemetry.clear();
        pWddmSysmanImp->pKmdSysManager = pOriginalKmdSysManager;
        SysmanDeviceFixture::TearDown();
    }

    ze_result_t getPciConfigState(zes_intel_pci_config_exp_state_t &configState) {
        configState.stype = ZES_INTEL_STRUCTURE_TYPE_PCI_CONFIG_EXP_STATE;
        zes_pci_state_t state = {ZES_STRUCTURE_TYPE_PCI_STATE};
        state.pNext = &configState;
        return zesDevicePciGetState(pSysmanDevice->toHandle(), &state);
    }
};

using SysmanProductHelperPciTestCri = SysmanPlatformFixture<SysmanProductHelperPciTest, IGFX_CRI>;

TEST_F(SysmanProductHelperPciTestCri, GivenValidSysmanHandleWhenCallingGetPropertiesThenBandwidthAndPacketCountersAreSupported) {
    zes_pci_properties_t properties = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDevicePciGetProperties(pSysmanDevice->toHandle(), &properties));
    EXPECT_TRUE(properties.haveBandwidthCounters);
    EXPECT_TRUE(properties.havePacketCounters);
    EXPECT_FALSE(properties.haveReplayCounters);
}

TEST_F(SysmanProductHelperPciTestCri, GivenValidTelemetryWhenGettingPciStatsThenCountersAndTelemetryTimestampAreReturned) {
    zes_pci_stats_t stats = {};
    ASSERT_EQ(ZE_RESULT_SUCCESS, zesDevicePciGetStats(pSysmanDevice->toHandle(), &stats));
    EXPECT_EQ(mockRxCounter, stats.rxCounter);
    EXPECT_EQ(mockTxCounter, stats.txCounter);
    EXPECT_EQ(mockRxPacketCounter + mockTxPacketCounter, stats.packetCounter);
    EXPECT_EQ(0u, stats.replayCounter);
    constexpr uint64_t lpddrTelemCaptureTimestampTickToMicroSecs = 100;
    EXPECT_EQ(criMockTimestamp * lpddrTelemCaptureTimestampTickToMicroSecs, stats.timestamp);
    EXPECT_EQ(-1, stats.speed.gen);
    EXPECT_EQ(-1, stats.speed.width);
    EXPECT_EQ(-1, stats.speed.maxBandwidth);
}

TEST_F(SysmanProductHelperPciTestCri, GivenNullPmtHandleWhenGettingPciStatsThenUnsupportedFeatureIsReturned) {
    pWddmSysmanImp->pPmt.reset(nullptr);
    zes_pci_stats_t stats = {};
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, zesDevicePciGetStats(pSysmanDevice->toHandle(), &stats));
}

TEST_F(SysmanProductHelperPciTestCri, GivenAnyPciStatsTelemetryReadFailsWhenGettingPciStatsThenErrorIsReturned) {
    for (auto offset : criPciStatsOffsets) {
        auto savedValue = criMockOobmsmTelemetry[offset];
        criMockOobmsmTelemetry.erase(offset);
        zes_pci_stats_t stats = {};
        EXPECT_EQ(ZE_RESULT_ERROR_UNKNOWN, zesDevicePciGetStats(pSysmanDevice->toHandle(), &stats));
        criMockOobmsmTelemetry[offset] = savedValue;
    }
}

TEST_F(SysmanProductHelperPciTestCri, GivenValidTelemetryWhenGettingPciStateWithPciConfigExtensionThenParityErrorsAndLinkStateAreReturned) {
    zes_intel_pci_config_exp_state_t configState = {};
    ASSERT_EQ(ZE_RESULT_SUCCESS, getPciConfigState(configState));
    EXPECT_EQ(0x3u, configState.dsCommandParityErrors);
    EXPECT_EQ(0x5u, configState.dsDataParityErrors);
    EXPECT_EQ(0x7u, configState.usCommandParityErrors);
    EXPECT_EQ(0x9u, configState.usDataParityErrors);
    EXPECT_EQ(0x11u, configState.linkPresentState);
}

TEST_F(SysmanProductHelperPciTestCri, GivenNullPmtHandleWhenGettingPciStateWithPciConfigExtensionThenUnsupportedFeatureIsReturned) {
    pWddmSysmanImp->pPmt.reset(nullptr);
    zes_intel_pci_config_exp_state_t configState = {};
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, getPciConfigState(configState));
}

TEST_F(SysmanProductHelperPciTestCri, GivenAnyPciConfigTelemetryReadFailsWhenGettingPciStateWithPciConfigExtensionThenErrorIsReturned) {
    for (auto offset : criPciConfigStateOffsets) {
        auto savedValue = criMockOobmsmTelemetry[offset];
        criMockOobmsmTelemetry.erase(offset);
        zes_intel_pci_config_exp_state_t configState = {};
        EXPECT_EQ(ZE_RESULT_ERROR_UNKNOWN, getPciConfigState(configState));
        criMockOobmsmTelemetry[offset] = savedValue;
    }
}

using SysmanProductHelperPciTestNotCRI = SysmanPlatformParamFixture<SysmanProductHelperPciTest>;
SYSMAN_INSTANTIATE_FOR_PRODUCTS(SysmanProductHelperPciTestNotCRI, IsNotCRI);

TEST_P(SysmanProductHelperPciTestNotCRI, GivenProductWithoutPciConfigStateSupportWhenGettingPciStateWithPciConfigExtensionThenUnsupportedFeatureIsReturned) {
    zes_intel_pci_config_exp_state_t configState = {};
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, getPciConfigState(configState));
}

} // namespace ult
} // namespace Sysman
} // namespace L0
