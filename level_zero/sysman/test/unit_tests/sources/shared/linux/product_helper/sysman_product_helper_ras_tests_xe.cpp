/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/test_macros/test.h"

#include "level_zero/sysman/source/shared/linux/product_helper/sysman_product_helper.h"
#include "level_zero/sysman/test/unit_tests/common/sysman_platform_fixture.h"
#include "level_zero/sysman/test/unit_tests/sources/linux/mock_sysman_fixture.h"
#include "level_zero/sysman/test/unit_tests/sources/ras/linux/mock_sysman_ras.h"

namespace L0 {
namespace Sysman {
namespace ult {

using SysmanProductHelperRasXeTest = SysmanDeviceFixture;

using SysmanProductHelperRasXeTestCri = SysmanPlatformFixture<SysmanProductHelperRasXeTest, IGFX_CRI>;

TEST_F(SysmanProductHelperRasXeTestCri, GivenCperOnQueryNodeIsClearedWhenCallingGetRasCperOnQueryExtThenFalseIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    auto pSysfsAccess = std::make_unique<MockRasSysfsAccess>();
    pSysfsAccess->mockCperOnQueryVal = 0u;

    ze_bool_t enabled = true;
    EXPECT_EQ(ZE_RESULT_SUCCESS, pSysmanProductHelper->getRasCperOnQueryExt(pSysfsAccess.get(), &enabled));
    EXPECT_FALSE(enabled);
}

TEST_F(SysmanProductHelperRasXeTestCri, GivenCperOnQueryNodeIsSetWhenCallingGetRasCperOnQueryExtThenTrueIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    auto pSysfsAccess = std::make_unique<MockRasSysfsAccess>();
    pSysfsAccess->mockCperOnQueryVal = 1u;

    ze_bool_t enabled = false;
    EXPECT_EQ(ZE_RESULT_SUCCESS, pSysmanProductHelper->getRasCperOnQueryExt(pSysfsAccess.get(), &enabled));
    EXPECT_TRUE(enabled);
}

TEST_F(SysmanProductHelperRasXeTestCri, GivenSysfsReadFailsWhenCallingGetRasCperOnQueryExtThenErrorIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    auto pSysfsAccess = std::make_unique<MockRasSysfsAccess>();
    pSysfsAccess->mockCperOnQueryReadResult = ZE_RESULT_ERROR_NOT_AVAILABLE;

    ze_bool_t enabled = false;
    EXPECT_EQ(ZE_RESULT_ERROR_NOT_AVAILABLE, pSysmanProductHelper->getRasCperOnQueryExt(pSysfsAccess.get(), &enabled));
}

TEST_F(SysmanProductHelperRasXeTestCri, GivenCperOnQueryIsEnabledAndDisabledWhenCallingSetRasCperOnQueryExtThenNodeIsUpdated) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    auto pSysfsAccess = std::make_unique<MockRasSysfsAccess>();

    EXPECT_EQ(ZE_RESULT_SUCCESS, pSysmanProductHelper->setRasCperOnQueryExt(pSysfsAccess.get(), true));
    EXPECT_EQ(1u, pSysfsAccess->mockCperOnQueryVal);

    EXPECT_EQ(ZE_RESULT_SUCCESS, pSysmanProductHelper->setRasCperOnQueryExt(pSysfsAccess.get(), false));
    EXPECT_EQ(0u, pSysfsAccess->mockCperOnQueryVal);
}

TEST_F(SysmanProductHelperRasXeTestCri, GivenSysfsWriteFailsWhenCallingSetRasCperOnQueryExtThenErrorIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    auto pSysfsAccess = std::make_unique<MockRasSysfsAccess>();
    pSysfsAccess->mockCperOnQueryWriteResult = ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS;

    EXPECT_EQ(ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS, pSysmanProductHelper->setRasCperOnQueryExt(pSysfsAccess.get(), true));
}

TEST_F(SysmanProductHelperRasXeTestCri, GivenCperOnQueryNodeIsSetWhenCallingRasGetCperOnQueryExtThenTrueIsReturned) {
    auto pSysfsAccess = std::make_unique<MockRasSysfsAccess>();
    VariableBackup<L0::Sysman::SysFsAccessInterface *> sysfsBackup(&pLinuxSysmanImp->pSysfsAccess, pSysfsAccess.get());
    pSysfsAccess->mockCperOnQueryVal = 1u;

    ze_bool_t enabled = false;
    EXPECT_EQ(ZE_RESULT_SUCCESS, SysmanDevice::rasGetCperOnQueryExt(pSysmanDevice->toHandle(), &enabled));
    EXPECT_TRUE(enabled);
}

TEST_F(SysmanProductHelperRasXeTestCri, GivenCperOnQueryIsStartedAndStoppedWhenCallingRasSetCperOnQueryExtThenNodeIsUpdated) {
    auto pSysfsAccess = std::make_unique<MockRasSysfsAccess>();
    VariableBackup<L0::Sysman::SysFsAccessInterface *> sysfsBackup(&pLinuxSysmanImp->pSysfsAccess, pSysfsAccess.get());

    EXPECT_EQ(ZE_RESULT_SUCCESS, SysmanDevice::rasSetCperOnQueryExt(pSysmanDevice->toHandle(), true));
    EXPECT_EQ(1u, pSysfsAccess->mockCperOnQueryVal);

    EXPECT_EQ(ZE_RESULT_SUCCESS, SysmanDevice::rasSetCperOnQueryExt(pSysmanDevice->toHandle(), false));
    EXPECT_EQ(0u, pSysfsAccess->mockCperOnQueryVal);
}

TEST_F(SysmanProductHelperRasXeTestCri, GivenSysfsReadFailsWhenCallingRasGetCperOnQueryExtThenErrorIsReturned) {
    auto pSysfsAccess = std::make_unique<MockRasSysfsAccess>();
    VariableBackup<L0::Sysman::SysFsAccessInterface *> sysfsBackup(&pLinuxSysmanImp->pSysfsAccess, pSysfsAccess.get());
    pSysfsAccess->mockCperOnQueryReadResult = ZE_RESULT_ERROR_NOT_AVAILABLE;

    ze_bool_t enabled = false;
    EXPECT_EQ(ZE_RESULT_ERROR_NOT_AVAILABLE, SysmanDevice::rasGetCperOnQueryExt(pSysmanDevice->toHandle(), &enabled));
}

} // namespace ult
} // namespace Sysman
} // namespace L0
