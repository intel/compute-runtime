/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/api/opencl/source/sharings/unified/leo_unified_buffer.h"

#include "shared/source/helpers/get_info.h"

#include "level_zero/api/opencl/source/cl_device/leo_cl_device.h"
#include "level_zero/api/opencl/source/context/leo_context.h"
#include "level_zero/api/opencl/source/helpers/leo_cl_memory_properties_helpers.h"
#include "level_zero/api/opencl/source/l0_dispatch/leo_l0_dispatch.h"
#include "level_zero/api/opencl/source/mem_obj/leo_buffer.h"

namespace NEO {
namespace LEO {

Buffer *UnifiedBuffer::importExternalMemoryBuffer(Context *context, MemoryProperties memoryProperties, cl_mem_flags flags, const UnifiedSharingMemoryDescription &extMem,
                                                  ClDevice *importDevice, cl_int *errcodeRet) {
    auto importDesc = createExternalMemoryImportDesc(extMem);

    ze_device_mem_alloc_desc_t deviceAllocDesc{ZE_STRUCTURE_TYPE_DEVICE_MEM_ALLOC_DESC};
    deviceAllocDesc.pNext = &importDesc;

    void *usmPtr = nullptr;
    ErrorCodeHelper err(errcodeRet, CL_SUCCESS);
    auto ret = zeMemAllocDevice(context->getL0ContextHandle(), &deviceAllocDesc, extMem.size, 0, importDevice->getL0Handle(), &usmPtr);
    if (ret != ZE_RESULT_SUCCESS) {
        err.set(CL_INVALID_MEM_OBJECT);
        return nullptr;
    }

    memoryProperties.pDevice = &importDevice->getDevice();
    return new Buffer(context, memoryProperties, flags, usmPtr, nullptr, extMem.size, false);
}

Buffer *UnifiedBuffer::createSharedUnifiedBuffer(Context *context, cl_mem_flags flags, const UnifiedSharingMemoryDescription &extMem, cl_int *errcodeRet) {
    auto memoryProperties = ClMemoryPropertiesHelper::createMemoryProperties(flags, 0, 0, &context->getClDevice()->getDevice());
    auto buffer = importExternalMemoryBuffer(context, memoryProperties, flags, extMem, context->getClDevice(), errcodeRet);
    if (buffer == nullptr) {
        return nullptr;
    }

    buffer->setSharingHandler(new UnifiedBuffer(extMem.type));

    return buffer;
}

ClDevice *UnifiedBuffer::selectExternalMemoryImportDevice(Context *context, const MemoryProperties &memoryProperties) {
    if (!memoryProperties.associatedDevices.empty()) {
        for (auto clDevice : context->getClDevices()) {
            if (&clDevice->getDevice() == memoryProperties.associatedDevices[0]) {
                return clDevice;
            }
        }
    }
    return context->getClDevice();
}

} // namespace LEO
} // namespace NEO
