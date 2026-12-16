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

    Buffer(Context *context, MemoryProperties &properties, cl_mem_flags flags, void *ptr, void *cpuPtr, size_t size, bool externalHandle) : MemObj(context, properties, flags, cpuPtr, externalHandle, MemObjType::buffer), usmPtr(ptr), bufferSize(size) { magic = objectMagic; };
    Buffer() = delete;
    ~Buffer() override;

    static cl_mem_flags inheritFlags(cl_mem_flags flags, cl_mem_flags parentFlags);
    static Buffer *createSharedBuffer(Context *context, cl_mem_flags flags, SharingHandler *sharingHandler, MultiGraphicsAllocation &&multiGraphicsAllocation);
    static bool isZeroCopyAllowedForHostPtr(const void *hostPtr, size_t size, MemoryManager *memoryManager);
    static void *allocateWithHostPtr(Context *context, void *hostPtr, size_t size, const MemoryProperties &memoryProperties);
    static bool isLocallyUncached(const MemoryProperties &memoryProperties);
    static void *tryImportUserPtr(Context *context, void *hostPtr, size_t size, const MemoryProperties &memoryProperties, bool preferHostMemory);
    static bool validateHandleType(const MemoryProperties &memoryProperties, UnifiedSharingMemoryDescription &extMem);

    cl_mem_object_type getClObjectType() const final { return CL_MEM_OBJECT_BUFFER; }
    size_t getApiSize() const final { return this->bufferSize; }
    bool isCompressionEnabled() final;
    GraphicsAllocation *getGraphicsAllocation(uint32_t rootDeviceIndex) final;
    void resetGraphicsAllocation(GraphicsAllocation *newGraphicsAllocation);
    void removeGraphicsAllocation(uint32_t rootDeviceIndex);
    void refreshDeviceAddress(uint32_t rootDeviceIndex);
    bool isValidSubBufferOffset(size_t offset);
    SvmAllocationData *getAllocData();
    cl_int createMapAllocation();
    cl_int validateSubBufferRegion(const cl_buffer_region *region);
    Buffer *createSubBuffer(cl_mem_flags flags,
                            cl_mem_flags_intel flagsIntel,
                            const cl_buffer_region *region);
    void *getUsmPtr() const { return this->isSubBuffer() ? this->getSubBufferUsmPtr() : this->usmPtr; }

  protected:
    static void registerSvmAllocation(SVMAllocsManager *svmAllocsManager, SvmAllocationData &allocData);
    void checkUsageAndReleaseOldAllocation(uint32_t rootDeviceIndex);
    void *getSubBufferUsmPtr() const;

    void *usmPtr = nullptr;
    SvmAllocationData *allocData = nullptr;
    size_t bufferSize = 0u;
};

} // namespace LEO
} // namespace NEO
