/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/common/test_macros/test.h"

#include "level_zero/sysman/test/unit_tests/common/sysman_platform_fixture.h"
#include "level_zero/sysman/test/unit_tests/sources/ecc/windows/mock_ecc.h"
#include "level_zero/sysman/test/unit_tests/sources/shared/windows/product_helper/mock_cri_pmt_telemetry.h"

namespace L0 {
namespace Sysman {
namespace ult {

constexpr uint32_t criEccStateOffset = 14;
constexpr uint32_t criEccStateEnabled = 0x1u;
constexpr uint32_t criEccStateAllBitsButEnabled = 0xFFFFFFFEu;

class SysmanProductHelperCriEccTest : public SysmanDeviceFixture, public MockCriPmtTelemetry {
  protected:
    std::unique_ptr<EccFwInterface> pMockFwInterface;
    L0::Sysman::FirmwareUtil *pFwUtilInterfaceOld = nullptr;

    void SetUp() override {
        SysmanDeviceFixture::SetUp();

        auto pPmt = new PublicPlatformMonitoringTech(pWddmSysmanImp->getSysmanProductHelper(), 0, 0, 0);
        pPmt->keyOffsetMap = {{"ECC_STATE", {criEccStateOffset, criGfspTelemetryIndex}}};
        pPmt->deviceInterface = L0::Sysman::ult::deviceInterface;
        pWddmSysmanImp->pPmt.reset(pPmt);

        pFwUtilInterfaceOld = pWddmSysmanImp->pFwUtilInterface;
        pMockFwInterface = std::make_unique<EccFwInterface>();
        pWddmSysmanImp->pFwUtilInterface = pMockFwInterface.get();

        setGfspValue(criEccStateOffset, criEccStateEnabled);
    }

    void TearDown() override {
        pWddmSysmanImp->pFwUtilInterface = pFwUtilInterfaceOld;
        SysmanDeviceFixture::TearDown();
    }
};

using SysmanProductHelperCriEccTestCri = SysmanPlatformFixture<SysmanProductHelperCriEccTest, IGFX_CRI>;

TEST_F(SysmanProductHelperCriEccTestCri, GivenEccEnabledInPmtWhenGettingEccStateThenEnabledStateWithoutPendingChangeIsReturned) {
    zes_device_ecc_properties_t properties = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDeviceGetEccState(pSysmanDevice->toHandle(), &properties));
    EXPECT_EQ(ZES_DEVICE_ECC_STATE_ENABLED, properties.currentState);
    EXPECT_EQ(ZES_DEVICE_ECC_STATE_UNAVAILABLE, properties.pendingState);
    EXPECT_EQ(ZES_DEVICE_ACTION_NONE, properties.pendingAction);
}

TEST_F(SysmanProductHelperCriEccTestCri, GivenOnlyBitsOtherThanEnabledBitSetInPmtWhenGettingEccStateThenDisabledStateIsReturned) {
    setGfspValue(criEccStateOffset, criEccStateAllBitsButEnabled);
    zes_device_ecc_properties_t properties = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDeviceGetEccState(pSysmanDevice->toHandle(), &properties));
    EXPECT_EQ(ZES_DEVICE_ECC_STATE_DISABLED, properties.currentState);
}

TEST_F(SysmanProductHelperCriEccTestCri, GivenDefaultPropertiesExtensionWhenGettingEccStateThenDefaultStateMatchesCurrentState) {
    zes_device_ecc_default_properties_ext_t defaultProperties = {};
    defaultProperties.stype = ZES_STRUCTURE_TYPE_DEVICE_ECC_DEFAULT_PROPERTIES_EXT;
    zes_device_ecc_default_properties_ext_t unknownExtension = {};
    unknownExtension.stype = ZES_STRUCTURE_TYPE_FORCE_UINT32;
    unknownExtension.pNext = &defaultProperties;
    zes_device_ecc_properties_t properties = {};
    properties.pNext = &unknownExtension;

    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDeviceGetEccState(pSysmanDevice->toHandle(), &properties));
    EXPECT_EQ(ZES_DEVICE_ECC_STATE_ENABLED, defaultProperties.defaultState);
}

TEST_F(SysmanProductHelperCriEccTestCri, GivenEccStateInPmtWhenCheckingEccAvailableThenAvailabilityFollowsEnabledBit) {
    ze_bool_t eccAvailable = false;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDeviceEccAvailable(pSysmanDevice->toHandle(), &eccAvailable));
    EXPECT_TRUE(eccAvailable);

    setGfspValue(criEccStateOffset, criEccStateAllBitsButEnabled);
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDeviceEccAvailable(pSysmanDevice->toHandle(), &eccAvailable));
    EXPECT_FALSE(eccAvailable);
}

TEST_F(SysmanProductHelperCriEccTestCri, GivenFwInterfaceIsPresentWhenCheckingEccConfigurableThenFalseIsReturned) {
    ze_bool_t eccConfigurable = true;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDeviceEccConfigurable(pSysmanDevice->toHandle(), &eccConfigurable));
    EXPECT_FALSE(eccConfigurable);
}

TEST_F(SysmanProductHelperCriEccTestCri, GivenFwInterfaceIsPresentWhenSettingEccStateThenUnsupportedFeatureIsReturned) {
    zes_device_ecc_desc_t newState = {ZES_STRUCTURE_TYPE_DEVICE_ECC_DESC, nullptr, ZES_DEVICE_ECC_STATE_DISABLED};
    zes_device_ecc_properties_t properties = {};
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, zesDeviceSetEccState(pSysmanDevice->toHandle(), &newState, &properties));
}

TEST_F(SysmanProductHelperCriEccTestCri, GivenPmtIsNotAvailableWhenGettingEccStateAndAvailabilityThenUnsupportedFeatureIsReturned) {
    pWddmSysmanImp->pPmt.reset(nullptr);

    zes_device_ecc_properties_t properties = {};
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, zesDeviceGetEccState(pSysmanDevice->toHandle(), &properties));

    ze_bool_t eccAvailable = false;
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, zesDeviceEccAvailable(pSysmanDevice->toHandle(), &eccAvailable));
}

TEST_F(SysmanProductHelperCriEccTestCri, GivenPmtReadFailsWhenGettingEccStateAndAvailabilityThenErrorIsReturned) {
    removeGfspValue(criEccStateOffset);

    zes_device_ecc_properties_t properties = {};
    EXPECT_EQ(ZE_RESULT_ERROR_UNKNOWN, zesDeviceGetEccState(pSysmanDevice->toHandle(), &properties));

    ze_bool_t eccAvailable = false;
    EXPECT_EQ(ZE_RESULT_ERROR_UNKNOWN, zesDeviceEccAvailable(pSysmanDevice->toHandle(), &eccAvailable));
}

} // namespace ult
} // namespace Sysman
} // namespace L0
