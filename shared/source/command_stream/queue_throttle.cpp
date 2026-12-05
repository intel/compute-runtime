/*
 * Copyright (C) 2024-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/command_stream/queue_throttle.h"

namespace NEO {
QueueThrottle getSubmissionThrottle(QueueThrottle queueThrottle, uint8_t powerSavingValue) {
    if (powerSavingValue != 0) {
        return QueueThrottle::LOW;
    }
    return queueThrottle;
}

QueueThrottle getThrottleFromPowerSavingUint(uint8_t value) {
    return getSubmissionThrottle(QueueThrottle::MEDIUM, value);
}
} // namespace NEO
