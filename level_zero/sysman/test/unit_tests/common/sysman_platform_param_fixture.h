/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/source/helpers/hw_info.h"
#include "shared/test/common/helpers/default_hw_info.h"
#include "shared/test/common/test_macros/hw_test.h"

#include "gtest/gtest.h"

#include <string>
#include <vector>

namespace L0::Sysman::ult {

template <typename BaseFixture>
class SysmanPlatformParamFixture : public BaseFixture, public ::testing::WithParamInterface<PRODUCT_FAMILY> {
  public:
    void SetUp() override {
        if (NEO::defaultHwInfo->platform.eProductFamily != this->GetParam()) {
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

template <typename MatcherType>
std::vector<PRODUCT_FAMILY> sysmanTestProducts() {
    std::vector<PRODUCT_FAMILY> products;
    for (const auto product : supportedProductFamilies) {
        if (checkProductMatch<MatcherType, supportedProductFamilies.size() - 1u>(product)) {
            products.push_back(product);
        }
    }
    return products;
}

inline std::string sysmanTestProductName(const ::testing::TestParamInfo<PRODUCT_FAMILY> &info) {
    return NEO::hardwarePrefix[info.param];
}

} // namespace L0::Sysman::ult

#define SYSMAN_INSTANTIATE_FOR_PRODUCTS(fixture, matcher)                                                              \
    INSTANTIATE_TEST_SUITE_P(Products, fixture, ::testing::ValuesIn(::L0::Sysman::ult::sysmanTestProducts<matcher>()), \
                             ::L0::Sysman::ult::sysmanTestProductName);                                                \
    GTEST_ALLOW_UNINSTANTIATED_PARAMETERIZED_TEST(fixture)
