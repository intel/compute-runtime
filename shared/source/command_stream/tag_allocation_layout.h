/*
 * Copyright (C) 2022-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/source/helpers/constants.h"

namespace NEO {

namespace TagAllocationLayout {

inline constexpr uint64_t additionalSynchronizationOffset = sizeof(uint64_t);
inline constexpr uint64_t debugPauseStateAddressOffset = MemoryConstants::kiloByte;
inline constexpr uint64_t ucTagAddressOffset = MemoryConstants::kiloByte + MemoryConstants::cacheLineSize256B;
inline constexpr uint64_t completionFenceOffset = 2 * MemoryConstants::kiloByte;
inline constexpr uint64_t barrierCountOffset = 3 * MemoryConstants::kiloByte;
inline constexpr uint64_t ringBufferCompletionOffset = 3 * MemoryConstants::kiloByte + MemoryConstants::cacheLineSize256B;

} // namespace TagAllocationLayout
} // namespace NEO
