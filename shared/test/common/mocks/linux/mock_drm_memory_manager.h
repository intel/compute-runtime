/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/source/memory_manager/gfx_partition.h"
#include "shared/source/os_interface/linux/drm_allocation.h"
#include "shared/source/os_interface/linux/drm_buffer_object.h"
#include "shared/source/os_interface/linux/drm_gem_close_worker.h"
#include "shared/source/os_interface/linux/drm_memory_manager.h"
#include "shared/source/os_interface/linux/sys_calls.h"
#include "shared/test/common/mocks/linux/mock_buffer_object.h"
#include "shared/test/common/mocks/mock_memory_manager.h"
#include "shared/test/common/test_macros/mock_method_macros.h"

#include <atomic>
#include <vector>

namespace NEO {
extern std::atomic<int> closeInputFd;
extern std::atomic<int> closeCalledCount;

inline int closeMock(int fd) {
    closeInputFd = fd;
    closeCalledCount++;
    return 0;
}

class ExecutionEnvironment;
class BufferObject;
class DrmGemCloseWorker;

class TestedDrmMemoryManager : public MemoryManagerCreate<DrmMemoryManager> {
  public:
    using BaseClass = MemoryManagerCreate<DrmMemoryManager>;
    using DrmMemoryManager::acquireGpuRange;
    using DrmMemoryManager::alignmentSelector;
    using DrmMemoryManager::allocateGraphicsMemory;
    using DrmMemoryManager::allocateGraphicsMemory64kb;
    using DrmMemoryManager::allocateGraphicsMemoryForImage;
    using DrmMemoryManager::allocateGraphicsMemoryForNonSvmHostPtr;
    using DrmMemoryManager::allocateGraphicsMemoryWithAlignment;
    using DrmMemoryManager::allocateGraphicsMemoryWithAlignmentImpl;
    using DrmMemoryManager::allocateGraphicsMemoryWithHostPtr;
    using DrmMemoryManager::allocateKmdMappedIsaIn32BitHeap;
    using DrmMemoryManager::allocateMemoryByKMD;
    using DrmMemoryManager::allocatePhysicalDeviceMemory;
    using DrmMemoryManager::allocatePhysicalHostMemory;
    using DrmMemoryManager::allocatePhysicalLocalDeviceMemory;
    using DrmMemoryManager::allocationTypeForCompletionFence;
    using DrmMemoryManager::allocUserptr;
    using DrmMemoryManager::allowsPeerImportOfVirtualMemory;
    using DrmMemoryManager::appliesVirtualMemoryAccessFlags;
    using DrmMemoryManager::cachedMaxLocalMemory;
    using DrmMemoryManager::checkUnexpectedGpuPageFault;
    using DrmMemoryManager::createAllocWithAlignmentFromUserptr;
    using DrmMemoryManager::createBufferObjectInMemoryRegion;
    using DrmMemoryManager::createGraphicsAllocation;
    using DrmMemoryManager::createMultiHostDebugSurfaceAllocation;
    using DrmMemoryManager::createSharedUnifiedMemoryAllocation;
    using DrmMemoryManager::createStorageInfoFromProperties;
    using DrmMemoryManager::deferBackedLocalMemAllocsSize;
    using DrmMemoryManager::eraseSharedBoHandleWrapper;
    using DrmMemoryManager::eraseSharedBufferObject;
    using DrmMemoryManager::fragmentBackedImportRanges;
    using DrmMemoryManager::getBOTypeFromPatIndex;
    using DrmMemoryManager::getDefaultDrmContextId;
    using DrmMemoryManager::getDrm;
    using DrmMemoryManager::getImportHandleFromReservedHandleData;
    using DrmMemoryManager::getLocalOnlyRequired;
    using DrmMemoryManager::getRootDeviceIndex;
    using DrmMemoryManager::getUserptrAlignment;
    using DrmMemoryManager::gfxPartitions;
    using DrmMemoryManager::handleFenceCompletion;
    using DrmMemoryManager::localMemBanksCount;
    using DrmMemoryManager::lockBufferObject;
    using DrmMemoryManager::lockResourceImpl;
    using DrmMemoryManager::mapPhysicalDeviceMemoryToPeerVirtualMemory;
    using DrmMemoryManager::mapPhysicalDeviceMemoryToVirtualMemory;
    using DrmMemoryManager::mapPhysicalHostMemoryToVirtualMemory;
    using DrmMemoryManager::memoryForPinBBs;
    using DrmMemoryManager::mmapFunction;
    using DrmMemoryManager::munmapFunction;
    using DrmMemoryManager::pinBBs;
    using DrmMemoryManager::pinThreshold;
    using DrmMemoryManager::pushSharedBufferObject;
    using DrmMemoryManager::registerAllocationInOs;
    using DrmMemoryManager::registerSharedBoHandleAllocation;
    using DrmMemoryManager::releaseGpuRange;
    using DrmMemoryManager::releaseLocalMemoryReservation;
    using DrmMemoryManager::reserveLocalMemory;
    using DrmMemoryManager::rootDevicesOnMultipleNumaNodes;
    using DrmMemoryManager::secondaryEngines;
    using DrmMemoryManager::selectAlignmentAndHeap;
    using DrmMemoryManager::setDomainCpu;
    using DrmMemoryManager::sharedBoHandles;
    using DrmMemoryManager::sharingBufferObjects;
    using DrmMemoryManager::supportsMultiStorageResources;
    using DrmMemoryManager::supportsPhysicalDeviceMemoryMultiMapping;
    using DrmMemoryManager::tryToGetBoHandleWrapperWithSharedOwnership;
    using DrmMemoryManager::unlockBufferObject;
    using DrmMemoryManager::unMapPhysicalDeviceMemoryFromVirtualMemory;
    using DrmMemoryManager::unMapPhysicalHostMemoryFromVirtualMemory;
    using DrmMemoryManager::updatePhysicalDeviceMemoryMappingAccess;
    using DrmMemoryManager::waitOnCompletionFence;
    using MemoryManager::allocateGraphicsMemoryInDevicePool;
    using MemoryManager::allRegisteredEngines;
    using MemoryManager::heapAssigners;
    using MemoryManager::localMemAllocsSize;
    using MemoryManager::localMemorySupported;

