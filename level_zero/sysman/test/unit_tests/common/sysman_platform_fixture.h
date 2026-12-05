/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "level_zero/sysman/test/unit_tests/common/sysman_test_hw_info.h"

namespace L0::Sysman::ult {

template <typename BaseFixture, PRODUCT_FAMILY fixtureProduct>
class SysmanPlatformFixture : public SysmanProductFixture<BaseFixture> {
  public:
    SysmanPlatformFixture() : SysmanProductFixture<BaseFixture>(fixtureProduct) {}
};

} // namespace L0::Sysman::ult
