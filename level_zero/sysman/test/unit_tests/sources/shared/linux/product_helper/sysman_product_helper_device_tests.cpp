/*
 * Copyright (C) 2024-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/common/helpers/default_hw_info.h"

#include "level_zero/sysman/source/shared/linux/product_helper/sysman_product_helper.h"
#include "level_zero/sysman/test/unit_tests/common/sysman_platform_fixture.h"
#include "level_zero/sysman/test/unit_tests/common/sysman_platform_param_fixture.h"
#include "level_zero/sysman/test/unit_tests/sources/linux/mock_sysman_fixture.h"

namespace L0 {
namespace Sysman {
namespace ult {

using HasUpstreamPort = IsAnyProducts<IGFX_PVC,
                                      IGFX_BMG,
                                      IGFX_DG1,
                                      IGFX_DG2>;

using SysmanProductHelperDeviceTest = SysmanDeviceFixture;
using SysmanProductHelperDeviceTestHasUpstreamPort = SysmanPlatformParamFixture<SysmanProductHelperDeviceTest>;
SYSMAN_INSTANTIATE_FOR_PRODUCTS(SysmanProductHelperDeviceTestHasUpstreamPort, HasUpstreamPort);

TEST_P(SysmanProductHelperDeviceTestHasUpstreamPort, GivenValidProductHelperHandleWhenQueryingForUpstreamPortConnectivityThenVerifyUpstreamPortIsConnected) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    EXPECT_TRUE(pSysmanProductHelper->isUpstreamPortConnected());
}

using SysmanProductHelperDeviceTestMtl = SysmanPlatformFixture<SysmanProductHelperDeviceTest, IGFX_METEORLAKE>;

TEST_F(SysmanProductHelperDeviceTestMtl, GivenValidProductHelperHandleWhenQueryingForUpstreamPortConnectivityThenVerifyUpstreamPortIsNotConnected) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    EXPECT_FALSE(pSysmanProductHelper->isUpstreamPortConnected());
}

} // namespace ult
} // namespace Sysman
} // namespace L0
