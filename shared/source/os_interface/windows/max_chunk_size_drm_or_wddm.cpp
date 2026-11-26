/*
 * Copyright (C) 2021-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/os_interface/windows/wddm_memory_manager.h"

namespace NEO {

const GfxMemoryAllocationMethod preferredAllocationMethod = GfxMemoryAllocationMethod::allocateByKmd;

size_t WddmMemoryManager::getHugeGfxMemoryChunkSize(GfxMemoryAllocationMethod allocationMethod, bool useLocalMemoryChunkSize) const {
    if (NEO::debugManager.flags.ForceWddmHugeChunkSizeMB.get() != -1) {
        return NEO::debugManager.flags.ForceWddmHugeChunkSizeMB.get() * MemoryConstants::megaByte;
    }
    if (useLocalMemoryChunkSize) {
        return 256 * MemoryConstants::megaByte;
    }
    if (GfxMemoryAllocationMethod::allocateByKmd == allocationMethod) {
        return 4 * MemoryConstants::gigaByte - MemoryConstants::pageSize64k;
    } else {
        return 31 * MemoryConstants::megaByte;
    }
}

} // namespace NEO
