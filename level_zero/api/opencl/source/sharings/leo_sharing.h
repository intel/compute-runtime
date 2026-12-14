/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/source/os_interface/os_handle.h"

#include <level_zero/ze_api.h>

#include "CL/cl.h"

#include <cstddef>
#include <cstdint>

namespace NEO {
namespace LEO {

class Context;
class Image;
class MemObj;

ze_external_memory_import_fd_t createOpaqueFdImportDesc(int fd);
ze_external_memory_import_win32_handle_t createWin32HandleImportDesc(void *sharedHandle);
ze_result_t createSharedImage(Context *context, ze_image_desc_t &imageDesc, const cl_image_format &imageFormat,
                              ze_image_handle_t baseImageHandle, ze_image_handle_t &imageHandle);
Image *createSharedImageObject(Context *context, cl_mem_flags flags, ze_image_handle_t imageHandle, ze_image_handle_t baseImageHandle,
                               const cl_image_format &imageFormat);

enum SynchronizeStatus {
    SHARED_OBJECT_NOT_CHANGED,
    SHARED_OBJECT_REQUIRES_UPDATE,
    ACQUIRE_SUCCESFUL,
    SYNCHRONIZE_ERROR
};

struct UpdateData {
    explicit UpdateData(uint32_t inRootDeviceIndex) : rootDeviceIndex(inRootDeviceIndex) {}
    const uint32_t rootDeviceIndex;
    SynchronizeStatus synchronizationStatus = SHARED_OBJECT_NOT_CHANGED;
    osHandle sharedHandle = 0;
    MemObj *memObject = nullptr;
    void *updateData = nullptr;
};

class SharingFunctions {
  public:
    virtual ~SharingFunctions() = default;
};

class SharingHandler {
  public:
    int acquire(MemObj *memObj, uint32_t rootDeviceIndex);
    void release(MemObj *memObject, uint32_t rootDeviceIndex);
    virtual ~SharingHandler() = default;

    virtual void getMemObjectInfo(size_t &paramValueSize, void *&paramValue) {}
    virtual void releaseReusedGraphicsAllocation() {}

  protected:
    virtual int synchronizeHandler(UpdateData &updateData);
    virtual int validateUpdateData(UpdateData &updateData);
    virtual void synchronizeObject(UpdateData &updateData) { updateData.synchronizationStatus = SYNCHRONIZE_ERROR; }
    virtual void resolveGraphicsAllocationChange(osHandle currentSharedHandle, UpdateData *updateData) {}
    virtual void releaseResource(MemObj *memObject, uint32_t rootDeviceIndex) {}
    uint32_t acquireCount = 0u;
};

} // namespace LEO
} // namespace NEO
