/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include <cstdint>

namespace NEO {
class GfxCoreHelper;

enum class QueuePriority : uint8_t {
    low,
    normal,
    high
};

enum class QueuePriorityLevel : int32_t {};

enum class HwQueuePriority : uint32_t {};

QueuePriorityLevel getHighestQueuePriorityLevel(const GfxCoreHelper &gfxCoreHelper);
QueuePriorityLevel getLowestQueuePriorityLevel(const GfxCoreHelper &gfxCoreHelper);
QueuePriority getQueuePriorityFromLevel(QueuePriorityLevel level);
} // namespace NEO
