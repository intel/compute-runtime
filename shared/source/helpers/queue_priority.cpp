/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/helpers/queue_priority.h"

#include "shared/source/helpers/basic_math.h"
#include "shared/source/helpers/gfx_core_helper.h"

namespace NEO {

QueuePriorityLevel getHighestQueuePriorityLevel(const GfxCoreHelper &gfxCoreHelper) {
    auto numLevels = gfxCoreHelper.getQueuePriorityLevels();
    if (numLevels == 1) {
        return QueuePriorityLevel{0};
    }
    return QueuePriorityLevel{-static_cast<int32_t>(numLevels / 2)};
}

QueuePriorityLevel getLowestQueuePriorityLevel(const GfxCoreHelper &gfxCoreHelper) {
    auto numLevels = gfxCoreHelper.getQueuePriorityLevels();
    if (numLevels == 1) {
        return QueuePriorityLevel{0};
    }
    return QueuePriorityLevel{static_cast<int32_t>(Math::divideAndRoundUp(numLevels, 2)) - 1};
}

QueuePriority getQueuePriorityFromLevel(QueuePriorityLevel level) {
    return static_cast<int32_t>(level) < 0 ? QueuePriority::high : QueuePriority::normal;
}

} // namespace NEO
