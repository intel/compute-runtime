/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/source/device/sub_device_ids_vec.h"
#include "shared/source/memory_manager/definitions/engine_limits.h"
#include "shared/source/memory_manager/graphics_allocation.h"
#include "shared/source/memory_manager/memadvise_flags.h"
#include "shared/source/os_interface/linux/drm_debug.h"
#include "shared/source/os_interface/linux/memory_unmap_function.h"
#include "shared/source/utilities/mockable_virtual_defaults.h"

#include <functional>
#include <optional>

namespace NEO {
class BufferObject;
class MemoryManager;
class OsContext;
class ProductHelper;
class Drm;
class OsContextLinux;
enum class CachePolicy : uint32_t;
enum class CacheRegion : uint16_t;
enum class AtomicAccessMode : uint32_t;
enum class MemoryOperationsStatus : uint32_t;

struct OsHandleLinux : OsHandle {
    ~OsHandleLinux() override = default;
    BufferObject *bo = nullptr;
};

using BufferObjects = StackVec<BufferObject *, EngineLimits::maxHandleCount>;

class DrmAllocation : public GraphicsAllocation {
  public:
    struct MemoryToUnmap {
        void *pointer;
        size_t size;
        MemoryUnmapFunction unmapFunction;
    };

    DrmAllocation(uint32_t rootDeviceIndex, size_t numGmms, AllocationType allocationType, BufferObject *bo, void *ptrIn, size_t sizeIn, osHandle sharedHandle, MemoryPool pool, uint64_t canonizedGpuAddress);
    DrmAllocation(uint32_t rootDeviceIndex, size_t numGmms, AllocationType allocationType, BufferObject *bo, void *ptrIn, uint64_t canonizedGpuAddress, size_t sizeIn, MemoryPool pool);
    DrmAllocation(uint32_t rootDeviceIndex, size_t numGmms, AllocationType allocationType, BufferObjects &bos, void *ptrIn, uint64_t canonizedGpuAddress, size_t sizeIn, MemoryPool pool);

  protected:
    DrmAllocation(DrmAllocation *parentAllocation, size_t offsetInParentAllocation, size_t viewSize);

  public:
    ~DrmAllocation() override;

    GraphicsAllocation *createView(size_t offsetInParentAllocation, size_t viewSize) override;

    std::string getAllocationInfoString() const override;
    std::string getPatIndexInfoString() const override;

    BufferObject *getBO() const {
        if (getFragmentCount()) {
            return static_cast<OsHandleLinux *>(fragmentsStorage->fragmentStorageData[0].osHandleStorage)->bo;
        }
        return this->bufferObjects[0];
    }
    BufferObject *getBOForVmHandle(uint32_t vmHandleId) const {
        if (this->storageInfo.getNumBanks() > 1 && !this->storageInfo.isChunked) {
            return this->bufferObjects[vmHandleId];
        }
        return this->getBO();
    }
    StackVec<BufferObject *, maxFragmentsCount> getBOsForResidency(uint32_t vmHandleId) const {
        if (this->getFragmentCount() > 0) {
            return this->getFragmentBOsForResidency(vmHandleId);
        }
        return {this->getBOForVmHandle(vmHandleId)};
    }
    StackVec<BufferObject *, maxFragmentsCount> getFragmentBOsForResidency(uint32_t vmHandleId) const;
    const BufferObjects &getBOs() const {
        return this->bufferObjects;
    }
    MOCKABLE_VIRTUAL BufferObject *&getBufferObjectToModify(uint32_t handleIndex) {
        return bufferObjects[handleIndex];
    }

    void resizeBufferObjects(uint32_t size) {
        this->bufferObjects.resize(size);
    }

    uint32_t getNumHandles() override {
        return this->numHandles;
    }

    void setNumHandles(uint32_t numHandles) override {
        this->numHandles = numHandles;
    }

    uint64_t getHandleAddressBase(uint32_t handleIndex) override;

    size_t getHandleSize(uint32_t handleIndex) override;
    bool isPartialObjectMapping() const override;
    int createInternalHandle(MemoryManager *memoryManager, uint32_t handleId, uint64_t &handle, void *reservedHandleData) override;

    void clearInternalHandle(uint32_t handleId) override;

    bool hasInternalHandle(uint32_t handleId) const override;

    int peekInternalHandle(MemoryManager *memoryManager, uint64_t &handle, void *reservedHandleData) override;

    int peekInternalHandle(MemoryManager *memoryManager, uint32_t handleId, uint64_t &handle, void *reservedHandleData) override;

