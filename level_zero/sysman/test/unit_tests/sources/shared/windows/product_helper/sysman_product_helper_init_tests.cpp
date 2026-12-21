/*
 * Copyright (C) 2024-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/common/test_macros/test.h"

#include "level_zero/sysman/source/shared/windows/product_helper/sysman_product_helper.h"
#include "level_zero/sysman/test/unit_tests/common/sysman_platform_fixture.h"
#include "level_zero/sysman/test/unit_tests/common/sysman_platform_param_fixture.h"
#include "level_zero/sysman/test/unit_tests/sources/windows/mock_sysman_fixture.h"

namespace L0 {
namespace Sysman {
namespace ult {
using SysmanProductHelperSysmanInitTest = SysmanDeviceFixture;

using IsZesInitSupportedProduct = IsAnyProducts<IGFX_LUNARLAKE, IGFX_BMG, IGFX_PTL, IGFX_NVL_XE3G, IGFX_CRI, IGFX_NVL>;
using SysmanProductHelperSysmanInitTestZesInitSupported = SysmanPlatformParamFixture<SysmanProductHelperSysmanInitTest>;
SYSMAN_INSTANTIATE_FOR_PRODUCTS(SysmanProductHelperSysmanInitTestZesInitSupported, IsZesInitSupportedProduct);

TEST_P(SysmanProductHelperSysmanInitTestZesInitSupported, GivenValidProductHelperHandleWhenQueryingForZesInitSupportThenTrueIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    EXPECT_TRUE(pSysmanProductHelper->isZesInitSupported());
}

using SysmanProductHelperSysmanInitTestPvc = SysmanPlatformFixture<SysmanProductHelperSysmanInitTest, IGFX_PVC>;

TEST_F(SysmanProductHelperSysmanInitTestPvc, GivenValidProductHelperHandleWhenQueryingForZesInitSupportThenFalseIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    EXPECT_FALSE(pSysmanProductHelper->isZesInitSupported());
}

} // namespace ult
} // namespace Sysman
} // namespace L0
