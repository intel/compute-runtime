/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "level_zero/api/opencl/source/sharings/leo_sharing.h"
#include "level_zero/api/opencl/source/sharings/unified/leo_unified_sharing_types.h"
#include <level_zero/ze_api.h>

#include "CL/cl.h"

namespace NEO {
namespace LEO {

class UnifiedSharingFunctions : public SharingFunctions {
  public:
    static const uint32_t sharingId;
};

union ExternalMemoryImportDesc {
    ze_external_memory_import_fd_t linuxImport;
    ze_external_memory_import_win32_handle_t windowsImport;
};

class UnifiedSharing : public SharingHandler {
  public:
    explicit UnifiedSharing(UnifiedSharingHandleType memoryType) : memoryType(memoryType) {}

    UnifiedSharingHandleType getExternalMemoryType() const { return this->memoryType; }

    static ExternalMemoryImportDesc createExternalMemoryImportDesc(const UnifiedSharingMemoryDescription &description);

  protected:
    void synchronizeObject(UpdateData &updateData) override;

  private:
    UnifiedSharingHandleType memoryType;
};

} // namespace LEO
} // namespace NEO
