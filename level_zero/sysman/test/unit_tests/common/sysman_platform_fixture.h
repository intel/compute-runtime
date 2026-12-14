/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/source/helpers/hw_info.h"
#include "shared/test/common/helpers/default_hw_info.h"

#include "gtest/gtest.h"

namespace L0::Sysman::ult {

template <typename BaseFixture, PRODUCT_FAMILY fixtureProduct>
class SysmanPlatformFixture : public BaseFixture {
  public:
    void SetUp() override {
        if (NEO::defaultHwInfo->platform.eProductFamily != fixtureProduct) {
            GTEST_SKIP();
        }
        this->productMatched = true;
        BaseFixture::SetUp();
    }

    void TearDown() override {
        if (this->productMatched) {
            BaseFixture::TearDown();
        }
    }

  private:
    bool productMatched = false;
};

} // namespace L0::Sysman::ult
