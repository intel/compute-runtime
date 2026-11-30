/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/helpers/simd_helper.h"
#include "shared/test/common/test_macros/hw_test.h"

using namespace NEO;

using TestSimdConfigSet = ::testing::Test;

HWTEST_F(TestSimdConfigSet, GivenSimdSizeWhenGetSimdConfigCalledThenWalkerSimdSizeOfThatSimdReturned) {
    using DefaultWalkerType = typename FamilyType::DefaultWalkerType;

    if constexpr (requires { DefaultWalkerType::SIMD_SIZE_SIMT32; }) {
        EXPECT_EQ(DefaultWalkerType::SIMD_SIZE_SIMT32, getSimdConfig<DefaultWalkerType>(32u));
        EXPECT_EQ(DefaultWalkerType::SIMD_SIZE_SIMT32, getSimdConfig<DefaultWalkerType>(1u));
    } else if constexpr (requires { DefaultWalkerType::SIMD_SIZE_SIMD32; }) {
        EXPECT_EQ(DefaultWalkerType::SIMD_SIZE_SIMD32, getSimdConfig<DefaultWalkerType>(32u));
        EXPECT_EQ(DefaultWalkerType::SIMD_SIZE_SIMD32, getSimdConfig<DefaultWalkerType>(1u));
    } else {
        static_assert(sizeof(DefaultWalkerType) == 0, "walker has no SIMD32 size");
    }

    if constexpr (requires { DefaultWalkerType::SIMD_SIZE_SIMT16; }) {
        EXPECT_EQ(DefaultWalkerType::SIMD_SIZE_SIMT16, getSimdConfig<DefaultWalkerType>(16u));
    }

    if constexpr (requires { DefaultWalkerType::SIMD_SIZE_SIMD16; }) {
        EXPECT_EQ(DefaultWalkerType::SIMD_SIZE_SIMD16, getSimdConfig<DefaultWalkerType>(16u));
    }

    if constexpr (requires { DefaultWalkerType::SIMD_SIZE_SIMD8; }) {
        EXPECT_EQ(DefaultWalkerType::SIMD_SIZE_SIMD8, getSimdConfig<DefaultWalkerType>(8u));
    }
}
