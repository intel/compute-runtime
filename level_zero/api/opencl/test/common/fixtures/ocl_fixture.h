/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "level_zero/api/opencl/source/platform/leo_platform.h"
#include "level_zero/core/source/driver/driver_handle.h"
#include "level_zero/core/test/unit_tests/fixtures/device_fixture.h"

namespace NEO {
namespace LEO {
namespace ult {

inline constexpr cl_queue_properties profilingQueueProperties[] = {CL_QUEUE_PROPERTIES, CL_QUEUE_PROFILING_ENABLE, 0};

template <typename BaseFixture>
struct ProfilingQueueFixtureT : public BaseFixture {
    ProfilingQueueFixtureT() {
        this->queueProperties = profilingQueueProperties;
    }
};

inline constexpr cl_queue_properties outOfOrderQueueProperties[] = {CL_QUEUE_PROPERTIES, CL_QUEUE_OUT_OF_ORDER_EXEC_MODE_ENABLE, 0};

template <typename BaseFixture>
struct OutOfOrderQueueFixtureT : public BaseFixture {
    OutOfOrderQueueFixtureT() {
        this->queueProperties = outOfOrderQueueProperties;
    }
};

struct OclFixture : public L0::ult::DeviceFixture {
    void setUp();
    void tearDown();

    Platform *platform = nullptr;
};

} // namespace ult
} // namespace LEO
} // namespace NEO
