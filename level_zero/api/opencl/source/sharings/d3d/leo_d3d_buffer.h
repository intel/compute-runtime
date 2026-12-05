/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/source/helpers/get_info.h"

#include "level_zero/api/opencl/source/cl_device/leo_cl_device.h"
#include "level_zero/api/opencl/source/helpers/l0_to_cl_return_types_mapper.h"
#include "level_zero/api/opencl/source/helpers/leo_cl_memory_properties_helpers.h"
#include "level_zero/api/opencl/source/l0_dispatch/leo_l0_dispatch.h"
#include "level_zero/api/opencl/source/mem_obj/leo_buffer.h"
#include "level_zero/api/opencl/source/sharings/d3d/leo_d3d_sharing.h"

namespace NEO {
namespace LEO {

class Buffer;
class Context;

template <typename D3D>
class D3DBuffer : public D3DSharing<D3D> {
    using D3DBufferObj = typename D3D::D3DBufferObj;
    using D3DBufferDesc = typename D3D::D3DBufferDesc;

  public:
    static Buffer *create(Context *context, D3DBufferObj *d3dBuffer, cl_mem_flags flags, cl_int *retCode) {
        ErrorCodeHelper err(retCode, CL_SUCCESS);
        auto sharingFcns = context->getSharing<D3DSharingFunctions<D3D>>();

        D3DBufferDesc bufferDesc = {};
        sharingFcns->getBufferDesc(&bufferDesc, d3dBuffer);

        const bool sharedResource = bufferDesc.MiscFlags & D3DResourceFlags::MISC_SHARED;
        D3DBufferObj *bufferStaging = nullptr;
        if (sharedResource) {
            bufferStaging = d3dBuffer;
        } else {
            sharingFcns->createBuffer(&bufferStaging, bufferDesc.ByteWidth);
        }

        void *sharedHandle = nullptr;
        sharingFcns->getSharedHandle(bufferStaging, &sharedHandle);

        auto windowsImport = createWin32HandleImportDesc(sharedHandle);
        ze_device_mem_alloc_desc_t deviceAllocDesc{ZE_STRUCTURE_TYPE_DEVICE_MEM_ALLOC_DESC};
        deviceAllocDesc.pNext = &windowsImport;

        auto clDevice = context->getClDevice();
        void *usmPtr = nullptr;
        const auto result = zeMemAllocDevice(context->getL0ContextHandle(), &deviceAllocDesc, bufferDesc.ByteWidth, 0, clDevice->getL0Handle(), &usmPtr);
        if (result != ZE_RESULT_SUCCESS) {
            if (!sharedResource) {
                sharingFcns->release(bufferStaging);
            }
            err.set(L0ToClResultMapper(result));
            return nullptr;
        }

        auto memoryProperties = ClMemoryPropertiesHelper::createMemoryProperties(flags, 0, 0, &clDevice->getDevice());
        auto buffer = new Buffer(context, memoryProperties, flags, usmPtr, nullptr, bufferDesc.ByteWidth, false);
        buffer->setSharingHandler(new D3DBuffer<D3D>(context, d3dBuffer, bufferStaging, sharedResource));
        return buffer;
    }
    ~D3DBuffer() override = default;

  protected:
    D3DBuffer(Context *context, D3DBufferObj *d3dBuffer, D3DBufferObj *bufferStaging, bool sharedResource)
        : D3DSharing<D3D>(context, d3dBuffer, bufferStaging, 0, sharedResource) {}
};

} // namespace LEO
} // namespace NEO
