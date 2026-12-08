/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include <cstdint>

namespace NEO {
class GraphicsAllocation;
class MemoryManager;

namespace ExternalMemoryExport {
bool duplicateHandle(uint64_t handle, uint64_t &duplicate);
void releaseInternalHandle(MemoryManager &memoryManager, GraphicsAllocation &allocation);
} // namespace ExternalMemoryExport
} // namespace NEO
