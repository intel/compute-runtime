/*
 * Copyright (C) 2023-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/common/helpers/default_hw_info.h"

#include "level_zero/sysman/source/shared/linux/product_helper/sysman_product_helper.h"
#include "level_zero/sysman/test/unit_tests/common/sysman_platform_fixture.h"
#include "level_zero/sysman/test/unit_tests/common/sysman_platform_param_fixture.h"
#include "level_zero/sysman/test/unit_tests/sources/linux/mock_sysman_fixture.h"
#include "level_zero/sysman/test/unit_tests/sources/performance/linux/mock_sysfs_performance_prelim.h"

namespace L0 {
namespace Sysman {
namespace ult {

using SysmanProductHelperPerformanceTest = ::testing::Test;

using SysmanProductHelperPerformanceTestAtMostDg2 = SysmanPlatformParamFixture<SysmanProductHelperPerformanceTest>;
SYSMAN_INSTANTIATE_FOR_PRODUCTS(SysmanProductHelperPerformanceTestAtMostDg2, IsAtMostDg2);

TEST_P(SysmanProductHelperPerformanceTestAtMostDg2, GivenMediaPerformanceFactorWhenGettingMediaPerformanceMultiplierForProductsAtMostDg2ThenValidMultiplierIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);

    double performanceFactor = 0;
    double multiplier = 0;
    pSysmanProductHelper->getMediaPerformanceFactorMultiplier(performanceFactor, &multiplier);
    EXPECT_EQ(0, multiplier);

    performanceFactor = 30;
    pSysmanProductHelper->getMediaPerformanceFactorMultiplier(performanceFactor, &multiplier);
    EXPECT_EQ(0.5, multiplier);

    performanceFactor = 50;
    pSysmanProductHelper->getMediaPerformanceFactorMultiplier(performanceFactor, &multiplier);
    EXPECT_EQ(0.5, multiplier);

    performanceFactor = 100;
    pSysmanProductHelper->getMediaPerformanceFactorMultiplier(performanceFactor, &multiplier);
    EXPECT_EQ(1, multiplier);
}

using SysmanProductHelperPerformanceTestPvc = SysmanPlatformFixture<SysmanProductHelperPerformanceTest, IGFX_PVC>;

TEST_F(SysmanProductHelperPerformanceTestPvc, GivenMediaPerformanceFactorWhenGettingMediaPerformanceMultiplierForProductFamilyIsPVCThenValidMultiplierIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);

    double performanceFactor = 0;
    double multiplier = 0;
    pSysmanProductHelper->getMediaPerformanceFactorMultiplier(performanceFactor, &multiplier);
    EXPECT_EQ(0.5, multiplier);

    performanceFactor = 50;
    pSysmanProductHelper->getMediaPerformanceFactorMultiplier(performanceFactor, &multiplier);
    EXPECT_EQ(0.5, multiplier);

    performanceFactor = 100;
    pSysmanProductHelper->getMediaPerformanceFactorMultiplier(performanceFactor, &multiplier);
    EXPECT_EQ(1, multiplier);
}

} // namespace ult
} // namespace Sysman
} // namespace L0
