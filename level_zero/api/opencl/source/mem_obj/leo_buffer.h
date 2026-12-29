/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "level_zero/api/opencl/source/mem_obj/leo_mem_obj.h"

namespace NEO {
class MemoryManager;
class MultiGraphicsAllocation;
class SVMAllocsManager;
struct SvmAllocationData;

namespace LEO {
struct UnifiedSharingMemoryDescription;

class Buffer : public MemObj {
  public:
    constexpr static cl_ulong maskMagic = 0xFFFFFFFFFFFFFFFFLL;
    constexpr static cl_ulong objectMagic = MemObj::objectMagic | 0x02;

    Buffer(Context *context, const MemoryProperties &properties, cl_mem_flags flags, void *ptr, void *cpuPtr, size_t size, bool externalHandle) : MemObj(context, properties, flags, cpuPtr, externalHandle, MemObjType::buffer), usmPtr(ptr), bufferSize(size) { magic = objectMagic; };
    Buffer() = delete;
    ~Buffer() override;

    static constexpr cl_mem_flags inheritFlags(cl_mem_flags flags, cl_mem_flags parentFlags) {
        constexpr cl_mem_flags deviceAccessFlags = CL_MEM_WRITE_ONLY | CL_MEM_READ_ONLY | CL_MEM_READ_WRITE;
        constexpr cl_mem_flags hostAccessFlags = CL_MEM_HOST_WRITE_ONLY | CL_MEM_HOST_READ_ONLY | CL_MEM_HOST_NO_ACCESS;
        constexpr cl_mem_flags hostPtrFlags = CL_MEM_USE_HOST_PTR | CL_MEM_ALLOC_HOST_PTR | CL_MEM_COPY_HOST_PTR;
        if ((flags & deviceAccessFlags) == 0) {
            flags |= parentFlags & deviceAccessFlags;
        }
        if ((flags & hostAccessFlags) == 0) {
            flags |= parentFlags & hostAccessFlags;
        }
        return flags | (parentFlags & hostPtrFlags);
    }
    static Buffer *createSharedBuffer(Context *context, cl_mem_flags flags, SharingHandler *sharingHandler, MultiGraphicsAllocation &&multiGraphicsAllocation);
    static bool isZeroCopyAllowedForHostPtr(const void *hostPtr, size_t size, MemoryManager *memoryManager);
    static void *allocateWithHostPtr(Context *context, void *hostPtr, size_t size, const MemoryProperties &memoryProperties);
    static bool isLocallyUncached(const MemoryProperties &memoryProperties);
    static void *tryImportUserPtr(Context *context, void *hostPtr, size_t size, const MemoryProperties &memoryProperties, bool preferHostMemory);
    static bool validateHandleType(const MemoryProperties &memoryProperties, UnifiedSharingMemoryDescription &extMem);

    cl_int getMemObjectInfo(cl_mem_info paramName,
                            size_t paramValueSize,
                            void *paramValue,
                            size_t *paramValueSizeRet) final;
    cl_mem_object_type getClObjectType() const final { return CL_MEM_OBJECT_BUFFER; }
    size_t getApiSize() const final { return this->bufferSize; }
    bool isCompressionEnabled();
    GraphicsAllocation *getGraphicsAllocation(uint32_t rootDeviceIndex) final;
    void resetGraphicsAllocation(GraphicsAllocation *newGraphicsAllocation);
    void removeGraphicsAllocation(uint32_t rootDeviceIndex);
    void refreshDeviceAddress(uint32_t rootDeviceIndex);
    bool isValidSubBufferOffset(size_t offset);
    SvmAllocationData *getAllocData();
    cl_int createMapAllocation();
    cl_int validateSubBufferRegion(const cl_buffer_region *region);
    Buffer *createSubBuffer(cl_mem_flags flags, const cl_buffer_region *region);
    bool isSubBuffer() const { return this->associatedMemObject != nullptr; }
    void *getUsmPtr() const { return this->isSubBuffer() ? this->getSubBufferUsmPtr() : this->usmPtr; }
    void setUsesSvm(bool usesSvm) { this->usesSvm = usesSvm; }
    bool getUsesSvm() const { return this->usesSvm; }
    void setZeroCopy(bool zeroCopy) { this->zeroCopy = zeroCopy; }
    bool isZeroCopy() const { return this->zeroCopy; }

  protected:
    static void registerSvmAllocation(SVMAllocsManager *svmAllocsManager, SvmAllocationData &allocData);
    void checkUsageAndReleaseOldAllocation(uint32_t rootDeviceIndex);
    Buffer *getParentBuffer() const { return static_cast<Buffer *>(this->associatedMemObject); }
    void *getSubBufferUsmPtr() const;

    void *usmPtr = nullptr;
    SvmAllocationData *allocData = nullptr;
    size_t bufferSize = 0u;
    size_t offset = 0u;
    bool usesSvm = false;
    bool zeroCopy = false;
};

} // namespace LEO
} // namespace NEO
