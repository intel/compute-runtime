/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/api/opencl/source/sharings/unified/leo_unified_sharing.h"

#include "shared/source/memory_manager/graphics_allocation.h"

#include "level_zero/api/opencl/source/sharings/leo_sharing_factory.h"

#include <cstdint>

namespace NEO {
namespace LEO {

const uint32_t UnifiedSharingFunctions::sharingId = SharingType::UNIFIED_SHARING;

ExternalMemoryImportDesc UnifiedSharing::createExternalMemoryImportDesc(const UnifiedSharingMemoryDescription &description) {
    ExternalMemoryImportDesc importDesc{};
    if (description.type == UnifiedSharingHandleType::linuxFd) {
        importDesc.linuxImport = createOpaqueFdImportDesc(toOsHandle(description.handle));
    } else {
        importDesc.windowsImport = createWin32HandleImportDesc(description.handle);
    }
    return importDesc;
}

void UnifiedSharing::synchronizeObject(UpdateData &updateData) {
    updateData.synchronizationStatus = SynchronizeStatus::ACQUIRE_SUCCESFUL;
}

} // namespace LEO
} // namespace NEO
