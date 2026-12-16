/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/test/common/test_macros/hw_test.h"

#include "level_zero/sysman/test/unit_tests/common/sysman_test_hw_info.h"

#include "gtest/gtest.h"

#include <string>
#include <vector>

namespace L0::Sysman::ult {

template <typename BaseFixture>
class SysmanPlatformParamFixture : public ::testing::WithParamInterface<PRODUCT_FAMILY>, public SysmanProductFixture<BaseFixture> {
  public:
    SysmanPlatformParamFixture() : SysmanProductFixture<BaseFixture>(this->GetParam()) {}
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