    StorageInfo createStorageInfoFromPropertiesGeneric(const AllocationProperties &properties) {
        return MemoryManager::createStorageInfoFromProperties(properties);
    }

    TestedDrmMemoryManager(ExecutionEnvironment &executionEnvironment);
    TestedDrmMemoryManager(bool enableLocalMemory,
                           bool allowForcePin,
                           bool validateHostPtrMemory,
                           ExecutionEnvironment &executionEnvironment);
    void injectPinBB(BufferObject *newPinBB, uint32_t rootDeviceIndex);
    SubmissionStatus emitPinningRequestForBoContainer(BufferObject **bo, uint32_t boCount, uint32_t rootDeviceIndex) const override {
        emitPinningRequestForBoContainerCalled++;
        if (emitPinningRequestForBoContainerCallBase) {
            return BaseClass::emitPinningRequestForBoContainer(bo, boCount, rootDeviceIndex);
        }
        return emitPinningRequestForBoContainerResult;
    }
    SubmissionStatus emitPinningRequestForBoContainerResult = SubmissionStatus::success;
    bool emitPinningRequestForBoContainerCallBase = true;
    mutable uint32_t emitPinningRequestForBoContainerCalled = 0u;
    bool unbindBufferObjectFromDefaultOsContext(BufferObject *bo, uint32_t rootDeviceIndex) override {
        unbindBufferObjectFromDefaultOsContextCalled++;
        if (unbindBufferObjectFromDefaultOsContextCallBase) {
            return BaseClass::unbindBufferObjectFromDefaultOsContext(bo, rootDeviceIndex);
        }
        return unbindBufferObjectFromDefaultOsContextResult;
    }
    bool unbindBufferObjectFromDefaultOsContextResult = true;
    bool unbindBufferObjectFromDefaultOsContextCallBase = true;
    uint32_t unbindBufferObjectFromDefaultOsContextCalled = 0u;

    DrmGemCloseWorker *getgemCloseWorker();
    void reinitGfxPartition(uint64_t gpuAddressSpace);
    void overrideGfxPartition(GfxPartition *newGfxPartition);

