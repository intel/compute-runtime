/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/source/gmm_helper/gmm.h"
#include "shared/source/gmm_helper/gmm_resource_usage_type.h"
#include "shared/source/helpers/get_info.h"
#include "shared/source/memory_manager/allocation_properties.h"
#include "shared/source/memory_manager/memory_manager.h"
#include "shared/source/os_interface/linux/file_descriptor.h"

#include "level_zero/api/opencl/extensions/public/cl_gl_private_intel.h"
#include "level_zero/api/opencl/source/cl_device/leo_cl_device.h"
#include "level_zero/api/opencl/source/context/leo_context.h"
#include "level_zero/api/opencl/source/mem_obj/leo_buffer.h"
#include "level_zero/api/opencl/source/mem_obj/leo_mem_obj.h"
#include "level_zero/api/opencl/source/sharings/gl/leo_gl_buffer.h"
#include "level_zero/api/opencl/source/sharings/gl/linux/leo_gl_sharing_linux.h"

namespace NEO {
namespace LEO {

Buffer *GlBuffer::createSharedGlBuffer(Context *context, cl_mem_flags flags, unsigned int bufferId, cl_int *errcodeRet) {
    ErrorCodeHelper errorCode(errcodeRet, CL_SUCCESS);

    mesa_glinterop_export_in objIn = {};
    mesa_glinterop_export_out objOut = {};

    objIn.version = 2;
    objIn.target = GL_ARRAY_BUFFER;
    objIn.obj = bufferId;

    if (!GLSharingFunctionsLinux::getGlInteropAccess(flags, objIn.access)) {
        errorCode.set(CL_INVALID_VALUE);
        return nullptr;
    }

    auto sharingFunctions = context->getSharing<GLSharingFunctionsLinux>();
    int retValue = 0;
    if (!sharingFunctions->flushAndExportObject(objIn, objOut, retValue)) {
        switch (retValue) {
        case MESA_GLINTEROP_INVALID_DISPLAY:
        case MESA_GLINTEROP_INVALID_CONTEXT:
            errorCode.set(CL_INVALID_CONTEXT);
            break;
        case MESA_GLINTEROP_INVALID_OBJECT:
            errorCode.set(CL_INVALID_GL_OBJECT);
            break;
        case MESA_GLINTEROP_OUT_OF_HOST_MEMORY:
            errorCode.set(CL_OUT_OF_HOST_MEMORY);
            break;
        case MESA_GLINTEROP_OUT_OF_RESOURCES:
        default:
            errorCode.set(CL_OUT_OF_RESOURCES);
            break;
        }

        return nullptr;
    }

    FileDescriptor exportedFd{objOut.dmabuf_fd};
    CL_GL_BUFFER_INFO bufferInfo = {};
    bufferInfo.bufferName = bufferId;
    bufferInfo.globalShareHandle = static_cast<unsigned int>(objOut.dmabuf_fd);
    bufferInfo.bufferSize = static_cast<GLint>(objOut.buf_size);
    bufferInfo.bufferOffset = static_cast<GLint>(objOut.buf_offset);

    auto buffer = GlBuffer::createBuffer(context, flags, sharingFunctions, bufferId, bufferInfo, errcodeRet);
    const bool bufferOwnsExportedFd = buffer != nullptr &&
                                      buffer->getGraphicsAllocation(context->getClDevice()->getRootDeviceIndex())->peekSharedHandle() == bufferInfo.globalShareHandle;
    if (bufferOwnsExportedFd) {
        exportedFd.release();
    }
    return buffer;
}

GlBuffer::~GlBuffer() = default;

void GlBuffer::synchronizeObject(UpdateData &updateData) {
    /* Prepare flush request */
    mesa_glinterop_export_in objIn = {};
    objIn.version = 2;
    objIn.target = GL_ARRAY_BUFFER;
    objIn.obj = this->clGlObjectId;

    const bool success = static_cast<GLSharingFunctionsLinux *>(this->sharingFunctions)->flushObject(objIn);
    updateData.synchronizationStatus = success ? SynchronizeStatus::ACQUIRE_SUCCESFUL : SynchronizeStatus::SYNCHRONIZE_ERROR;
}

GraphicsAllocation *GlBuffer::importGraphicsAllocation(Context &context, const CL_GL_BUFFER_INFO &bufferInfo) {
    auto &device = context.getClDevice()->getDevice();
    AllocationProperties properties = {context.getClDevice()->getRootDeviceIndex(),
                                       false,
                                       0u,
                                       AllocationType::sharedBuffer,
                                       false,
                                       device.getDeviceBitfield()};
    MemoryManager::OsHandleData osHandleData{bufferInfo.globalShareHandle};
    auto graphicsAllocation = device.getMemoryManager()->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, false, nullptr);
    if (!graphicsAllocation) {
        return nullptr;
    }

    auto gmmHelper = device.getRootDeviceEnvironment().getGmmHelper();
    if (bufferInfo.pGmmResInfo) {
        GlBuffer::setGmmFromExternalResource(*graphicsAllocation, *gmmHelper, bufferInfo.pGmmResInfo);
    } else {
        StorageInfo storageInfo = {};
        GmmRequirements gmmRequirements{};

        constexpr size_t gmmAlignment = 1u;
        graphicsAllocation->setDefaultGmm(std::make_unique<Gmm>(gmmHelper, nullptr, bufferInfo.bufferSize, gmmAlignment, GmmResourceUsageType::unknown, storageInfo, gmmRequirements));
    }
    return graphicsAllocation;
}

void GlBuffer::releaseResource(MemObj *memObject, uint32_t rootDeviceIndex) {
    auto memoryManager = memObject->getContext()->getClDevice()->getDevice().getMemoryManager();
    memoryManager->closeSharedHandle(memObject->getGraphicsAllocation(rootDeviceIndex));
}

} // namespace LEO
} // namespace NEO
