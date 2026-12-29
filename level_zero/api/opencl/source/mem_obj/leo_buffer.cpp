/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/api/opencl/source/mem_obj/leo_buffer.h"

#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/helpers/aligned_memory.h"
#include "shared/source/helpers/cache_policy.h"
#include "shared/source/helpers/memory_properties_helpers.h"
#include "shared/source/helpers/ptr_math.h"
#include "shared/source/memory_manager/allocation_properties.h"
#include "shared/source/memory_manager/memory_manager.h"
#include "shared/source/memory_manager/unified_memory_manager.h"

#include "level_zero/api/opencl/source/context/leo_context.h"
#include "level_zero/api/opencl/source/helpers/leo_cl_memory_properties_helpers.h"
#include "level_zero/api/opencl/source/helpers/leo_info_writer.h"
#include "level_zero/core/source/context/context.h"
#include "level_zero/core/source/driver/driver_handle.h"

namespace NEO {
namespace LEO {

void Buffer::registerSvmAllocation(SVMAllocsManager *svmAllocsManager, SvmAllocationData &allocData) {
    allocData.setAllocId(++svmAllocsManager->allocationsCounter);
    svmAllocsManager->insertSVMAlloc(allocData);
}

void Buffer::checkUsageAndReleaseOldAllocation(uint32_t rootDeviceIndex) {
    auto graphicsAllocation = getGraphicsAllocation(rootDeviceIndex);
    if (graphicsAllocation->peekReuseCount() == 0) {
        auto driverHandle = this->context->getL0Object()->getDriverHandle();
        driverHandle->getSvmAllocsManager()->removeSVMAlloc(*this->getAllocData());
        this->allocData = nullptr;
        driverHandle->memoryManager->checkGpuUsageAndDestroyGraphicsAllocations(graphicsAllocation);
    }
}

void Buffer::resetGraphicsAllocation(GraphicsAllocation *newGraphicsAllocation) {
    auto lock = this->takeOwnership();

    auto allocData = this->getAllocData();
    auto newAllocData = *allocData;

    checkUsageAndReleaseOldAllocation(newGraphicsAllocation->getRootDeviceIndex());

    newAllocData.gpuAllocations.addAllocation(newGraphicsAllocation);
    registerSvmAllocation(this->context->getSvmAllocsManager(), newAllocData);

    this->allocData = nullptr;
    this->usmPtr = reinterpret_cast<void *>(newGraphicsAllocation->getGpuAddress());
}

void Buffer::refreshDeviceAddress(uint32_t rootDeviceIndex) {
    if (this->isSubBuffer()) {
        this->getParentBuffer()->refreshDeviceAddress(rootDeviceIndex);
        return;
    }

    auto lock = this->takeOwnership();

    auto allocData = this->getAllocData();
    if (nullptr == allocData) {
        return;
    }

    auto graphicsAllocation = allocData->gpuAllocations.getGraphicsAllocation(rootDeviceIndex);
    if (nullptr == graphicsAllocation) {
        return;
    }

    this->usmPtr = reinterpret_cast<void *>(graphicsAllocation->getGpuAddress());
}

void Buffer::removeGraphicsAllocation(uint32_t rootDeviceIndex) {
    auto lock = this->takeOwnership();
    checkUsageAndReleaseOldAllocation(rootDeviceIndex);
    this->getAllocData()->gpuAllocations.removeAllocation(rootDeviceIndex);
}

Buffer *Buffer::createSharedBuffer(Context *context, cl_mem_flags flags, SharingHandler *sharingHandler, MultiGraphicsAllocation &&multiGraphicsAllocation) {
    SvmAllocationData allocData(static_cast<uint32_t>(multiGraphicsAllocation.getGraphicsAllocations().size()));

    for (const auto alloc : multiGraphicsAllocation.getGraphicsAllocations()) {
        allocData.gpuAllocations.addAllocation(alloc);
    }
    allocData.cpuAllocation = nullptr;
    allocData.size = multiGraphicsAllocation.getDefaultGraphicsAllocation()->getUnderlyingBufferSize();
    allocData.device = &context->getClDevice()->getDevice();
    allocData.isInternalAllocation = true;
    registerSvmAllocation(context->getSvmAllocsManager(), allocData);

    auto memoryProperties = ClMemoryPropertiesHelper::createMemoryProperties(flags, 0, 0, &context->getClDevice()->getDevice());
    auto sharedBuffer = new Buffer(context,
                                   memoryProperties,
                                   flags,
                                   reinterpret_cast<void *>(multiGraphicsAllocation.getDefaultGraphicsAllocation()->getGpuAddress()),
                                   nullptr,
                                   multiGraphicsAllocation.getDefaultGraphicsAllocation()->getUnderlyingBufferSize(),
                                   false);

    sharedBuffer->setSharingHandler(sharingHandler);
    return sharedBuffer;
}

bool Buffer::isZeroCopyAllowedForHostPtr(const void *hostPtr, size_t size, MemoryManager *memoryManager) {
    if (nullptr == hostPtr) {
        return false;
    }

    if (debugManager.flags.DisableZeroCopyForUseHostPtr.get()) {
        return false;
    }

    // Sharing memory with the GPU requires cache line granularity, otherwise the buffer edges would
    // share cache lines with unrelated CPU data.
    if (!isL3Capable(hostPtr, size)) {
        return false;
    }

    if (auto memRestrictions = memoryManager->getAlignedMallocRestrictions()) {
        if (memRestrictions->minAddress > reinterpret_cast<uintptr_t>(hostPtr)) {
            return false;
        }
    }

    return true;
}

void *Buffer::allocateWithHostPtr(Context *context, void *hostPtr, size_t size, const MemoryProperties &memoryProperties) {
    auto rootDeviceIndex = context->getClDevice()->getRootDeviceIndex();
    auto driverHandle = context->getL0Object()->getDriverHandle();
    auto memoryManager = driverHandle->getMemoryManager();
    auto svmAllocsManager = driverHandle->getSvmAllocsManager();

    auto allocationProperties = MemoryPropertiesHelper::getAllocationProperties(rootDeviceIndex,
                                                                                memoryProperties,
                                                                                false,
                                                                                size,
                                                                                AllocationType::bufferHostMemory,
                                                                                false,
                                                                                context->getClDevice()->getHardwareInfo(),
                                                                                context->getDeviceBitfields().at(rootDeviceIndex),
                                                                                context->isSingleDeviceContext());

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(allocationProperties, hostPtr);
    if (nullptr == allocation) {
        return nullptr;
    }

    SvmAllocationData allocData(rootDeviceIndex);
    allocData.gpuAllocations.addAllocation(allocation);
    allocData.cpuAllocation = nullptr;
    allocData.size = allocation->getAllocationOffset() + size;
    allocData.memoryType = InternalMemoryType::hostUnifiedMemory;
    allocData.allocationFlagsProperty.hostptr = castToUint64(hostPtr);
    allocData.allocationFlagsProperty.flags.locallyUncachedResource = isLocallyUncached(memoryProperties);
    allocData.device = nullptr;
    registerSvmAllocation(svmAllocsManager, allocData);

    return reinterpret_cast<void *>(allocation->getGpuAddress());
}

bool Buffer::isLocallyUncached(const MemoryProperties &memoryProperties) {
    return memoryProperties.flags.locallyUncachedResource || memoryProperties.flags.locallyUncachedInSurfaceState;
}

void *Buffer::tryImportUserPtr(Context *context, void *hostPtr, size_t size, const MemoryProperties &memoryProperties, bool preferHostMemory) {
    if (!memoryProperties.flags.useHostPtr || !preferHostMemory) {
        return nullptr;
    }

    auto driverHandle = context->getL0Object()->getDriverHandle();
    if (!isZeroCopyAllowedForHostPtr(hostPtr, size, driverHandle->getMemoryManager())) {
        return nullptr;
    }

    return allocateWithHostPtr(context, hostPtr, size, memoryProperties);
}

Buffer::~Buffer() {
    if (this->isSubBuffer()) {
        this->associatedMemObject->decRefInternal();
    } else if (this->peekSharingHandler()) {
        this->peekSharingHandler()->releaseReusedGraphicsAllocation();
        this->checkUsageAndReleaseOldAllocation(this->getContext()->getClDevice()->getRootDeviceIndex());
    } else if (!this->externalHandle && !this->usesSvm) {
        this->freeUsmMemory(this->usmPtr);
    }
}

cl_int Buffer::getMemObjectInfo(cl_mem_info paramName,
                                size_t paramValueSize,
                                void *paramValue,
                                size_t *paramValueSizeRet) {
    const InfoWriter infoWriter(paramValue, paramValueSize, paramValueSizeRet);

    switch (paramName) {
    case CL_MEM_USES_SVM_POINTER:
        return infoWriter.writeValue(static_cast<cl_bool>(this->usesSvm));

    case CL_MEM_OFFSET:
        return infoWriter.writeValue(this->offset);

    case CL_MEM_USES_COMPRESSION_INTEL:
        return infoWriter.writeValue(static_cast<cl_bool>(this->isCompressionEnabled()));

    case CL_MEM_L0_HANDLE_INTEL:
        return infoWriter.writeValue(this->getUsmPtr());

    default:
        return MemObj::getMemObjectInfo(paramName, paramValueSize, paramValue, paramValueSizeRet);
    }
}

NEO::SvmAllocationData *Buffer::getAllocData() {
    if (!allocData) {
        allocData = this->context->getSvmAllocsManager()->getSVMAlloc(this->getUsmPtr());
    }
    return allocData;
}

cl_int Buffer::createMapAllocation() {
    if (this->isSubBuffer()) {
        auto parentBuffer = this->getParentBuffer();
        const auto ret = parentBuffer->createMapAllocation();
        if (ret == CL_SUCCESS) {
            this->cpuPtr = ptrOffset(parentBuffer->getCpuPtr(), this->offset);
        }
        return ret;
    }

    auto lock = this->takeOwnership();
    if (this->cpuPtr) {
        return CL_SUCCESS;
    }
    return this->allocateMapStorage(this->getApiSize(), false);
}

void *Buffer::getSubBufferUsmPtr() const {
    auto parentPtr = this->getParentBuffer()->getUsmPtr();
    return parentPtr ? ptrOffset(parentPtr, this->offset) : nullptr;
}

bool Buffer::isCompressionEnabled() {
    return getAllocData()->gpuAllocations.getDefaultGraphicsAllocation()->isCompressionEnabled();
}

bool Buffer::isValidSubBufferOffset(size_t offset) {
    if (this->isCompressionEnabled()) {
        // From spec: "origin value is aligned to the CL_DEVICE_MEM_BASE_ADDR_ALIGN value"
        if (!isAligned(offset, context->getClDevice()->getDeviceInfo().memBaseAddressAlign / 8u)) {
            return false;
        }
    }
    return isAligned<4u>(offset);
}

cl_int Buffer::validateSubBufferRegion(const cl_buffer_region *region) {
    if (this->isSubBuffer()) {
        return CL_INVALID_MEM_OBJECT;
    }

    if (!region) {
        return CL_INVALID_VALUE;
    }

    if (region->size == 0) {
        return CL_INVALID_BUFFER_SIZE;
    }

    if (region->origin > this->getApiSize() ||
        region->origin + region->size > this->getApiSize()) {
        return CL_INVALID_VALUE;
    }

    if (!this->isValidSubBufferOffset(region->origin)) {
        return CL_MISALIGNED_SUB_BUFFER_OFFSET;
    }

    return CL_SUCCESS;
}

Buffer *Buffer::createSubBuffer(cl_mem_flags flags, const cl_buffer_region *region) {
    flags = inheritFlags(flags, this->flags);
    const auto memoryProperties = ClMemoryPropertiesHelper::createMemoryProperties(flags, 0, 0, this->properties.pDevice);
    auto subBuffer = new Buffer(this->context,
                                memoryProperties,
                                flags,
                                nullptr,
                                this->cpuPtr ? ptrOffset(this->cpuPtr, region->origin) : nullptr,
                                region->size,
                                false);

    subBuffer->setAssociatedMemObject(this);
    subBuffer->offset = region->origin;
    subBuffer->usesSvm = this->usesSvm;
    subBuffer->zeroCopy = this->zeroCopy;
    return subBuffer;
}

GraphicsAllocation *Buffer::getGraphicsAllocation(uint32_t rootDeviceIndex) {
    return this->getAllocData()->gpuAllocations.getGraphicsAllocation(rootDeviceIndex);
}

} // namespace LEO
} // namespace NEO
