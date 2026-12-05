/*
 * Copyright (C) 2021-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/common/test_macros/test.h"

#include "level_zero/core/source/cache/cache_reservation.h"
#include "level_zero/core/source/device/device.h"
#include "level_zero/core/test/unit_tests/fixtures/device_fixture.h"

namespace L0 {
namespace ult {

using CacheReservationTest = Test<DeviceFixture>;

TEST_F(CacheReservationTest, GivenWindowsDeviceWhenCreatingCacheReservationThenNullptrIsReturned) {
    EXPECT_EQ(nullptr, CacheReservation::create(*device));
}

} // namespace ult
} // namespace L0
