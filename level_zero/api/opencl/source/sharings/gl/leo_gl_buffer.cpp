/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/api/opencl/source/sharings/gl/leo_gl_buffer.h"

#include "shared/source/gmm_helper/client_context/gmm_client_context.h"
#include "shared/source/gmm_helper/gmm.h"
#include "shared/source/gmm_helper/gmm_helper.h"
#include "shared/source/gmm_helper/resource_info.h"
#include "shared/source/helpers/get_info.h"
#include "shared/source/memory_manager/graphics_allocation.h"
#include "shared/source/memory_manager/multi_graphics_allocation.h"

#include "level_zero/api/opencl/extensions/public/cl_gl_private_intel.h"
#include "level_zero/api/opencl/source/context/leo_context.h"
#include "level_zero/api/opencl/source/mem_obj/leo_buffer.h"

#include <algorithm>

namespace NEO {
namespace LEO {

Buffer *GlBuffer::createBuffer(Context *context, cl_mem_flags flags, GLSharingFunctions *sharingFunctions, unsigned int bufferId, CL_GL_BUFFER_INFO &bufferInfo, cl_int *errcodeRet) {
    auto graphicsAllocation = GlBuffer::createGraphicsAllocation(context, bufferId, bufferInfo);
    if (!graphicsAllocation) {
        ErrorCodeHelper errorCode(errcodeRet, CL_INVALID_GL_OBJECT);
        return nullptr;
    }

    auto glHandler = new GlBuffer(sharingFunctions, bufferId);
    MultiGraphicsAllocation multiGraphicsAllocation(graphicsAllocation->getRootDeviceIndex());
    multiGraphicsAllocation.addAllocation(graphicsAllocation);

    return Buffer::createSharedBuffer(context, flags, glHandler, std::move(multiGraphicsAllocation));
}

void GlBuffer::resolveGraphicsAllocationChange(osHandle currentSharedHandle, UpdateData *updateData) {
    if (currentSharedHandle == updateData->sharedHandle) {
        return;
    }

    const auto memObject = static_cast<Buffer *>(updateData->memObject);
    const auto bufferInfo = std::unique_ptr<CL_GL_BUFFER_INFO>(static_cast<CL_GL_BUFFER_INFO *>(updateData->updateData));

    this->popGraphicsAllocationFromReuse(memObject->getGraphicsAllocation(updateData->rootDeviceIndex));

    auto newGraphicsAllocation = createGraphicsAllocation(memObject->getContext(), this->clGlObjectId, *bufferInfo);
    if (newGraphicsAllocation == nullptr) {
        updateData->synchronizationStatus = SynchronizeStatus::SYNCHRONIZE_ERROR;
        memObject->removeGraphicsAllocation(updateData->rootDeviceIndex);
        return;
    }

    updateData->synchronizationStatus = SynchronizeStatus::ACQUIRE_SUCCESFUL;
    memObject->resetGraphicsAllocation(newGraphicsAllocation);
    memObject->getGraphicsAllocation(updateData->rootDeviceIndex)->setAllocationOffset(bufferInfo->bufferOffset);
    memObject->refreshDeviceAddress(updateData->rootDeviceIndex);
}

void GlBuffer::popGraphicsAllocationFromReuse(GraphicsAllocation *graphicsAllocation) {
    std::lock_guard<std::mutex> lock(this->sharingFunctions->mutex);

    auto &graphicsAllocations = this->sharingFunctions->graphicsAllocationsForGlBufferReuse;
    auto foundIter = std::find_if(graphicsAllocations.begin(), graphicsAllocations.end(),
                                  [graphicsAllocation](const auto &entry) { return entry.second == graphicsAllocation; });
    if (foundIter != graphicsAllocations.end()) {
        std::iter_swap(foundIter, graphicsAllocations.end() - 1);
        graphicsAllocations.pop_back();
    }
    graphicsAllocation->decReuseCount();
}

void GlBuffer::releaseReusedGraphicsAllocation() {
    std::lock_guard<std::mutex> lock(this->sharingFunctions->mutex);

    auto &graphicsAllocations = this->sharingFunctions->graphicsAllocationsForGlBufferReuse;
    auto foundIter = std::find_if(graphicsAllocations.begin(), graphicsAllocations.end(),
                                  [this](const auto &entry) { return entry.first == this->clGlObjectId; });
    if (foundIter == graphicsAllocations.end()) {
        return;
    }
    foundIter->second->decReuseCount();
    if (foundIter->second->peekReuseCount() == 0) {
        std::iter_swap(foundIter, graphicsAllocations.end() - 1);
        graphicsAllocations.pop_back();
    }
}

GraphicsAllocation *GlBuffer::createGraphicsAllocation(Context *context, unsigned int bufferId, CL_GL_BUFFER_INFO &bufferInfo) {
    auto sharingFunctions = context->getSharing<GLSharingFunctions>();
    std::lock_guard<std::mutex> lock(sharingFunctions->mutex);

    auto &graphicsAllocations = sharingFunctions->graphicsAllocationsForGlBufferReuse;
    auto foundIter = std::find_if(graphicsAllocations.begin(), graphicsAllocations.end(),
                                  [bufferId](const auto &entry) { return entry.first == bufferId; });
    if (foundIter != graphicsAllocations.end()) {
        foundIter->second->incReuseCount();
        return foundIter->second;
    }

    auto graphicsAllocation = importGraphicsAllocation(*context, bufferInfo);
    if (!graphicsAllocation) {
        return nullptr;
    }
    graphicsAllocation->incReuseCount(); // decremented in releaseReusedGraphicsAllocation() called from MemObj destructor
    graphicsAllocations.emplace_back(bufferId, graphicsAllocation);
    return graphicsAllocation;
}

void GlBuffer::setGmmFromExternalResource(GraphicsAllocation &graphicsAllocation, GmmHelper &gmmHelper, const void *pGmmResInfo) {
    auto gmmResInfo = gmmHelper.getClientContext()->getGmmResInfoFromExternalResourceHandle(pGmmResInfo);
    auto gmmResourceInfo = std::unique_ptr<GmmResourceInfo>(GmmResourceInfo::create(gmmHelper.getClientContext(), gmmResInfo));
    graphicsAllocation.setDefaultGmm(std::make_unique<Gmm>(&gmmHelper, gmmResourceInfo.get()));
}

} // namespace LEO
} // namespace NEO
