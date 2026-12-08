/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/memory_manager/graphics_allocation.h"
#include "shared/source/memory_manager/memory_manager.h"
#include "shared/source/os_interface/linux/sys_calls.h"

#include "opencl/source/helpers/external_memory_export.h"

namespace NEO {
namespace ExternalMemoryExport {

bool duplicateHandle(uint64_t handle, uint64_t &duplicate) {
    const int fd = SysCalls::dup(static_cast<int>(handle));
    if (fd < 0) {
        return false;
    }
    duplicate = static_cast<uint64_t>(fd);
    return true;
}

void releaseInternalHandle(MemoryManager &memoryManager, GraphicsAllocation &allocation) {
    uint64_t handle = 0u;
    if (allocation.peekInternalHandle(&memoryManager, handle, nullptr) == 0) {
        memoryManager.closeInternalHandle(handle, 0u, &allocation);
    }
}

} // namespace ExternalMemoryExport
} // namespace NEO