    bool setCacheRegion(Drm *drm, CacheRegion regionIndex);
    MemoryOperationsStatus setCacheAdvice(Drm *drm, size_t regionSize, CacheRegion regionIndex, bool isSystemMemoryPool, const std::function<bool()> &isAllocationInUse);
    void setCachePolicy(CachePolicy memType);

    bool setPreferredLocation(Drm *drm, PreferredLocation memoryLocation);

    bool setMemAdvise(Drm *drm, MemAdviseFlags flags);
    bool setAtomicAccess(Drm *drm, size_t size, AtomicAccessMode mode);
    bool setMemPrefetch(Drm *drm, SubDeviceIdsVec &subDeviceIds);

    void *getMmapPtr() {
        if (this->importedMmapPtr) {
            return this->importedMmapPtr;
        } else {
            return this->mmapPtr;
        }
    }
    void setMmapPtr(void *ptr) { this->mmapPtr = ptr; }
    void setImportedMmapPtr(void *ptr) { this->importedMmapPtr = ptr; }
    size_t getMmapSize() { return this->mmapSize; }
    void setMmapSize(size_t size) { this->mmapSize = size; }

    void setUsmHostAllocation(bool flag) { usmHostAllocation = flag; }
    bool isUsmHostAllocation() { return usmHostAllocation; }
    void setLocalMemoryReserved(bool flag) { localMemoryReserved = flag; }
    bool isLocalMemoryReserved() const { return localMemoryReserved; }

    OsContextLinux *getOsContext() const {
        return this->osContext;
    }

    void setOsContext(OsContextLinux *context) {
        this->osContext = context;
    }

    bool isMapped() override { return getMmapPtr() != nullptr; }

    bool prefetchBOWithChunking(Drm *drm);
    MOCKABLE_VIRTUAL int makeBOsResident(OsContext *osContext, uint32_t vmHandleId, std::vector<BufferObject *> *bufferObjects, bool bind, const bool forcePagingFence);
    MOCKABLE_VIRTUAL int bindBO(BufferObject *bo, OsContext *osContext, uint32_t vmHandleId, std::vector<BufferObject *> *bufferObjects, bool bind, const bool forcePagingFence);
    MOCKABLE_VIRTUAL int bindBOs(OsContext *osContext, uint32_t vmHandleId, std::vector<BufferObject *> *bufferObjects, bool bind, const bool forcePagingFence);
    MOCKABLE_VIRTUAL bool prefetchBO(BufferObject *bo, uint32_t vmHandleId, uint32_t subDeviceId);
    MOCKABLE_VIRTUAL void registerBOBindExtHandle(Drm *drm);
    void addRegisteredBoBindHandle(uint32_t handle) { registeredBoBindHandles.push_back(handle); }
    void freeRegisteredBOBindExtHandles(Drm *drm);
    void linkWithRegisteredHandle(uint32_t handle);

    MOCKABLE_VIRTUAL void markForCapture();
    MOCKABLE_VIRTUAL bool shouldAllocationPageFault(const Drm *drm);
    void registerMemoryToUnmap(void *pointer, size_t size, MemoryUnmapFunction unmapFunction);
    void setAsReadOnly() override;
    bool isReadOnlyGpuResource() const override;
    void setIsaDebugDataHandle(uint32_t handle);
    void setDrmResourceClass(DrmResourceClass resourceClassToSet);
    void deferSharedBoUnbind() { sharedBoUnbindDeferred = true; }
    void setVirtualMemoryAccess(bool readOnly, bool accessDenied);
    bool isVirtualMemoryReadOnly() const { return this->virtualMemoryReadOnly; }
    bool isGpuAccessDenied() const { return this->gpuAccessDenied; }
    bool isVirtualMemoryAccessRestricted() const override { return this->virtualMemoryReadOnly || this->gpuAccessDenied; }

  protected:
    BufferObjects getCacheAdviceBOs() const;
    std::optional<uint64_t> getClosPatIndexForRegion(Drm *drm, size_t regionSize, CacheRegion regionIndex, bool isSystemMemoryPool) const;

    OsContextLinux *osContext = nullptr;
    BufferObjects bufferObjects{};
    StackVec<uint32_t, 1> registeredBoBindHandles;
    StackVec<MemoryToUnmap, 1> memoryToUnmap;
    std::vector<uint64_t> handles;

    void *mmapPtr = nullptr;
    void *importedMmapPtr = nullptr;
    size_t mmapSize = 0u;
    uint32_t numHandles = 0u;

    bool usmHostAllocation = false;
    bool localMemoryReserved = false;
    bool sharedBoUnbindDeferred = false;
    std::atomic<bool> virtualMemoryReadOnly = false;
    std::atomic<bool> gpuAccessDenied = false;
};
} // namespace NEO