    BufferObject *findAndReferenceSharedBufferObject(int boHandle, uint32_t rootDeviceIndex) override;

    DrmAllocation *allocate32BitGraphicsMemory(uint32_t rootDeviceIndex, size_t size, const void *ptr, AllocationType allocationType);
    ~TestedDrmMemoryManager() override;
    size_t peekSharedBosSize() {
        size_t size = 0;
        std::unique_lock<std::mutex> lock(mtx);
        size = sharingBufferObjects.size();
        return size;
    }
    void *alignedMallocWrapper(size_t size, size_t alignment) override {
        alignedMallocSizeRequired = size;
        return alignedMallocShouldFail ? nullptr : DrmMemoryManager::alignedMallocWrapper(size, alignment);
    }
    bool alignedMallocShouldFail = false;
    size_t alignedMallocSizeRequired = 0u;
    uint32_t unreference(BufferObject *bo, bool synchronousDestroy) override {
        std::unique_lock<std::mutex> lock(unreferenceMtx);
        unreferenceCalled++;
        unreferenceParamsPassed.push_back({bo, synchronousDestroy});
        return DrmMemoryManager::unreference(bo, synchronousDestroy);
    }
    struct UnreferenceParams {
        BufferObject *bo;
        bool synchronousDestroy;
    };
    uint32_t unreferenceCalled = 0u;
    StackVec<UnreferenceParams, 4> unreferenceParamsPassed{};
    void releaseGpuRange(void *ptr, size_t size, uint32_t rootDeviceIndex) override {
        std::unique_lock<std::mutex> lock(releaseGpuRangeMtx);
        releaseGpuRangeCalled++;
        DrmMemoryManager::releaseGpuRange(ptr, size, rootDeviceIndex);
    }
    uint32_t releaseGpuRangeCalled = 0u;
    void alignedFreeWrapper(void *ptr) override {
        std::unique_lock<std::mutex> lock(alignedFreeWrapperMtx);
        alignedFreeWrapperCalled++;
        DrmMemoryManager::alignedFreeWrapper(ptr);
    }
    void closeSharedHandle(GraphicsAllocation *gfxAllocation) override;
    uint32_t alignedFreeWrapperCalled = 0u;
    uint32_t callsToCloseSharedHandle = 0;

    bool failOnfindAndReferenceSharedBufferObject = false;

    bool failOnObtainFdFromHandle = false;

    int obtainFdFromHandle(int boHandle, uint32_t rootDeviceIndex) override {
        if (failOnObtainFdFromHandle) {
            return -1;
        }
        return DrmMemoryManager::obtainFdFromHandle(boHandle, rootDeviceIndex);
    }

    bool mockObtainReservedHandleData = false;
    int mockObtainReservedHandleDataResult = 0;
    int obtainReservedHandleDataLastFd = -1;
    uint32_t obtainReservedHandleDataLastBoHandle = 0;

    int obtainReservedHandleData(int fd, uint32_t boHandle, uint32_t rootDeviceIndex, void *reservedHandleData) override {
        obtainReservedHandleDataLastFd = fd;
        obtainReservedHandleDataLastBoHandle = boHandle;
        if (mockObtainReservedHandleData) {
            return mockObtainReservedHandleDataResult;
        }
        return DrmMemoryManager::obtainReservedHandleData(fd, boHandle, rootDeviceIndex, reservedHandleData);
    }
    uint64_t acquireGpuRange(size_t &size, uint32_t rootDeviceIndex, HeapIndex heapIndex) override {
        acquireGpuRangeCalledTimes++;
        acquireGpuRangeLastHeapIndex = heapIndex;
        return DrmMemoryManager::acquireGpuRange(size, rootDeviceIndex, heapIndex);
    }

    uint64_t acquireGpuRangeWithCustomAlignment(size_t &size, uint32_t rootDeviceIndex, HeapIndex heapIndex, size_t alignment) override {
        acquireGpuRangeWithCustomAlignmenCalledTimes++;
        acquireGpuRangeWithCustomAlignmenPassedAlignment = alignment;
        acquireGpuRangeLastHeapIndex = heapIndex;
        return DrmMemoryManager::acquireGpuRangeWithCustomAlignment(size, rootDeviceIndex, heapIndex, alignment);
    }
    ADDMETHOD(isKmdMigrationAvailable, bool, true, false, (uint32_t rootDeviceIndex), (rootDeviceIndex));

