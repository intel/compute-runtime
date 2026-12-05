/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include <cstdint>

namespace NEO {
enum QueueThrottle : uint32_t {
    LOW,
    MEDIUM,
    HIGH
};

QueueThrottle getThrottleFromPowerSavingUint(uint8_t value);
QueueThrottle getSubmissionThrottle(QueueThrottle queueThrottle, uint8_t powerSavingValue);
} // namespace NEO
