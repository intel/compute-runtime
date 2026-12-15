/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/api/opencl/source/sharings/leo_sharing.h"

#include "shared/source/memory_manager/graphics_allocation.h"

#include "level_zero/api/opencl/source/cl_device/leo_cl_device.h"
#include "level_zero/api/opencl/source/context/leo_context.h"
#include "level_zero/api/opencl/source/helpers/leo_cl_memory_properties_helpers.h"
#include "level_zero/api/opencl/source/l0_dispatch/leo_l0_dispatch.h"
#include "level_zero/api/opencl/source/mem_obj/leo_image.h"
#include "level_zero/api/opencl/source/mem_obj/leo_mem_obj.h"

#include "CL/cl.h"

namespace NEO {
namespace LEO {

ze_external_memory_import_fd_t createOpaqueFdImportDesc(int fd) {
    ze_external_memory_import_fd_t importDesc{ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMPORT_FD};
    importDesc.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_OPAQUE_FD;
    importDesc.fd = fd;
    return importDesc;
}

ze_external_memory_import_win32_handle_t createWin32HandleImportDesc(void *sharedHandle) {
    ze_external_memory_import_win32_handle_t importDesc{ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMPORT_WIN32};
    importDesc.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_OPAQUE_WIN32;
    importDesc.handle = sharedHandle;
    return importDesc;
}

Image *createSharedImage(Context *context, cl_mem_flags flags, ze_image_desc_t &imageDesc, const cl_image_format &imageFormat,
                         ze_image_handle_t baseImageHandle, ze_result_t &result) {
    Image::clToL0ImageFormat(imageDesc.format, imageFormat.image_channel_order, imageFormat.image_channel_data_type);

    ze_srgb_ext_desc_t srgbExtDesc{ZE_STRUCTURE_TYPE_SRGB_EXT_DESC, imageDesc.pNext, Image::isSRGB(imageFormat.image_channel_order)};
    imageDesc.pNext = &srgbExtDesc;

    auto l0Context = context->getL0ContextHandle();
    auto l0Device = context->getClDevice()->getL0Handle();
    ze_image_handle_t imageHandle{};
    result = baseImageHandle ? zeImageViewCreateExp(l0Context, l0Device, &imageDesc, baseImageHandle, &imageHandle)
                             : zeImageCreate(l0Context, l0Device, &imageDesc, &imageHandle);
    imageDesc.pNext = srgbExtDesc.pNext;
    if (result != ZE_RESULT_SUCCESS) {
        if (baseImageHandle != nullptr) {
            zeImageDestroy(baseImageHandle);
        }
        return nullptr;
    }
    return createSharedImageObject(context, flags, imageHandle, baseImageHandle, imageFormat);
}

Image *createSharedImageObject(Context *context, cl_mem_flags flags, ze_image_handle_t imageHandle, ze_image_handle_t baseImageHandle,
                               const cl_image_format &imageFormat) {
    auto memoryProperties = ClMemoryPropertiesHelper::createMemoryProperties(flags, 0, 0, &context->getClDevice()->getDevice());
    return new Image(context, memoryProperties, flags, imageHandle, nullptr, baseImageHandle, false, imageFormat, nullptr);
}

int SharingHandler::acquire(MemObj *memObj, uint32_t rootDeviceIndex) {
    if (this->acquireCount == 0) {
        const auto currentSharedHandle = memObj->getGraphicsAllocation(rootDeviceIndex)->peekSharedHandle();
        UpdateData updateData{rootDeviceIndex};
        updateData.sharedHandle = currentSharedHandle;
        updateData.memObject = memObj;
        const int result = this->synchronizeHandler(updateData);
        this->resolveGraphicsAllocationChange(currentSharedHandle, &updateData);
        if (result != CL_SUCCESS) {
            return result;
        }
        if (updateData.synchronizationStatus != SynchronizeStatus::ACQUIRE_SUCCESFUL) {
            return CL_OUT_OF_RESOURCES;
        }

        DEBUG_BREAK_IF(memObj->getGraphicsAllocation(rootDeviceIndex)->peekSharedHandle() != updateData.sharedHandle);
    }
    this->acquireCount++;
    return CL_SUCCESS;
}

int SharingHandler::synchronizeHandler(UpdateData &updateData) {
    const auto result = this->validateUpdateData(updateData);
    if (result == CL_SUCCESS) {
        this->synchronizeObject(updateData);
    }
    return result;
}

int SharingHandler::validateUpdateData(UpdateData &updateData) {
    return CL_SUCCESS;
}

void SharingHandler::release(MemObj *memObject, uint32_t rootDeviceIndex) {
    DEBUG_BREAK_IF(this->acquireCount == 0);
    this->acquireCount--;
    if (this->acquireCount == 0) {
        this->releaseResource(memObject, rootDeviceIndex);
    }
}

} // namespace LEO
} // namespace NEO