    DeviceBitfield computeStorageInfoMemoryBanks(const AllocationProperties &properties, DeviceBitfield preferredBank, DeviceBitfield allBanks) override {
        ++computeStorageInfoMemoryBanksCalled;
        return MemoryManager::computeStorageInfoMemoryBanks(properties, preferredBank, allBanks);
    }

    AllocationStatus registerSysMemAlloc(GraphicsAllocation *allocation) override {
        ++registerSysMemAllocCalled;
        if (failRegisterSysMemAlloc) {
            return AllocationStatus::Error;
        }
        return DrmMemoryManager::registerSysMemAlloc(allocation);
    }

    AllocationStatus registerLocalMemAlloc(GraphicsAllocation *allocation, uint32_t rootDeviceIndex) override {
        ++registerLocalMemAllocCalled;
        return DrmMemoryManager::registerLocalMemAlloc(allocation, rootDeviceIndex);
    }

    void unregisterAllocation(GraphicsAllocation *allocation) override {
        ++unregisterAllocationCalled;
        DrmMemoryManager::unregisterAllocation(allocation);
    }

    uint32_t acquireGpuRangeCalledTimes = 0u;
    uint32_t acquireGpuRangeWithCustomAlignmenCalledTimes = 0u;
    size_t acquireGpuRangeWithCustomAlignmenPassedAlignment = 0u;
    size_t computeStorageInfoMemoryBanksCalled = 0u;
    size_t registerSysMemAllocCalled = 0u;
    bool failRegisterSysMemAlloc = false;
    size_t registerLocalMemAllocCalled = 0u;
    size_t unregisterAllocationCalled = 0u;
    ExecutionEnvironment *executionEnvironment = nullptr;
    HeapIndex acquireGpuRangeLastHeapIndex = HeapIndex::totalHeaps;

    BufferObject *createBufferObjectInMemoryRegion(uint32_t rootDeviceIndex, const Gmm &gmm, AllocationType allocationType, uint64_t gpuAddress, size_t size,
                                                   DeviceBitfield memoryBanks, size_t maxOsContextCount, int32_t pairHandle, bool isSystemMemoryPool, bool isUsmHostAllocation, bool deferBacking) override {
        if (createBufferObjectInMemoryRegionCallBase) {
            return DrmMemoryManager::createBufferObjectInMemoryRegion(rootDeviceIndex, gmm, allocationType, gpuAddress, size, memoryBanks, maxOsContextCount, pairHandle, isSystemMemoryPool, isUsmHostAllocation, deferBacking);
        }
        // Create a mock BufferObject for testing
        auto &drm = this->getDrm(rootDeviceIndex);
        auto bo = new (std::nothrow) MockBufferObject(rootDeviceIndex, &drm);
        if (bo) {
            bo->setSize(size);
            bo->setAddress(gpuAddress);
        }
        createBufferObjectInMemoryRegionCallCount++;
        return bo;
    }
    bool createBufferObjectInMemoryRegionCallBase = true; // Default to calling the base class
    uint32_t createBufferObjectInMemoryRegionCallCount = 0u;

    DrmAllocation *createAllocWithAlignment(const AllocationData &allocationData, size_t size, size_t alignment, size_t alignedSize, uint64_t gpuAddress) override {
        passedAlignment = alignment;
        return DrmMemoryManager::createAllocWithAlignment(allocationData, size, alignment, alignedSize, gpuAddress);
    }
    size_t passedAlignment = 0;

    BufferObjects createBufferObjectsForNonSvmHostPtr(size_t realAllocationSize, const void *alignedPtr, uint64_t gpuVirtualAddress, const AllocationData &allocationData, uint32_t rootDeviceIndex, uint8_t patIndex, size_t alignedSize) override {
        createBufferObjectsForNonSvmHostPtrCallCount++;
        if (createBufferObjectsForNonSvmHostPtrCallBase) {
            return DrmMemoryManager::createBufferObjectsForNonSvmHostPtr(realAllocationSize, alignedPtr, gpuVirtualAddress, allocationData, rootDeviceIndex, patIndex, alignedSize);
        }
        BufferObjects bos;
        auto bo = new (std::nothrow) MockBufferObject(rootDeviceIndex, &this->getDrm(rootDeviceIndex));
        if (bo) {
            bo->setSize(alignedSize);
            bo->setAddress(gpuVirtualAddress);
            bos.push_back(bo);
        }
        return bos;
    }
    bool createBufferObjectsForNonSvmHostPtrCallBase = true;
    uint32_t createBufferObjectsForNonSvmHostPtrCallCount = 0u;

