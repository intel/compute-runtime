/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/source/helpers/get_info.h"
#include "shared/source/memory_manager/allocation_properties.h"
#include "shared/source/memory_manager/memory_manager.h"

#include "level_zero/api/opencl/extensions/public/cl_gl_private_intel.h"
#include "level_zero/api/opencl/source/cl_device/leo_cl_device.h"
#include "level_zero/api/opencl/source/context/leo_context.h"
#include "level_zero/api/opencl/source/mem_obj/leo_buffer.h"
#include "level_zero/api/opencl/source/sharings/gl/leo_gl_buffer.h"
#include "level_zero/api/opencl/source/sharings/gl/windows/leo_gl_sharing_windows.h"

namespace NEO {
namespace LEO {

namespace {

void releaseSharedBuffer(GLSharingFunctions *sharingFunctions, unsigned int bufferName, bool createOrDestroy) {
    CL_GL_BUFFER_INFO bufferInfo = {};
    bufferInfo.bufferName = bufferName;
    bufferInfo.createOrDestroy = createOrDestroy;
    static_cast<GLSharingFunctionsWindows *>(sharingFunctions)->releaseSharedBufferINTEL(&bufferInfo);
}

} // namespace

Buffer *GlBuffer::createSharedGlBuffer(Context *context, cl_mem_flags flags, unsigned int bufferId, cl_int *errcodeRet) {
    ErrorCodeHelper errorCode(errcodeRet, CL_SUCCESS);
    CL_GL_BUFFER_INFO bufferInfo = {};
    bufferInfo.bufferName = bufferId;
    bufferInfo.createOrDestroy = true;

    auto sharingFunctions = context->getSharing<GLSharingFunctionsWindows>();
    if (sharingFunctions->acquireSharedBufferINTEL(&bufferInfo) == GL_FALSE) {
        errorCode.set(CL_INVALID_GL_OBJECT);
        return nullptr;
    }

    return GlBuffer::createBuffer(context, flags, sharingFunctions, bufferId, bufferInfo, errcodeRet);
}

GlBuffer::~GlBuffer() {
    releaseSharedBuffer(this->sharingFunctions, this->clGlObjectId, true);
}

void GlBuffer::synchronizeObject(UpdateData &updateData) {
    auto sharingFunctions = static_cast<GLSharingFunctionsWindows *>(this->sharingFunctions);

    CL_GL_BUFFER_INFO bufferInfo = {};
    bufferInfo.bufferName = this->clGlObjectId;
    sharingFunctions->acquireSharedBufferINTEL(&bufferInfo);

    auto graphicsAllocation = updateData.memObject->getGraphicsAllocation(updateData.rootDeviceIndex);

    updateData.sharedHandle = bufferInfo.globalShareHandle;
    updateData.synchronizationStatus = SynchronizeStatus::ACQUIRE_SUCCESFUL;
    graphicsAllocation->setAllocationOffset(bufferInfo.bufferOffset);
    static_cast<Buffer *>(updateData.memObject)->refreshDeviceAddress(updateData.rootDeviceIndex);

    if (graphicsAllocation->peekSharedHandle() != updateData.sharedHandle) {
        updateData.updateData = new CL_GL_BUFFER_INFO(bufferInfo);
    }
}

GraphicsAllocation *GlBuffer::importGraphicsAllocation(Context &context, const CL_GL_BUFFER_INFO &bufferInfo) {
    auto &device = context.getClDevice()->getDevice();
    AllocationProperties properties = {context.getClDevice()->getRootDeviceIndex(),
                                       false, // allocateMemory
                                       0u,    // size
                                       AllocationType::sharedBuffer,
                                       false, // isMultiStorageAllocation
                                       device.getDeviceBitfield()};
    MemoryManager::OsHandleData osHandleData{bufferInfo.globalShareHandle};
    auto graphicsAllocation = device.getMemoryManager()->createGraphicsAllocationFromSharedHandle(osHandleData, properties, true, false, true, nullptr);
    if (graphicsAllocation && bufferInfo.pGmmResInfo) {
        GlBuffer::setGmmFromExternalResource(*graphicsAllocation, *device.getRootDeviceEnvironment().getGmmHelper(), bufferInfo.pGmmResInfo);
    }
    return graphicsAllocation;
}

void GlBuffer::releaseResource(MemObj *memObject, uint32_t rootDeviceIndex) {
    releaseSharedBuffer(this->sharingFunctions, this->clGlObjectId, false);
}

} // namespace LEO
} // namespace NEO
