/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/source/helpers/memory_properties_flags.h"
#include "shared/source/helpers/non_copyable_or_moveable.h"
#include "shared/source/memory_manager/mem_free_callback.h"
#include "shared/source/memory_manager/multi_graphics_allocation.h"
#include "shared/source/unified_memory/unified_memory.h"
#include "shared/source/utilities/spinlock.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <vector>

namespace NEO {
class Device;
class GraphicsAllocation;
class MemoryManager;
class UsmMemAllocPool;
struct VirtualMemoryReservation;

struct SvmAllocationData : NEO::NonCopyableAndNonMovableClass {
    SvmAllocationData(uint32_t maxRootDeviceIndex) : gpuAllocations(maxRootDeviceIndex), maxRootDeviceIndex(maxRootDeviceIndex) {};
    SvmAllocationData(const SvmAllocationData &svmAllocData) : SvmAllocationData(svmAllocData.maxRootDeviceIndex) {
        this->allocationFlagsProperty = svmAllocData.allocationFlagsProperty;
        this->cpuAllocation = svmAllocData.cpuAllocation;
        this->device = svmAllocData.device;
        this->size = svmAllocData.size;
        this->memoryType = svmAllocData.memoryType;
        this->allocId = svmAllocData.allocId;
        this->pageSizeForAlignment = svmAllocData.pageSizeForAlignment;
        this->isImportedAllocation = svmAllocData.isImportedAllocation;
        this->remoteReadDenied = svmAllocData.remoteReadDenied;
        this->isExportedAllocation = svmAllocData.isExportedAllocation.load();
        this->isInternalAllocation = svmAllocData.isInternalAllocation;
        this->isExternalMemmapAllocation = svmAllocData.isExternalMemmapAllocation;
        this->isAtomicAccessSet = svmAllocData.isAtomicAccessSet;
        for (auto allocation : svmAllocData.gpuAllocations.getGraphicsAllocations()) {
            if (allocation) {
                this->gpuAllocations.addAllocation(allocation);
            }
        }
        if (auto storageOwnerRootDeviceIndex = svmAllocData.gpuAllocations.getStorageOwnerRootDeviceIndex()) {
            this->gpuAllocations.setStorageOwnerRootDeviceIndex(*storageOwnerRootDeviceIndex);
        }
        this->mappedAllocData = svmAllocData.mappedAllocData;
        this->virtualReservationData = svmAllocData.virtualReservationData;
        this->ipcHandleTypeFlags = svmAllocData.ipcHandleTypeFlags;
        this->mappedPhysicalOffset = svmAllocData.mappedPhysicalOffset;
    }
    SvmAllocationData(SvmAllocationData &&other) noexcept = delete;
    GraphicsAllocation *cpuAllocation = nullptr;
    MultiGraphicsAllocation gpuAllocations;
    VirtualMemoryReservation *virtualReservationData = nullptr;
    size_t size = 0;
    size_t pageSizeForAlignment = 0;
    InternalMemoryType memoryType = InternalMemoryType::svm;
    MemoryProperties allocationFlagsProperty;
    Device *device = nullptr;
    bool isImportedAllocation = false;
    bool remoteReadDenied = false;
    std::atomic<bool> isExportedAllocation = false;
    bool isExternalMemmapAllocation = false;
    bool isAtomicAccessSet = false;
    std::vector<MemFreeCallback> memFreeCallbacks;
    void setAllocId(uint32_t id) {
        allocId = id;
    }
    bool mappedAllocData = false;
    bool isInternalAllocation = false;
    bool isSavedForReuse = false;
    UsmMemAllocPool *usmPool = nullptr;
    uint32_t ipcHandleTypeFlags = 0;
    int reservedHandleImportError = 0;
    uint64_t mappedPhysicalOffset = 0;

    uint32_t getAllocId() const {
        return allocId;
    }
    uint32_t getAllocId(const void *ptr) const;
    bool existedAtCounter(const void *ptr, uint32_t allocationsCounter) const;

    static constexpr uint32_t uninitializedAllocId = std::numeric_limits<uint32_t>::max();

  protected:
    const uint32_t maxRootDeviceIndex;
    uint32_t allocId = uninitializedAllocId;
};

static_assert(NEO::NonMovable<SvmAllocationData>);

class SvmMapBasedAllocationTracker {
    friend class SVMAllocsManager;

  public:
    using SvmAllocationContainer = std::map<const void *, SvmAllocationData>;
    void insert(const SvmAllocationData &);
    void remove(const SvmAllocationData &);
    SvmAllocationData *get(const void *);
    size_t getNumAllocs() const { return allocations.size(); };

    void freeAllocations(NEO::MemoryManager &memoryManager);

    SvmAllocationContainer allocations;
    NEO::SpinLock mutex;
};
} // namespace NEO
