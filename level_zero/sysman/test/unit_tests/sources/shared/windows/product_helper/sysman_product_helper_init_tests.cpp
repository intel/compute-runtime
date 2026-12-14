/*
 * Copyright (C) 2024-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/common/test_macros/test.h"

#include "level_zero/sysman/source/shared/windows/product_helper/sysman_product_helper.h"
#include "level_zero/sysman/test/unit_tests/common/sysman_platform_fixture.h"
#include "level_zero/sysman/test/unit_tests/sources/windows/mock_sysman_fixture.h"

namespace L0 {
namespace Sysman {
namespace ult {
using SysmanProductHelperSysmanInitTest = SysmanDeviceFixture;

using SysmanProductHelperSysmanInitTestLnl = SysmanPlatformFixture<SysmanProductHelperSysmanInitTest, IGFX_LUNARLAKE>;

TEST_F(SysmanProductHelperSysmanInitTestLnl, GivenValidProductHelperHandleWhenQueryingForZesInitSupportThenTrueIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    EXPECT_TRUE(pSysmanProductHelper->isZesInitSupported());
}

using SysmanProductHelperSysmanInitTestBmg = SysmanPlatformFixture<SysmanProductHelperSysmanInitTest, IGFX_BMG>;

TEST_F(SysmanProductHelperSysmanInitTestBmg, GivenValidProductHelperHandleWhenQueryingForZesInitSupportThenTrueIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    EXPECT_TRUE(pSysmanProductHelper->isZesInitSupported());
}

using SysmanProductHelperSysmanInitTestPvc = SysmanPlatformFixture<SysmanProductHelperSysmanInitTest, IGFX_PVC>;

TEST_F(SysmanProductHelperSysmanInitTestPvc, GivenValidProductHelperHandleWhenQueryingForZesInitSupportThenFalseIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    EXPECT_FALSE(pSysmanProductHelper->isZesInitSupported());
}

using SysmanProductHelperSysmanInitTestPtl = SysmanPlatformFixture<SysmanProductHelperSysmanInitTest, IGFX_PTL>;

TEST_F(SysmanProductHelperSysmanInitTestPtl, GivenValidProductHelperHandleWhenQueryingForZesInitSupportThenTrueIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    EXPECT_TRUE(pSysmanProductHelper->isZesInitSupported());
}

using SysmanProductHelperSysmanInitTestNvls = SysmanPlatformFixture<SysmanProductHelperSysmanInitTest, IGFX_NVL_XE3G>;

TEST_F(SysmanProductHelperSysmanInitTestNvls, GivenValidProductHelperHandleWhenQueryingForZesInitSupportThenTrueIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    EXPECT_TRUE(pSysmanProductHelper->isZesInitSupported());
}

} // namespace ult
} // namespace Sysman
} // namespace L0
