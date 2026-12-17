/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include <cstdint>

namespace PageTableEntry {
inline constexpr uint32_t presentBit = 0;
inline constexpr uint32_t writableBit = 1;
inline constexpr uint32_t userSupervisorBit = 2;
inline constexpr uint32_t localMemoryBit = 11;
} // namespace PageTableEntry
