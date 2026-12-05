/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/os_interface/windows/sys_calls.h"

#include "opencl/source/helpers/external_memory_export.h"

namespace NEO {
namespace ExternalMemoryExport {

bool duplicateHandle(uint64_t handle, uint64_t &duplicate) {
    HANDLE process = GetCurrentProcess();
    HANDLE duplicated = nullptr;
    if (!SysCalls::duplicateHandle(process, reinterpret_cast<HANDLE>(handle), process, &duplicated, 0, FALSE, DUPLICATE_SAME_ACCESS)) {
        return false;
    }
    duplicate = reinterpret_cast<uint64_t>(duplicated);
    return true;
}

void releaseInternalHandle(MemoryManager &, GraphicsAllocation &) {
}

} // namespace ExternalMemoryExport
} // namespace NEO