  protected:
    std::mutex unreferenceMtx;
    std::mutex releaseGpuRangeMtx;
    std::mutex alignedFreeWrapperMtx;
    std::mutex callsToCloseSharedHandleMtx;
};

struct MockDrmGemCloseWorker : DrmGemCloseWorker {
    using DrmGemCloseWorker::DrmGemCloseWorker;

    void close(bool blocking) override {
        wasBlocking = blocking;
        DrmGemCloseWorker::close(blocking);
    }
    bool wasBlocking = false;
};

struct MockDrmMemoryManager : DrmMemoryManager {
    using BaseClass = DrmMemoryManager;
    using DrmMemoryManager::DrmMemoryManager;
    using DrmMemoryManager::gemCloseWorker;
    using DrmMemoryManager::mmapFunction;
    using DrmMemoryManager::munmapFunction;
    SubmissionStatus emitPinningRequestForBoContainer(BufferObject **bo, uint32_t boCount, uint32_t rootDeviceIndex) const override {
        this->emitPinningRequestForBoContainerCalled++;
        this->emitPinningRequestForBoContainerBos.assign(bo, bo + boCount);
        if (this->emitPinningRequestForBoContainerCallBase) {
            return BaseClass::emitPinningRequestForBoContainer(bo, boCount, rootDeviceIndex);
        }
        return this->emitPinningRequestForBoContainerResult;
    }
    SubmissionStatus emitPinningRequestForBoContainerResult = SubmissionStatus::success;
    bool emitPinningRequestForBoContainerCallBase = true;
    mutable uint32_t emitPinningRequestForBoContainerCalled = 0u;
    mutable std::vector<BufferObject *> emitPinningRequestForBoContainerBos;

    int getImportHandleFromReservedHandleData(void *reservedHandleData, uint32_t rootDeviceIndex) override {
        if (getImportHandleFromReservedHandleDataCallBase) {
            return DrmMemoryManager::getImportHandleFromReservedHandleData(reservedHandleData, rootDeviceIndex);
        }
        getImportHandleFromReservedHandleDataCallCount++;
        return getImportHandleFromReservedHandleDataReturnValue;
    }
    bool getImportHandleFromReservedHandleDataCallBase = true; // Default to calling the base class
    uint32_t getImportHandleFromReservedHandleDataCallCount = 0u;
    int getImportHandleFromReservedHandleDataReturnValue = -1;

    BufferObject *createBufferObjectInMemoryRegion(uint32_t rootDeviceIndex, const Gmm &gmm, AllocationType allocationType, uint64_t gpuAddress, size_t size,
                                                   DeviceBitfield memoryBanks, size_t maxOsContextCount, int32_t pairHandle, bool isSystemMemoryPool, bool isUsmHostAllocation, bool deferBacking) override {
        if (createBufferObjectInMemoryRegionCallBase) {
            return DrmMemoryManager::createBufferObjectInMemoryRegion(rootDeviceIndex, gmm, allocationType, gpuAddress, size, memoryBanks, maxOsContextCount, pairHandle, isSystemMemoryPool, isUsmHostAllocation, deferBacking);
        }
        // Create a mock BufferObject for testing
        auto &drm = this->getDrm(rootDeviceIndex);
        auto bo = new (std::nothrow) MockBufferObject(rootDeviceIndex, &drm);
        if (bo) {
            bo->setSize(size);
            bo->setAddress(gpuAddress);
        }
        createBufferObjectInMemoryRegionCallCount++;
        return bo;
    }
    bool createBufferObjectInMemoryRegionCallBase = true; // Default to calling the base class
    uint32_t createBufferObjectInMemoryRegionCallCount = 0u;
};

} // namespace NEO
