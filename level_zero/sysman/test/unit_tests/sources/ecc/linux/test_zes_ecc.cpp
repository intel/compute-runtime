/*
 * Copyright (C) 2023-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/helpers/stream_capture.h"

#include "level_zero/sysman/source/shared/linux/product_helper/sysman_product_helper_hw.h"
#include "level_zero/sysman/test/unit_tests/sources/ecc/linux/mock_ecc.h"

namespace L0 {
namespace Sysman {
namespace ult {

class ZesEccFixture : public SysmanDeviceFixture {
  protected:
    L0::Sysman::SysmanDevice *device = nullptr;
    std::unique_ptr<MockEccFwInterface> pMockFwInterface;
    L0::Sysman::FirmwareUtil *pFwUtilInterfaceOld = nullptr;
    L0::Sysman::EccImp *pEccImp;

    void SetUp() override {
        SysmanDeviceFixture::SetUp();
        device = pSysmanDevice;
        pFwUtilInterfaceOld = pLinuxSysmanImp->pFwUtilInterface;
        pMockFwInterface = std::make_unique<MockEccFwInterface>();
        pLinuxSysmanImp->pFwUtilInterface = pMockFwInterface.get();

        pEccImp = static_cast<L0::Sysman::EccImp *>(pSysmanDeviceImp->pEcc);
    }

    void TearDown() override {
        pEccImp = nullptr;

        pLinuxSysmanImp->pFwUtilInterface = pFwUtilInterfaceOld;
        SysmanDeviceFixture::TearDown();
    }
};

TEST_F(ZesEccFixture, GivenValidSysmanHandleAndEccUnsupportedWhenCallingEccApisThenVerifyApiCallFails) {
    struct MockSysmanProductHelperEcc : L0::Sysman::SysmanProductHelperHw<IGFX_UNKNOWN> {
        MockSysmanProductHelperEcc() = default;
    };

    std::unique_ptr<SysmanProductHelper> pSysmanProductHelper = std::make_unique<MockSysmanProductHelperEcc>();
    std::swap(pLinuxSysmanImp->pSysmanProductHelper, pSysmanProductHelper);

    ze_bool_t eccAvailable = true;
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, zesDeviceEccAvailable(device, &eccAvailable));

    ze_bool_t eccConfigurable = true;
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, zesDeviceEccConfigurable(device, &eccConfigurable));

    zes_device_ecc_properties_t props = {};
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, zesDeviceGetEccState(device, &props));

    zes_device_ecc_desc_t newState = {ZES_STRUCTURE_TYPE_DEVICE_ECC_DESC, nullptr, ZES_DEVICE_ECC_STATE_ENABLED};
    zes_device_ecc_properties_t setProps = {};
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, zesDeviceSetEccState(device, &newState, &setProps));
}

TEST_F(ZesEccFixture, GivenBdfChangedWhenCallingReInitThenCachedFwInterfaceIsRefreshedToTheNewInstance) {
    // ECC only routes through the FwUtil when the product supports ecc configuration.
    struct MockSysmanProductHelperEccSupported : L0::Sysman::SysmanProductHelperHw<IGFX_UNKNOWN> {
        bool isEccConfigurationSupported() override { return true; }
    };
    std::unique_ptr<SysmanProductHelper> pSysmanProductHelper = std::make_unique<MockSysmanProductHelperEccSupported>();
    std::swap(pLinuxSysmanImp->pSysmanProductHelper, pSysmanProductHelper);

    ze_bool_t eccAvailable = false;
    pMockFwInterface->mockEccAvailable = true;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDeviceEccAvailable(device, &eccAvailable));
    EXPECT_TRUE(eccAvailable);

    auto pNewFwInterface = std::make_unique<MockEccFwInterface>();
    pNewFwInterface->mockEccAvailable = false;
    pLinuxSysmanImp->pFwUtilInterface = pNewFwInterface.get();

    pEccImp->reInit();

    eccAvailable = true;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDeviceEccAvailable(device, &eccAvailable));
    EXPECT_FALSE(eccAvailable);

    pLinuxSysmanImp->pFwUtilInterface = pMockFwInterface.get();
    std::swap(pLinuxSysmanImp->pSysmanProductHelper, pSysmanProductHelper);
}

TEST_F(ZesEccFixture, GivenProductReportsEccWithoutFirmwareWhenCallingEccApisThenProductHelperValuesAreReturnedWithoutFirmwareError) {
    struct MockSysmanProductHelperEccWithoutFirmware : L0::Sysman::SysmanProductHelperHw<IGFX_UNKNOWN> {
        bool isEccConfigurationSupported() override { return false; }
        ze_result_t getEccAvailable(L0::Sysman::LinuxSysmanImp *pOsSysmanImp, ze_bool_t *pAvailable) override {
            *pAvailable = false;
            return ZE_RESULT_SUCCESS;
        }
        ze_result_t getEccConfigurable(L0::Sysman::LinuxSysmanImp *pOsSysmanImp, ze_bool_t *pConfigurable) override {
            *pConfigurable = false;
            return ZE_RESULT_SUCCESS;
        }
        ze_result_t getEccState(L0::Sysman::LinuxSysmanImp *pOsSysmanImp, zes_device_ecc_properties_t *pState) override {
            pState->currentState = ZES_DEVICE_ECC_STATE_ENABLED;
            return ZE_RESULT_SUCCESS;
        }
    };
    std::unique_ptr<L0::Sysman::SysmanProductHelper> pEccProductHelper = std::make_unique<MockSysmanProductHelperEccWithoutFirmware>();
    std::swap(pLinuxSysmanImp->pSysmanProductHelper, pEccProductHelper);
    DebugManagerStateRestore restorer;
    NEO::debugManager.flags.PrintDebugMessages.set(true);

    StreamCapture capture;
    capture.captureStderr();
    ze_bool_t eccAvailable = true;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDeviceEccAvailable(pSysmanDevice->toHandle(), &eccAvailable));
    ze_bool_t eccConfigurable = true;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDeviceEccConfigurable(pSysmanDevice->toHandle(), &eccConfigurable));
    zes_device_ecc_properties_t properties = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDeviceGetEccState(pSysmanDevice->toHandle(), &properties));
    zes_device_ecc_desc_t newState = {ZES_STRUCTURE_TYPE_DEVICE_ECC_DESC, nullptr, ZES_DEVICE_ECC_STATE_DISABLED};
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, zesDeviceSetEccState(pSysmanDevice->toHandle(), &newState, &properties));
    EXPECT_TRUE(capture.getCapturedStderr().empty());

    EXPECT_FALSE(eccAvailable);
    EXPECT_FALSE(eccConfigurable);
    EXPECT_EQ(ZES_DEVICE_ECC_STATE_ENABLED, properties.currentState);
    std::swap(pLinuxSysmanImp->pSysmanProductHelper, pEccProductHelper);
}

} // namespace ult
} // namespace Sysman
} // namespace L0
