/*
 * Copyright (C) 2023-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/os_interface/windows/mock_sys_calls.h"
#include "shared/test/common/test_macros/hw_test.h"

#include "level_zero/sysman/source/sysman_const.h"
#include "level_zero/sysman/test/unit_tests/common/sysman_platform_fixture.h"
#include "level_zero/sysman/test/unit_tests/common/sysman_platform_param_fixture.h"
#include "level_zero/sysman/test/unit_tests/sources/pci/windows/mock_pci.h"
#include "level_zero/sysman/test/unit_tests/sources/windows/mock_sysman_fixture.h"

#include "mock_pci.h"

#include <cstdint>

namespace L0 {
namespace Sysman {
namespace ult {

const std::map<std::string, std::pair<uint32_t, uint32_t>> dummyKeyOffsetMap = {
    {{"rx_byte_count_lsb", {70, 1}},
     {"rx_byte_count_msb", {69, 1}},
     {"tx_byte_count_lsb", {72, 1}},
     {"tx_byte_count_msb", {71, 1}},
     {"rx_pkt_count_lsb", {74, 1}},
     {"rx_pkt_count_msb", {73, 1}},
     {"tx_pkt_count_lsb", {76, 1}},
     {"tx_pkt_count_msb", {75, 1}}}};

class SysmanDevicePciFixture : public SysmanDeviceFixture {
  protected:
    std::unique_ptr<PciKmdSysManager> pKmdSysManager = nullptr;
    KmdSysManager *pOriginalKmdSysManager = nullptr;
    PublicPlatformMonitoringTech *pPmt = nullptr;
    void SetUp() override {

        SysmanDeviceFixture::SetUp();

        pKmdSysManager.reset(new PciKmdSysManager);

        pOriginalKmdSysManager = pWddmSysmanImp->pKmdSysManager;
        pWddmSysmanImp->pKmdSysManager = pKmdSysManager.get();

        pPmt = new PublicPlatformMonitoringTech(pWddmSysmanImp->getSysmanProductHelper(), 0, 0, 0);
        pPmt->keyOffsetMap = dummyKeyOffsetMap;
        pPmt->deviceInterface = L0::Sysman::ult::deviceInterface;
        pWddmSysmanImp->pPmt.reset(pPmt);

        delete pSysmanDeviceImp->pPci;
        pSysmanDeviceImp->getRootDeviceEnvironment().getMutableHardwareInfo()->capabilityTable.isIntegratedDevice = false;
        pSysmanDeviceImp->pPci = new PciImp(pOsSysman);

        if (pSysmanDeviceImp->pPci) {
            pSysmanDeviceImp->pPci->init();
        }
    }

    void TearDown() override {
        pWddmSysmanImp->pKmdSysManager = pOriginalKmdSysManager;
        SysmanDeviceFixture::TearDown();
    }

    void setLocalMemorySupportedAndReinit(bool supported) {

        delete pSysmanDeviceImp->pPci;

        pSysmanDeviceImp->getRootDeviceEnvironment().getMutableHardwareInfo()->capabilityTable.isIntegratedDevice = !supported;

        pSysmanDeviceImp->pPci = new PciImp(pOsSysman);

        if (pSysmanDeviceImp->pPci) {
            pSysmanDeviceImp->pPci->init();
        }
    }
};

TEST_F(SysmanDevicePciFixture, GivenValidSysmanHandleWhenCallingzetSysmanPciGetPropertiesWithLocalMemoryThenVerifyzetSysmanPciGetPropertiesCallSucceeds) {

    setLocalMemorySupportedAndReinit(true);

    zes_pci_properties_t properties = {};

    ze_result_t result = zesDevicePciGetProperties(pSysmanDevice->toHandle(), &properties);

    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(properties.address.domain, pKmdSysManager->mockDomain[KmdSysman::PciDomainsType::PciRootPort]);
    EXPECT_EQ(properties.address.bus, pKmdSysManager->mockBus[KmdSysman::PciDomainsType::PciRootPort]);
    EXPECT_EQ(properties.address.device, pKmdSysManager->mockDevice[KmdSysman::PciDomainsType::PciRootPort]);
    EXPECT_EQ(properties.address.function, pKmdSysManager->mockFunction[KmdSysman::PciDomainsType::PciRootPort]);
    EXPECT_EQ(static_cast<uint32_t>(properties.maxSpeed.gen), pKmdSysManager->mockMaxLinkSpeed[KmdSysman::PciDomainsType::PciRootPort]);
    EXPECT_EQ(static_cast<uint32_t>(properties.maxSpeed.width), pKmdSysManager->mockMaxLinkWidth[KmdSysman::PciDomainsType::PciRootPort]);
}

TEST_F(SysmanDevicePciFixture, GivenValidSysmanHandleWhenCallinggetPciBdfAndkmdSysmanCallFailsThenUnknownValuesArereturned) {
    setLocalMemorySupportedAndReinit(true);
    pKmdSysManager->pciBusReturnCode = KmdSysman::KmdSysmanFail;
    pKmdSysManager->pciDomainReturnCode = KmdSysman::KmdSysmanFail;
    pKmdSysManager->pciDeviceReturnCode = KmdSysman::KmdSysmanFail;
    pKmdSysManager->pciFunctionReturnCode = KmdSysman::KmdSysmanFail;
    zes_pci_properties_t properties = {};
    WddmPciImp *pPciImp = new WddmPciImp(pOsSysman);
    EXPECT_EQ(ZE_RESULT_SUCCESS, pPciImp->getPciBdf(properties));
    EXPECT_EQ(0u, properties.address.domain);
    EXPECT_EQ(0u, properties.address.bus);
    EXPECT_EQ(0u, properties.address.device);
    EXPECT_EQ(0u, properties.address.function);
    delete pPciImp;
}

TEST_F(SysmanDevicePciFixture, GivenValidSysmanHandleWhenCallingzetSysmanPciGetProLocalMemoryThenVerifyzetSysmanPciGetPropertiesCallSucceeds) {
    setLocalMemorySupportedAndReinit(true);

    zes_pci_properties_t properties = {};

    ze_result_t result = zesDevicePciGetProperties(pSysmanDevice->toHandle(), &properties);

    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(properties.address.domain, pKmdSysManager->mockDomain[KmdSysman::PciDomainsType::PciRootPort]);
    EXPECT_EQ(properties.address.bus, pKmdSysManager->mockBus[KmdSysman::PciDomainsType::PciRootPort]);
    EXPECT_EQ(properties.address.device, pKmdSysManager->mockDevice[KmdSysman::PciDomainsType::PciRootPort]);
    EXPECT_EQ(properties.address.function, pKmdSysManager->mockFunction[KmdSysman::PciDomainsType::PciRootPort]);
    EXPECT_EQ(static_cast<uint32_t>(properties.maxSpeed.gen), pKmdSysManager->mockMaxLinkSpeed[KmdSysman::PciDomainsType::PciRootPort]);
    EXPECT_EQ(static_cast<uint32_t>(properties.maxSpeed.width), pKmdSysManager->mockMaxLinkWidth[KmdSysman::PciDomainsType::PciRootPort]);
}

TEST_F(SysmanDevicePciFixture, GivenValidSysmanHandleWhenCallingGetPciBdfAndRequestMultpileFailsThenFailureIsReturned) {
    setLocalMemorySupportedAndReinit(true);
    pKmdSysManager->mockRequestMultiple = true;
    pKmdSysManager->mockRequestMultipleResult = ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    zes_pci_properties_t properties = {};
    WddmPciImp *pPciImp = new WddmPciImp(pOsSysman);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pPciImp->getPciBdf(properties));
    delete pPciImp;
}

TEST_F(SysmanDevicePciFixture, GivenValidSysmanHandleWhenGettingMaxLinkSpeedAndMaxLinkWidthAndRequestSingleFailsThenUnknownValuesAreReturned) {
    setLocalMemorySupportedAndReinit(true);
    pKmdSysManager->mockRequestSingle = true;
    pKmdSysManager->mockRequestSingleResult = ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    double maxLinkSpeed;
    int32_t maxLinkWidth;
    WddmPciImp *pPciImp = new WddmPciImp(pOsSysman);
    pPciImp->getMaxLinkCaps(maxLinkSpeed, maxLinkWidth);
    EXPECT_DOUBLE_EQ(0.0, maxLinkSpeed);
    EXPECT_EQ(-1, maxLinkWidth);
    delete pPciImp;
}

TEST_F(SysmanDevicePciFixture, GivenValidSysmanHandleWhenCallingzetSysmanPciGetBarsThenVerifyzetSysmanPciGetBarsCallSucceeds) {
    uint32_t count = 0;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDevicePciGetBars(pSysmanDevice->toHandle(), &count, nullptr));
}

TEST_F(SysmanDevicePciFixture, GivenValidSysmanHandleWhenCallingzetSysmanPciGetBarsThenVerifyzetSysmanPciGetBarsCallSucceedsWith1_2Extension) {
    uint32_t count = 0;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDevicePciGetBars(pSysmanDevice->toHandle(), &count, nullptr));
    EXPECT_NE(count, 0u);

    std::vector<zes_pci_bar_properties_t> pBarProps(count);
    std::vector<zes_pci_bar_properties_1_2_t> props1dot2(count);
    for (uint32_t i = 0; i < count; i++) {
        props1dot2[i].stype = ZES_STRUCTURE_TYPE_PCI_BAR_PROPERTIES_1_2;
        props1dot2[i].pNext = nullptr;
        pBarProps[i].stype = ZES_STRUCTURE_TYPE_PCI_BAR_PROPERTIES;
        pBarProps[i].pNext = static_cast<void *>(&props1dot2[i]);
    }

    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDevicePciGetBars(pSysmanDevice->toHandle(), &count, pBarProps.data()));

    for (uint32_t i = 0; i < count; i++) {
        EXPECT_EQ(pBarProps[i].stype, zes_structure_type_t::ZES_STRUCTURE_TYPE_PCI_BAR_PROPERTIES);
        EXPECT_EQ(props1dot2[i].stype, zes_structure_type_t::ZES_STRUCTURE_TYPE_PCI_BAR_PROPERTIES_1_2);
        EXPECT_EQ(props1dot2[i].resizableBarSupported, true);
        EXPECT_EQ(props1dot2[i].resizableBarEnabled, true);
    }
}

TEST_F(SysmanDevicePciFixture, GivenValidSysmanHandleWhenCallingPciGetBarsThenVerifyAPICallSucceedsWith1_2ExtensionWithNullPtr) {
    uint32_t count = 0;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDevicePciGetBars(pSysmanDevice->toHandle(), &count, nullptr));
    EXPECT_NE(count, 0u);

    zes_pci_bar_properties_t *pBarProps = new zes_pci_bar_properties_t[count];

    for (uint32_t i = 0; i < count; i++) {
        pBarProps[i].pNext = nullptr;
        pBarProps[i].stype = zes_structure_type_t::ZES_STRUCTURE_TYPE_PCI_BAR_PROPERTIES;
    }

    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDevicePciGetBars(pSysmanDevice->toHandle(), &count, pBarProps));

    delete[] pBarProps;
    pBarProps = nullptr;
}

TEST_F(SysmanDevicePciFixture, GivenValidSysmanHandleWhenCallingzetSysmanPciGetBarsThenVerifyzetSysmanPciGetBarsCallSucceedsWith1_2ExtensionWrongType) {
    uint32_t count = 0;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDevicePciGetBars(pSysmanDevice->toHandle(), &count, nullptr));
    EXPECT_NE(count, 0u);

    std::vector<zes_pci_bar_properties_t> pBarProps(count);
    std::vector<zes_pci_bar_properties_1_2_t> props1dot2(count);
    for (uint32_t i = 0; i < count; i++) {
        props1dot2[i].stype = ZES_STRUCTURE_TYPE_PCI_STATE;
        props1dot2[i].pNext = nullptr;
        pBarProps[i].stype = ZES_STRUCTURE_TYPE_PCI_BAR_PROPERTIES;
        pBarProps[i].pNext = static_cast<void *>(&props1dot2[i]);
    }

    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDevicePciGetBars(pSysmanDevice->toHandle(), &count, pBarProps.data()));

    for (uint32_t i = 0; i < count; i++) {
        EXPECT_EQ(pBarProps[i].stype, zes_structure_type_t::ZES_STRUCTURE_TYPE_PCI_BAR_PROPERTIES);
        EXPECT_LE(pBarProps[i].type, ZES_PCI_BAR_TYPE_MEM);
        EXPECT_EQ(props1dot2[i].stype, zes_structure_type_t::ZES_STRUCTURE_TYPE_PCI_STATE);
    }
}

using SysmanDevicePciFixtureAtMostDg2 = SysmanPlatformParamFixture<SysmanDevicePciFixture>;
SYSMAN_INSTANTIATE_FOR_PRODUCTS(SysmanDevicePciFixtureAtMostDg2, IsAtMostDg2);

TEST_P(SysmanDevicePciFixtureAtMostDg2, GivenValidSysmanHandleWhenCallingzesPciGetStatsThenCallReturnsUnsupported) {
    zes_pci_stats_t stats;
    ze_result_t result = zesDevicePciGetStats(pSysmanDevice->toHandle(), &stats);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, result);
}

TEST_F(SysmanDevicePciFixture, GivenValidSysmanHandleWhenCallingzetSysmanPciGetStatsWithLocalMemoryThenVerifyzetSysmanPciGetBarsCallSucceeds) {
    setLocalMemorySupportedAndReinit(true);

    zes_pci_state_t state = {};
    ze_result_t result = zesDevicePciGetState(pSysmanDevice->toHandle(), &state);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(static_cast<uint32_t>(state.speed.gen), pKmdSysManager->mockCurrentLinkSpeed[KmdSysman::PciDomainsType::PciRootPort]);
    EXPECT_EQ(static_cast<uint32_t>(state.speed.width), pKmdSysManager->mockCurrentLinkWidth[KmdSysman::PciDomainsType::PciRootPort]);
}

TEST_F(SysmanDevicePciFixture, GivenValidSysmanHandleWhenCallingzetSysmanPciGetStatsWithNoLocalMemoryThenVerifyzetSysmanPciGetBarsCallSucceeds) {
    setLocalMemorySupportedAndReinit(false);

    zes_pci_state_t state = {};
    ze_result_t result = zesDevicePciGetState(pSysmanDevice->toHandle(), &state);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(static_cast<uint32_t>(state.speed.gen), pKmdSysManager->mockCurrentLinkSpeed[KmdSysman::PciDomainsType::PciCurrentDevice]);
    EXPECT_EQ(static_cast<uint32_t>(state.speed.width), pKmdSysManager->mockCurrentLinkWidth[KmdSysman::PciDomainsType::PciCurrentDevice]);
}

TEST_F(SysmanDevicePciFixture, GivenValidSysmanHandleWhenCallingzetSysmanPciGetStateThenValidCurrentMaxBandwidthIsReturned) {
    setLocalMemorySupportedAndReinit(true);

    zes_pci_state_t state = {};
    ze_result_t result = zesDevicePciGetState(pSysmanDevice->toHandle(), &state);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(state.speed.maxBandwidth, pKmdSysManager->mockCurrentMaxBandwidth[KmdSysman::PciDomainsType::PciRootPort]);
}

TEST_F(SysmanDevicePciFixture, GivenValidSysmanHandleWhenCallingGetPciStateAndRequestMultipleFailsThenFailureIsReturned) {
    setLocalMemorySupportedAndReinit(true);
    pKmdSysManager->mockRequestMultiple = true;
    pKmdSysManager->mockRequestMultipleResult = ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    zes_pci_state_t pState = {};
    WddmPciImp *pPciImp = new WddmPciImp(pOsSysman);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pPciImp->getState(&pState));
    delete pPciImp;
}

TEST_F(SysmanDevicePciFixture, GivenValidSysmanHandleWhenCallingGetPciStateAndKmdSysmanCallFailsThenUnknownValuesAreReturned) {
    setLocalMemorySupportedAndReinit(true);
    pKmdSysManager->pciCurrentLinkSpeedReturnCode = KmdSysman::KmdSysmanFail;
    pKmdSysManager->pciCurrentLinkWidthReturnCode = KmdSysman::KmdSysmanFail;
    zes_pci_state_t pState = {};
    pState.speed.gen = -1;
    pState.speed.width = -1;
    WddmPciImp *pPciImp = new WddmPciImp(pOsSysman);
    EXPECT_EQ(ZE_RESULT_SUCCESS, pPciImp->getState(&pState));
    EXPECT_EQ(pState.speed.gen, -1);
    EXPECT_EQ(pState.speed.gen, -1);
    delete pPciImp;
}

TEST_F(SysmanDevicePciFixture, WhenConvertingLinkSpeedThenResultIsCorrect) {
    for (int32_t i = PciGenerations::PciGen1; i <= PciGenerations::PciGen5; i++) {
        double speed = convertPciGenToLinkSpeed(i);
        int32_t gen = convertLinkSpeedToPciGen(speed);
        EXPECT_EQ(i, gen);
    }

    EXPECT_EQ(-1, convertLinkSpeedToPciGen(0.0));
    EXPECT_EQ(0.0, convertPciGenToLinkSpeed(0));
}

TEST_F(SysmanDevicePciFixture, GivenValidSysmanHandleWhenGettingResizableBarSupportAndRequestSingleFailsThenUnknownValuesAreReturned) {
    setLocalMemorySupportedAndReinit(true);
    pKmdSysManager->mockRequestSingle = true;
    pKmdSysManager->mockRequestSingleResult = ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    WddmPciImp *pPciImp = new WddmPciImp(pOsSysman);
    EXPECT_EQ(false, pPciImp->resizableBarSupported(2u));
    delete pPciImp;
}

TEST_F(SysmanDevicePciFixture, GivenValidSysmanHandleWhenGettingResizableBarEnabledAndRequestSingleFailsThenUnknownValuesAreReturned) {
    setLocalMemorySupportedAndReinit(true);
    pKmdSysManager->mockRequestSingle = true;
    pKmdSysManager->mockRequestSingleResult = ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    uint32_t barIndex = 1;
    WddmPciImp *pPciImp = new WddmPciImp(pOsSysman);
    EXPECT_EQ(false, pPciImp->resizableBarEnabled(barIndex));
    delete pPciImp;
}

using SysmanDevicePciFixtureBmg = SysmanPlatformFixture<SysmanDevicePciFixture, IGFX_BMG>;

TEST_F(SysmanDevicePciFixtureBmg, GivenValidSysmanHandleWhenCallingGetPropertiesThenPropertiesAreSetToTrue) {
    zes_pci_properties_t properties = {};
    WddmPciImp *pPciImp = new WddmPciImp(pOsSysman);
    EXPECT_EQ(ZE_RESULT_SUCCESS, pPciImp->getProperties(&properties));
    EXPECT_TRUE(properties.haveBandwidthCounters);
    EXPECT_TRUE(properties.havePacketCounters);
    EXPECT_TRUE(properties.haveReplayCounters);
    delete pPciImp;
}

using SysmanDevicePciFixtureNotBmgOrCri = SysmanPlatformParamFixture<SysmanDevicePciFixture>;
SYSMAN_INSTANTIATE_FOR_PRODUCTS(SysmanDevicePciFixtureNotBmgOrCri, IsNotBmgOrCri);

TEST_P(SysmanDevicePciFixtureNotBmgOrCri, GivenValidSysmanHandleWhenCallingGetPropertiesThenPropertiesAreSetToFalse) {
    zes_pci_properties_t properties = {};
    WddmPciImp *pPciImp = new WddmPciImp(pOsSysman);
    EXPECT_EQ(ZE_RESULT_SUCCESS, pPciImp->getProperties(&properties));
    EXPECT_FALSE(properties.haveBandwidthCounters);
    EXPECT_FALSE(properties.havePacketCounters);
    EXPECT_FALSE(properties.haveReplayCounters);
    delete pPciImp;
}

TEST_F(SysmanDevicePciFixtureBmg, GivenValidDeviceHandleWhenGettingZesDevicePciGetStatsThenValidReadingIsRetrieved) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsCreateFile)> psysCallsCreateFile(&NEO::SysCalls::sysCallsCreateFile, [](LPCWSTR lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode, LPSECURITY_ATTRIBUTES lpSecurityAttributes, DWORD dwCreationDisposition, DWORD dwFlagsAndAttributes, HANDLE hTemplateFile) -> HANDLE {
        return reinterpret_cast<HANDLE>(static_cast<uintptr_t>(0x7));
    });
    VariableBackup<decltype(NEO::SysCalls::sysCallsDeviceIoControl)> psysCallsDeviceIoControl(&NEO::SysCalls::sysCallsDeviceIoControl, [](HANDLE hDevice, DWORD dwIoControlCode, LPVOID lpInBuffer, DWORD nInBufferSize, LPVOID lpOutBuffer, DWORD nOutBufferSize, LPDWORD lpBytesReturned, LPOVERLAPPED lpOverlapped) -> BOOL {
        PmtSysman::PmtTelemetryRead *readRequest = static_cast<PmtSysman::PmtTelemetryRead *>(lpInBuffer);
        switch (readRequest->offset) {
        case 70:
            *lpBytesReturned = 4;
            *static_cast<uint32_t *>(lpOutBuffer) = mockRxCounter;
            return true;
        case 72:
            *lpBytesReturned = 4;
            *static_cast<uint32_t *>(lpOutBuffer) = mockTxCounter;
            return true;
        case 74:
            *lpBytesReturned = 4;
            *static_cast<uint32_t *>(lpOutBuffer) = mockRxPacketCounter;
            return true;
        case 76:
            *lpBytesReturned = 4;
            *static_cast<uint32_t *>(lpOutBuffer) = mockTxPacketCounter;
            return true;
        default:
            *lpBytesReturned = 4;
            *static_cast<uint32_t *>(lpOutBuffer) = 0;
            return true;
        }
        return false;
    });
    uint64_t initialTimestamp = SysmanDevice::getSysmanTimestamp();
    zes_pci_stats_t stats;
    ze_result_t result = zesDevicePciGetStats(pSysmanDevice->toHandle(), &stats);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(stats.rxCounter, mockRxCounter);
    EXPECT_EQ(stats.txCounter, mockTxCounter);
    EXPECT_EQ(stats.packetCounter, mockRxPacketCounter + mockTxPacketCounter);
    EXPECT_GE(stats.timestamp, initialTimestamp);
}

TEST_F(SysmanDevicePciFixtureBmg, GivenNullPmtHandleWhenGettingZesDevicePciGetStatsThenCallFails) {
    pWddmSysmanImp->pPmt.reset(nullptr);
    zes_pci_stats_t stats;
    ze_result_t result = zesDevicePciGetStats(pSysmanDevice->toHandle(), &stats);
    ASSERT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, result);
}

TEST_F(SysmanDevicePciFixtureBmg, GivenValidPmtHandleWhenCallingZesDevicePciGetStatsAndIoctlFailsThenCallsFails) {
    static int count = 8;
    VariableBackup<decltype(NEO::SysCalls::sysCallsCreateFile)> psysCallsCreateFile(&NEO::SysCalls::sysCallsCreateFile, [](LPCWSTR lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode, LPSECURITY_ATTRIBUTES lpSecurityAttributes, DWORD dwCreationDisposition, DWORD dwFlagsAndAttributes, HANDLE hTemplateFile) -> HANDLE {
        return reinterpret_cast<HANDLE>(static_cast<uintptr_t>(0x7));
    });
    VariableBackup<decltype(NEO::SysCalls::sysCallsDeviceIoControl)> psysCallsDeviceIoControl(&NEO::SysCalls::sysCallsDeviceIoControl, [](HANDLE hDevice, DWORD dwIoControlCode, LPVOID lpInBuffer, DWORD nInBufferSize, LPVOID lpOutBuffer, DWORD nOutBufferSize, LPDWORD lpBytesReturned, LPOVERLAPPED lpOverlapped) -> BOOL {
        PmtSysman::PmtTelemetryRead *readRequest = static_cast<PmtSysman::PmtTelemetryRead *>(lpInBuffer);
        switch (readRequest->offset) {
        case 69:
            *lpBytesReturned = 4;
            *static_cast<uint32_t *>(lpOutBuffer) = 0;
            return count == 1 ? false : true;
        case 70:
            *lpBytesReturned = 4;
            *static_cast<uint32_t *>(lpOutBuffer) = mockRxCounter;
            return count == 2 ? false : true;
        case 71:
            *lpBytesReturned = 4;
            *static_cast<uint32_t *>(lpOutBuffer) = 9;
            return count == 3 ? false : true;
        case 72:
            *lpBytesReturned = 4;
            *static_cast<uint32_t *>(lpOutBuffer) = mockTxCounter;
            return count == 4 ? false : true;
        case 73:
            *lpBytesReturned = 4;
            *static_cast<uint32_t *>(lpOutBuffer) = 0;
            return count == 5 ? false : true;
        case 74:
            *lpBytesReturned = 4;
            *static_cast<uint32_t *>(lpOutBuffer) = mockRxPacketCounter;
            return count == 6 ? false : true;
        case 75:
            *lpBytesReturned = 4;
            *static_cast<uint32_t *>(lpOutBuffer) = 0;
            return count == 7 ? false : true;
        case 76:
            *lpBytesReturned = 4;
            *static_cast<uint32_t *>(lpOutBuffer) = mockTxPacketCounter;
            return count == 8 ? false : true;
        }
        return false;
    });
    zes_pci_stats_t stats;
    while (count) {
        ze_result_t result = zesDevicePciGetStats(pSysmanDevice->toHandle(), &stats);
        ASSERT_EQ(ZE_RESULT_ERROR_UNKNOWN, result);
        count--;
    }
}

TEST_F(SysmanDevicePciFixture, GivenValidSysmanHandleWhenCallingZesIntelDevicePciLinkSpeedUpdateExpThenVerifyApiCallFails) {
    ze_bool_t downgradeUpgrade = true;
    zes_device_action_t pendingAction = {};
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, zesIntelDevicePciLinkSpeedUpdateExp(pSysmanDevice->toHandle(), downgradeUpgrade, &pendingAction));
}

TEST_F(SysmanDevicePciFixture, GivenValidSysmanHandleWhenCallingZesDevicePciLinkSpeedUpdateExtThenVerifyApiCallFails) {
    ze_bool_t downgradeUpgrade = true;
    zes_device_action_t pendingAction = {};
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, zesDevicePciLinkSpeedUpdateExt(pSysmanDevice->toHandle(), downgradeUpgrade, &pendingAction));
}

TEST_F(SysmanDevicePciFixture, GivenValidSysmanHandleWhenCallingZesDevicePciGetPropertiesWithWrongExtensionStructureThenUnsupportedFeatureIsReturned) {
    zes_pci_properties_t properties = {};
    zes_intel_pci_link_speed_downgrade_exp_properties_t extProps = {};
    extProps.stype = ZES_STRUCTURE_TYPE_FORCE_UINT32;
    properties.pNext = &extProps;
    ze_result_t result = zesDevicePciGetProperties(pSysmanDevice->toHandle(), &properties);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, result);

    // Repeat the test for zes_pci_link_speed_downgrade_ext_properties_t
    properties = {};
    zes_pci_link_speed_downgrade_ext_properties_t extProps1 = {};
    extProps1.stype = ZES_STRUCTURE_TYPE_FORCE_UINT32;
    properties.pNext = &extProps1;
    result = zesDevicePciGetProperties(pSysmanDevice->toHandle(), &properties);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, result);
}

TEST_F(SysmanDevicePciFixture, GivenValidSysmanHandleWhenCallingZesDevicePciGetPropertiesWithExtensionStructureThenExtensionIsNotFilledAndUnsupportedFeatureIsReturned) {
    zes_pci_properties_t properties = {};
    zes_intel_pci_link_speed_downgrade_exp_properties_t extProps = {};
    extProps.stype = ZES_INTEL_PCI_LINK_SPEED_DOWNGRADE_EXP_PROPERTIES;
    extProps.maxPciGenSupported = mockUntouchedPciGen;
    properties.pNext = &extProps;
    ze_result_t result = zesDevicePciGetProperties(pSysmanDevice->toHandle(), &properties);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, result);
    EXPECT_EQ(extProps.maxPciGenSupported, mockUntouchedPciGen);

    // Repeat the test for zes_pci_link_speed_downgrade_ext_properties_t
    properties = {};
    zes_pci_link_speed_downgrade_ext_properties_t extProps1 = {};
    extProps1.stype = ZES_STRUCTURE_TYPE_PCI_LINK_SPEED_DOWNGRADE_EXT_PROPERTIES;
    extProps1.maxPciGenSupported = mockUntouchedPciGen;
    properties.pNext = &extProps1;
    result = zesDevicePciGetProperties(pSysmanDevice->toHandle(), &properties);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, result);
    EXPECT_EQ(extProps1.maxPciGenSupported, mockUntouchedPciGen);
}

TEST_F(SysmanDevicePciFixture, GivenUninitializedExtensionChainPointerWhenCallingZesDevicePciGetPropertiesThenChainIsNotDereferencedAndUnsupportedFeatureIsReturned) {
    zes_pci_properties_t properties = {};
    auto uninitializedPnext = reinterpret_cast<void *>(static_cast<uintptr_t>(0xDEADBEEFu));
    properties.pNext = uninitializedPnext;

    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, zesDevicePciGetProperties(pSysmanDevice->toHandle(), &properties));
    EXPECT_EQ(uninitializedPnext, properties.pNext);
}

TEST_F(SysmanDevicePciFixture, GivenValidSysmanHandleWhenCallingZesDevicePciGetPropertiesWithExtensionStructureAndExtStructureIsSupportedThenUnsupportedFeatureIsReturned) {
    delete pSysmanDeviceImp->pPci;
    pSysmanDeviceImp->getRootDeviceEnvironment().getMutableHardwareInfo()->capabilityTable.isIntegratedDevice = false;
    PciImp *pPciImp = new PciImp(pOsSysman);
    pSysmanDeviceImp->pPci = pPciImp;

    if (pSysmanDeviceImp->pPci) {
        pSysmanDeviceImp->pPci->init();
        pPciImp->pOsPci->isPciDowngradePropertiesAvailable = true;
    }

    zes_pci_properties_t properties = {};
    zes_intel_pci_link_speed_downgrade_exp_properties_t extProps = {};
    extProps.stype = ZES_INTEL_PCI_LINK_SPEED_DOWNGRADE_EXP_PROPERTIES;
    properties.pNext = &extProps;
    ze_result_t result = zesDevicePciGetProperties(pSysmanDevice->toHandle(), &properties);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, result);

    // Repeat the test for zes_pci_link_speed_downgrade_ext_properties_t
    properties = {};
    zes_pci_link_speed_downgrade_ext_properties_t extProps1 = {};
    extProps1.stype = ZES_STRUCTURE_TYPE_PCI_LINK_SPEED_DOWNGRADE_EXT_PROPERTIES;
    properties.pNext = &extProps1;
    result = zesDevicePciGetProperties(pSysmanDevice->toHandle(), &properties);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, result);
}

TEST_F(SysmanDevicePciFixture, GivenValidSysmanHandleWhenCallingZesDevicePciGetPropertiesWithWrongExtensionStructureAndExtStructureIsSupportedThenUnsupportedFeatureIsReturned) {
    delete pSysmanDeviceImp->pPci;
    pSysmanDeviceImp->getRootDeviceEnvironment().getMutableHardwareInfo()->capabilityTable.isIntegratedDevice = false;
    PciImp *pPciImp = new PciImp(pOsSysman);
    pSysmanDeviceImp->pPci = pPciImp;

    if (pSysmanDeviceImp->pPci) {
        pSysmanDeviceImp->pPci->init();
        pPciImp->pOsPci->isPciDowngradePropertiesAvailable = true;
    }

    zes_pci_properties_t properties = {};
    zes_intel_pci_link_speed_downgrade_exp_properties_t extProps = {};
    extProps.stype = ZES_STRUCTURE_TYPE_FORCE_UINT32;
    properties.pNext = &extProps;
    ze_result_t result = zesDevicePciGetProperties(pSysmanDevice->toHandle(), &properties);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, result);

    // Repeat the test for zes_pci_link_speed_downgrade_ext_properties_t
    properties = {};
    zes_pci_link_speed_downgrade_ext_properties_t extProps1 = {};
    extProps1.stype = ZES_STRUCTURE_TYPE_FORCE_UINT32;
    properties.pNext = &extProps1;
    result = zesDevicePciGetProperties(pSysmanDevice->toHandle(), &properties);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, result);
}

TEST_F(SysmanDevicePciFixture, GivenValidSysmanHandleWhenCallingZesDevicePciGetPropertiesWithPciConfigExtensionThenExtensionIsNotFilledAndUnsupportedFeatureIsReturned) {
    zes_pci_properties_t properties = {};
    zes_pci_config_properties_t configProps = {};
    configProps.stype = ZES_STRUCTURE_TYPE_PCI_CONFIG_PROPERTIES;
    properties.pNext = &configProps;

    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, zesDevicePciGetProperties(pSysmanDevice->toHandle(), &properties));
    EXPECT_EQ(0, configProps.vendorId);
    EXPECT_EQ(0, configProps.deviceId);
    EXPECT_EQ(0u, configProps.pcieCapabilityVersion);
    EXPECT_EQ(0u, configProps.supportedLinkSpeeds);
}

TEST_F(SysmanDevicePciFixture, GivenPciBdfInfoPointerIsNotInitializedWhenPciGetPropertiesIsInvokedThenErrorIsReturned) {
    pSysmanDevice->isDeviceInSurvivabilityMode = true;

    auto pOriginalOsSysman = pSysmanDeviceImp->pOsSysman;

    auto pMockSysman = std::make_unique<PciWddmSysmanImp>(pSysmanDeviceImp);
    pMockSysman->isPciBdfInfoPointerNull = true;

    pSysmanDeviceImp->pOsSysman = pMockSysman.get();

    auto testPciImp = std::make_unique<L0::Sysman::PciImp>(pMockSysman.get());

    zes_pci_properties_t properties = {};
    ze_result_t result = testPciImp->pciStaticProperties(&properties);
    EXPECT_EQ(ZE_RESULT_ERROR_UNKNOWN, result);

    // Restore the original pOsSysman and clean up
    pSysmanDeviceImp->pOsSysman = pOriginalOsSysman;
    pMockSysman.reset();
}

TEST_F(SysmanDevicePciFixture, GivenPciBdfInfoValuesAreInvalidWhenPciGetPropertiesIsInvokedThenErrorIsReturned) {
    pSysmanDevice->isDeviceInSurvivabilityMode = true;

    auto pOriginalOsSysman = pSysmanDeviceImp->pOsSysman;

    auto pMockSysman = std::make_unique<PciWddmSysmanImp>(pSysmanDeviceImp);
    pMockSysman->isPciBdfInfoObjectInitialized = false;

    pSysmanDeviceImp->pOsSysman = pMockSysman.get();

    auto testPciImp = std::make_unique<L0::Sysman::PciImp>(pMockSysman.get());

    zes_pci_properties_t properties = {};
    ze_result_t result = testPciImp->pciStaticProperties(&properties);
    EXPECT_EQ(ZE_RESULT_ERROR_UNKNOWN, result);

    // Restore the original pOsSysman and clean up
    pSysmanDeviceImp->pOsSysman = pOriginalOsSysman;
    pMockSysman.reset();
}

TEST_F(SysmanDevicePciFixture, GivenProperPciBdfInfoObjectWhenPciGetPropertiesIsInvokedThenCorrectBdfValuesAreReturned) {
    pSysmanDevice->isDeviceInSurvivabilityMode = true;

    auto pOriginalOsSysman = pSysmanDeviceImp->pOsSysman;

    auto pMockSysman = std::make_unique<PciWddmSysmanImp>(pSysmanDeviceImp);

    pSysmanDeviceImp->pOsSysman = pMockSysman.get();

    auto testPciImp = std::make_unique<L0::Sysman::PciImp>(pMockSysman.get());

    zes_pci_properties_t properties = {};
    ze_result_t result = testPciImp->pciStaticProperties(&properties);

    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(pMockSysman->testPciBus, properties.address.bus);
    EXPECT_EQ(pMockSysman->testPciDomain, properties.address.domain);
    EXPECT_EQ(pMockSysman->testPciFunction, properties.address.function);
    EXPECT_EQ(pMockSysman->testPciDevice, properties.address.device);

    // Restore the original pOsSysman and clean up
    pSysmanDeviceImp->pOsSysman = pOriginalOsSysman;
    pMockSysman.reset();
}

TEST_F(SysmanDevicePciFixture, GivenDeviceInSurvivabilityModeWhenPciConfigExtensionIsChainedThenBdfIsFilledAndExtensionIsNotFilledAndUnsupportedFeatureIsReturned) {
    pSysmanDevice->isDeviceInSurvivabilityMode = true;

    auto pOriginalOsSysman = pSysmanDeviceImp->pOsSysman;

    auto pMockSysman = std::make_unique<PciWddmSysmanImp>(pSysmanDeviceImp);
    pMockSysman->pKmdSysManager = new PciKmdSysManager;

    pSysmanDeviceImp->pOsSysman = pMockSysman.get();

    auto testPciImp = std::make_unique<L0::Sysman::PciImp>(pMockSysman.get());

    zes_pci_properties_t properties = {};
    zes_pci_config_properties_t configProps = {};
    configProps.stype = ZES_STRUCTURE_TYPE_PCI_CONFIG_PROPERTIES;
    properties.pNext = &configProps;

    ze_result_t result = testPciImp->pciStaticProperties(&properties);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, result);

    EXPECT_EQ(pMockSysman->testPciBus, properties.address.bus);
    EXPECT_EQ(pMockSysman->testPciDomain, properties.address.domain);
    EXPECT_EQ(pMockSysman->testPciFunction, properties.address.function);
    EXPECT_EQ(pMockSysman->testPciDevice, properties.address.device);

    EXPECT_EQ(0, configProps.vendorId);
    EXPECT_EQ(0, configProps.deviceId);
    EXPECT_EQ(0u, configProps.pcieCapabilityVersion);
    EXPECT_EQ(0u, configProps.supportedLinkSpeeds);

    pSysmanDeviceImp->pOsSysman = pOriginalOsSysman;
    testPciImp.reset();
    pMockSysman.reset();
}

TEST_F(SysmanDevicePciFixture, GivenDeviceInSurvivabilityModeWhenMultipleExtensionsAreChainedThenNoneOfThemAreFilledAndUnsupportedFeatureIsReturned) {
    pSysmanDevice->isDeviceInSurvivabilityMode = true;

    auto pOriginalOsSysman = pSysmanDeviceImp->pOsSysman;

    auto pMockSysman = std::make_unique<PciWddmSysmanImp>(pSysmanDeviceImp);
    pMockSysman->pKmdSysManager = new PciKmdSysManager;

    pSysmanDeviceImp->pOsSysman = pMockSysman.get();

    auto testPciImp = std::make_unique<L0::Sysman::PciImp>(pMockSysman.get());

    zes_pci_properties_t properties = {};
    zes_pci_link_speed_downgrade_ext_properties_t downgradeProps = {};
    downgradeProps.stype = ZES_STRUCTURE_TYPE_PCI_LINK_SPEED_DOWNGRADE_EXT_PROPERTIES;
    zes_pci_config_properties_t configProps = {};
    configProps.stype = ZES_STRUCTURE_TYPE_PCI_CONFIG_PROPERTIES;

    properties.pNext = &downgradeProps;
    downgradeProps.pNext = &configProps;

    ze_result_t result = testPciImp->pciStaticProperties(&properties);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, result);

    EXPECT_EQ(0, downgradeProps.maxPciGenSupported);
    EXPECT_FALSE(downgradeProps.pciLinkSpeedUpdateCapable);

    EXPECT_EQ(0, configProps.vendorId);
    EXPECT_EQ(0, configProps.deviceId);
    EXPECT_EQ(0u, configProps.pcieCapabilityVersion);
    EXPECT_EQ(0u, configProps.supportedLinkSpeeds);

    pSysmanDeviceImp->pOsSysman = pOriginalOsSysman;
    testPciImp.reset();
    pMockSysman.reset();
}

TEST_F(SysmanDevicePciFixture, GivenDeviceInSurvivabilityModeWhenPciGetPropertiesWithExtensionIsCalledTwiceThenOsPciIsCreatedOnceAndReusedAndUnsupportedFeatureIsReturned) {
    pSysmanDevice->isDeviceInSurvivabilityMode = true;

    auto pOriginalOsSysman = pSysmanDeviceImp->pOsSysman;

    auto pMockSysman = std::make_unique<PciWddmSysmanImp>(pSysmanDeviceImp);
    pMockSysman->pKmdSysManager = new PciKmdSysManager;

    pSysmanDeviceImp->pOsSysman = pMockSysman.get();

    auto testPciImp = std::make_unique<L0::Sysman::PciImp>(pMockSysman.get());
    EXPECT_EQ(nullptr, testPciImp->pOsPci);

    zes_pci_properties_t properties = {};
    zes_pci_config_properties_t configProps = {};
    configProps.stype = ZES_STRUCTURE_TYPE_PCI_CONFIG_PROPERTIES;
    properties.pNext = &configProps;

    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, testPciImp->pciStaticProperties(&properties));
    auto pOsPciAfterFirstCall = testPciImp->pOsPci;
    EXPECT_NE(nullptr, pOsPciAfterFirstCall);

    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, testPciImp->pciStaticProperties(&properties));
    EXPECT_EQ(pOsPciAfterFirstCall, testPciImp->pOsPci);

    EXPECT_EQ(pMockSysman->testPciBus, properties.address.bus);
    EXPECT_EQ(pMockSysman->testPciDomain, properties.address.domain);
    EXPECT_EQ(pMockSysman->testPciFunction, properties.address.function);
    EXPECT_EQ(pMockSysman->testPciDevice, properties.address.device);

    pSysmanDeviceImp->pOsSysman = pOriginalOsSysman;
    testPciImp.reset();
    pMockSysman.reset();
}

TEST_F(SysmanDevicePciFixture, GivenValidSysmanHandleWhenGettingPciConfigPropertiesThenUnsupportedFeatureIsReturned) {
    auto pPciImp = static_cast<L0::Sysman::PciImp *>(pSysmanDeviceImp->pPci);
    zes_pci_config_properties_t configProps = {};
    configProps.stype = ZES_STRUCTURE_TYPE_PCI_CONFIG_PROPERTIES;

    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pPciImp->pOsPci->getPciConfigProperties(&configProps));
}

TEST_F(SysmanDevicePciFixture, GivenPciPropertiesStypeSetWhenCallingZesDevicePciGetPropertiesThenStypeIsPreserved) {
    zes_pci_properties_t properties = {};
    properties.stype = ZES_STRUCTURE_TYPE_PCI_PROPERTIES;

    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDevicePciGetProperties(pSysmanDevice->toHandle(), &properties));
    EXPECT_EQ(ZES_STRUCTURE_TYPE_PCI_PROPERTIES, properties.stype);
}

TEST_F(SysmanDevicePciFixture, GivenUnrecognizedExtensionStructureWhenGettingPciStateThenInvalidArgumentIsReturned) {
    zes_pci_properties_t unrecognizedExtension = {ZES_STRUCTURE_TYPE_PCI_PROPERTIES};
    zes_pci_state_t state = {ZES_STRUCTURE_TYPE_PCI_STATE};
    state.pNext = &unrecognizedExtension;
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, zesDevicePciGetState(pSysmanDevice->toHandle(), &state));
}

TEST_F(SysmanDevicePciFixture, GivenLinkSpeedDowngradeExtensionStructureWhenGettingPciStateThenUnsupportedFeatureIsReturned) {
    zes_pci_link_speed_downgrade_ext_state_t downgradeExtState = {ZES_STRUCTURE_TYPE_PCI_LINK_SPEED_DOWNGRADE_EXT_STATE};
    zes_pci_state_t state = {ZES_STRUCTURE_TYPE_PCI_STATE};
    state.pNext = &downgradeExtState;
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, zesDevicePciGetState(pSysmanDevice->toHandle(), &state));

    zes_intel_pci_link_speed_downgrade_exp_state_t downgradeExpState = {ZES_INTEL_PCI_LINK_SPEED_DOWNGRADE_EXP_STATE};
    state.pNext = &downgradeExpState;
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, zesDevicePciGetState(pSysmanDevice->toHandle(), &state));
}

} // namespace ult
} // namespace Sysman
} // namespace L0
