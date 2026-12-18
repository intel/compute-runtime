/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/source/device/sub_device_ids_vec.h"
#include "shared/source/helpers/common_types.h"
#include "shared/source/helpers/constants.h"
#include "shared/source/helpers/device_bitfield.h"
#include "shared/source/helpers/engine_control.h"
#include "shared/source/helpers/engine_node_helper.h"
#include "shared/source/helpers/memory_properties_flags.h"
#include "shared/source/memory_manager/address_range.h"
#include "shared/source/memory_manager/alignment_selector.h"
#include "shared/source/memory_manager/definitions/storage_info.h"
#include "shared/source/memory_manager/engine_completion_snapshot.h"
#include "shared/source/memory_manager/graphics_allocation.h"
#include "shared/source/memory_manager/host_ptr_defines.h"
#include "shared/source/memory_manager/memadvise_flags.h"
#include "shared/source/memory_manager/unified_memory_reuse.h"
#include "shared/source/os_interface/os_memory.h"
#include "shared/source/os_interface/product_helper.h"
#include "shared/source/utilities/mockable_virtual_defaults.h"
#include "shared/source/utilities/stackvec.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace NEO {

enum class ExternalMemoryType;

class AllocationsList;
class SVMAllocsManager;
class SvmMapBasedAllocationTracker;
struct SvmAllocationData;
class Device;
class MultiGraphicsAllocation;
class CpuPageFaultManager;
class GfxPartition;
struct ImageInfo;
struct AllocationData;
class GmmHelper;
enum class DriverModelType;
enum class AtomicAccessMode : uint32_t;
enum class HeapIndex : uint32_t;
struct AllocationProperties;
class LocalMemoryUsageBankSelector;
class DeferredDeleter;
class ExecutionEnvironment;
class Gmm;
class HostPtrManager;
class OsContext;
class PrefetchManager;
class HeapAllocator;
struct HeapAssigner;

using MultiDeviceEngineControlContainer = StackVec<EngineControlContainer, 6u>;

struct AlignedMallocRestrictions {
    uintptr_t minAddress;
};

struct PhysicalMemoryAllocation {
    GraphicsAllocation *allocation;
    Device *device;
    uint32_t ipcHandleTypeFlags = 0;
};

struct MemoryMappedRange {
    const void *ptr;
    size_t size;
    PhysicalMemoryAllocation mappedAllocation;
    // The ze_physical_mem_handle_t this mapping targets. Opaque - the physical allocation it names may
    // already have been destroyed, so it must only ever be compared, never dereferenced.
    void *physicalHandle = nullptr;
    // Offset passed to zeVirtualMemMap; carried per chunk by range IPC export.
    uint64_t mappedPhysicalOffset = 0;
    MemoryFlags flags = {};
};

struct VirtualMemoryReservation {
    AddressRange virtualAddressRange;
    MemoryFlags flags;
    std::map<void *, MemoryMappedRange *> mappedAllocations;
    RootDeviceIndicesContainer rootDeviceIndices;
    bool isSvmReservation;
    size_t reservationSize;
    uint64_t reservationBase;
    size_t reservationTotalSize;
    // Bytes below virtualAddressRange backing a folded offset; only the part beyond foldHeadroomSize is claimed.
    size_t foldPrefixSize = 0u;
    size_t foldHeadroomSize = 0u;
    // Never decreased; every insert into mappedAllocations must raise it, as overlap scans start this far before a range.
    size_t largestMappedRangeSize = 0u;
};

struct CustomHeapAllocatorConfig {
    HeapAllocator *allocator = nullptr;
    uint64_t gpuVaBase = std::numeric_limits<uint64_t>::max();
};

constexpr size_t paddingBufferSize = 2 * MemoryConstants::megaByte;

struct PeerAllocationDeps {
    std::function<void *(Device *peerDevice, uint64_t handle, AllocationType allocationType,
                         void *basePointer, GraphicsAllocation **pAlloc,
                         SvmAllocationData &importedAllocData, bool compressedMemory)>
        importFd;
    std::function<void *(Device *peerDevice, const std::vector<osHandle> &handles,
                         void *basePointer, GraphicsAllocation **pAlloc,
                         SvmAllocationData &importedAllocData, bool compressedMemory)>
        importFds;
    // Returns false when the source allocation could not be decompressed.
    std::function<bool(GraphicsAllocation *sourceAllocation)> decompressP2P;
    bool reservedHandleDataAvailable = false;
};

namespace MemoryTransferHelper {
bool transferMemoryToAllocation(bool useBlitter, const Device &device, GraphicsAllocation *dstAllocation, size_t dstOffset, const void *srcMemory, size_t srcSize);
bool transferMemoryFromAllocation(bool useBlitter, const Device &device, GraphicsAllocation *srcAllocation, size_t srcOffset, void *dstMemory, size_t size);
bool transferMemoryToAllocationBanks(bool useBlitter, const Device &device, GraphicsAllocation *dstAllocation, size_t dstOffset, const void *srcMemory,
                                     size_t srcSize, DeviceBitfield dstMemoryBanks);
bool memsetAllocation(bool useBlitter, const Device &device, GraphicsAllocation *dstAllocation, size_t dstOffset,
                      int value, size_t size);
} // namespace MemoryTransferHelper

struct OsHandleData {
    osHandle handle;
    uint32_t arrayIndex;
    uint32_t parentProcessId = 0;
    uint64_t physicalOffset = 0;

    OsHandleData(uint64_t handle, uint32_t arrayIndex = 0) : handle(static_cast<osHandle>(handle)), arrayIndex(arrayIndex) {};
    OsHandleData(void *handle, uint32_t arrayIndex = 0) : handle(toOsHandle(handle)), arrayIndex(arrayIndex) {};
    OsHandleData(osHandle handle, uint32_t arrayIndex = 0) : handle(handle), arrayIndex(arrayIndex) {};
};

class MemoryManager {
  public:
    enum AllocationStatus {
        Success = 0,
        Error,
        InvalidHostPointer,
        RetryInNonDevicePool,
        InvalidName
    };

    using OsHandleData = NEO::OsHandleData;

    MemoryManager(ExecutionEnvironment &executionEnvironment);
    bool isInitialized() const { return initialized; }

    virtual ~MemoryManager();
    MOCKABLE_VIRTUAL void *allocateSystemMemory(size_t size, size_t alignment);

    virtual void addAllocationToHostPtrManager(GraphicsAllocation *memory) = 0;
    virtual void removeAllocationFromHostPtrManager(GraphicsAllocation *memory) = 0;

    MOCKABLE_VIRTUAL GraphicsAllocation *allocateGraphicsMemoryWithProperties(const AllocationProperties &properties) {
        return allocateGraphicsMemoryInPreferredPool(properties, nullptr);
    }

    MOCKABLE_VIRTUAL GraphicsAllocation *allocateGraphicsMemoryWithProperties(const AllocationProperties &properties, const void *ptr) {
        return allocateGraphicsMemoryInPreferredPool(properties, ptr);
    }

    GraphicsAllocation *allocateInternalGraphicsMemoryWithHostCopy(uint32_t rootDeviceIndex, DeviceBitfield bitField, const void *ptr, size_t size);

    MOCKABLE_VIRTUAL GraphicsAllocation *allocateGraphicsMemoryInPreferredPool(const AllocationProperties &properties, const void *hostPtr);
    MOCKABLE_VIRTUAL GraphicsAllocation *allocatePhysicalGraphicsMemory(const AllocationProperties &properties);
    virtual GraphicsAllocation *createPhysicalGraphicsMemoryFromSharedHandle(const OsHandleData &osHandleData, const AllocationProperties &properties) { return nullptr; }

    virtual bool verifyHandle(osHandle handle, uint32_t rootDeviceIndex, bool) { return true; }
    virtual bool isNTHandle(osHandle handle, uint32_t rootDeviceIndex) { return false; }
    virtual GraphicsAllocation *createGraphicsAllocationFromMultipleSharedHandles(const std::vector<osHandle> &handles, AllocationProperties &properties, bool requireSpecificBitness, bool isHostIpcAllocation, bool reuseSharedAllocation, void *mapPointer) = 0;
    // Host reserved-memory range import: host USM uses CPU mmap and cannot go through the device merge above. Unsupported on non-DRM back-ends.
    virtual GraphicsAllocation *createHostAllocationFromMultipleSharedHandles(const std::vector<osHandle> &handles, AllocationProperties &properties, const std::vector<uint64_t> &physicalOffsets, bool reuseSharedAllocation) { return nullptr; }
    virtual GraphicsAllocation *createGraphicsAllocationFromSharedHandle(const OsHandleData &osHandleData, const AllocationProperties &properties, bool requireSpecificBitness, bool isHostIpcAllocation, bool reuseSharedAllocation, void *mapPointer) = 0;
    virtual GraphicsAllocation *createGraphicsAllocationFromSharedName(const void *name, ExternalMemoryType type, const OsHandleData &osHandleData, const AllocationProperties &properties, bool reuseSharedAllocation, AllocationStatus &status);
    virtual std::unique_ptr<MultiGraphicsAllocation> createMultiGraphicsAllocationFromSharedHandle(const OsHandleData &osHandleData, std::span<const AllocationProperties> properties, bool reuseSharedAllocation);
    virtual void closeSharedHandle(GraphicsAllocation *graphicsAllocation) {};
    virtual void closeInternalHandle(uint64_t &handle, uint32_t handleId, GraphicsAllocation *graphicsAllocation) {};
    virtual void closeInternalHandleWithReservedData(uint64_t &handle, uint32_t handleId, GraphicsAllocation *graphicsAllocation, void *reservedHandleData) { closeInternalHandle(handle, handleId, graphicsAllocation); };
    // Returns a new DMA-BUF fd owned by the caller, or -1; the allocation does not cache or close it.
    virtual int obtainDmaBufFd(GraphicsAllocation &graphicsAllocation) { return -1; }

    MOCKABLE_VIRTUAL void *importFdHandle(Device *neoDevice,
                                          SVMAllocsManager *svmAllocsManager,
                                          uint64_t handle,
                                          AllocationType allocationType,
                                          bool isHostIpcAllocation,
                                          void *basePointer,
                                          GraphicsAllocation **pAlloc,
                                          SvmAllocationData &importedAllocData,
                                          bool compressedMemory,
                                          bool uncachedBias,
                                          uint64_t physicalOffset);

    MOCKABLE_VIRTUAL void *importFdHandles(Device *neoDevice,
                                           SVMAllocsManager *svmAllocsManager,
                                           const std::vector<osHandle> &handles,
                                           void *basePointer,
                                           GraphicsAllocation **pAlloc,
                                           SvmAllocationData &importedAllocData,
                                           bool compressedMemory,
                                           bool uncachedBias,
                                           const std::vector<uint64_t> &physicalOffsets);

    bool isRemoteResourceNeeded(const SvmAllocationData &allocData, Device *device) const;

    GraphicsAllocation *getOrImportPeerAllocation(Device *device,
                                                  SVMAllocsManager *svmAllocsManager,
                                                  SvmMapBasedAllocationTracker &storage,
                                                  SvmAllocationData *allocData,
                                                  void *basePtr,
                                                  uintptr_t *peerGpuAddress,
                                                  SvmAllocationData **peerAllocData,
                                                  bool decompressP2PAllocation,
                                                  const PeerAllocationDeps &deps);

    virtual bool mapAuxGpuVA(GraphicsAllocation *graphicsAllocation);

    void *lockResource(GraphicsAllocation *graphicsAllocation);
    void unlockResource(GraphicsAllocation *graphicsAllocation);
    virtual bool isCpuMappingCoherent(const GraphicsAllocation &graphicsAllocation) const { return true; }

    void cleanGraphicsMemoryCreatedFromHostPtr(GraphicsAllocation *);

    MOCKABLE_VIRTUAL void *createMultiGraphicsAllocationInSystemMemoryPool(RootDeviceIndicesContainer &rootDeviceIndices, const AllocationProperties &properties, MultiGraphicsAllocation &multiGraphicsAllocation, void *ptr);
    MOCKABLE_VIRTUAL void *createMultiGraphicsAllocationInSystemMemoryPool(RootDeviceIndicesContainer &rootDeviceIndices, const AllocationProperties &properties, MultiGraphicsAllocation &multiGraphicsAllocation) {
        return createMultiGraphicsAllocationInSystemMemoryPool(rootDeviceIndices, properties, multiGraphicsAllocation, nullptr);
    }
    virtual std::optional<uint32_t> getRootDeviceIndexClosestToPreferredNumaNode(const RootDeviceIndicesContainer &rootDeviceIndices) { return std::nullopt; }
    virtual GraphicsAllocation *createGraphicsAllocationFromExistingStorage(AllocationProperties &properties, void *ptr, MultiGraphicsAllocation &multiGraphicsAllocation);

    virtual AllocationStatus populateOsHandles(OsHandleStorage &handleStorage, uint32_t rootDeviceIndex) = 0;
    virtual void cleanOsHandles(OsHandleStorage &handleStorage, uint32_t rootDeviceIndex) = 0;

    void freeSystemMemory(void *ptr);

    virtual void freeGraphicsMemoryImpl(GraphicsAllocation *gfxAllocation) = 0;
    virtual void freeGraphicsMemoryImpl(GraphicsAllocation *gfxAllocation, bool isImportedAllocation) = 0;
    MOCKABLE_VIRTUAL void freeGraphicsMemory(GraphicsAllocation *gfxAllocation);
    MOCKABLE_VIRTUAL void freeGraphicsMemory(GraphicsAllocation *gfxAllocation, bool isImportedAllocation);
    virtual void handleFenceCompletion(GraphicsAllocation *allocation) {};
    virtual void removeAllocationFromDownloadAllocationsInCsr(GraphicsAllocation *alloc) {};

    void checkGpuUsageAndDestroyGraphicsAllocations(GraphicsAllocation *gfxAllocation);

    virtual uint64_t getSystemSharedMemory(uint32_t rootDeviceIndex) = 0;
    virtual uint64_t getLocalMemorySize(uint32_t rootDeviceIndex, uint32_t deviceBitfield) = 0;
    virtual double getPercentOfGlobalMemoryAvailable(uint32_t rootDeviceIndex) = 0;

    virtual uint64_t getCurrentUsedLocalMemorySize(uint32_t rootDeviceIndex, uint32_t deviceBitfield) = 0;
    virtual uint64_t getCurrentUsedSystemSharedMemorySize(uint32_t rootDeviceIndex) = 0;
    virtual bool isMemoryBackingGuaranteed(const GraphicsAllocation &graphicsAllocation) const { return true; }

    uint64_t getMaxApplicationAddress() { return is64bit ? MemoryConstants::max64BitAppAddress : MemoryConstants::max32BitAppAddress; };
    MOCKABLE_VIRTUAL uint64_t getInternalHeapBaseAddress(uint32_t rootDeviceIndex, bool useLocalMemory);
    uint64_t getExternalHeapBaseAddress(uint32_t rootDeviceIndex, bool useLocalMemory);

    bool peek64kbPagesEnabled(uint32_t rootDeviceIndex) const;

    DeferredDeleter *getDeferredDeleter() const {
        return deferredDeleter.get();
    }

    MOCKABLE_VIRTUAL CpuPageFaultManager *getPageFaultManager() const {
        return pageFaultManager.get();
    }

    void initPageFaultManager();

    PrefetchManager *getPrefetchManager() const {
        return prefetchManager.get();
    }

    void waitForDeletions();
    void freeRemainingAllocations();
    MOCKABLE_VIRTUAL void waitForEnginesCompletion(GraphicsAllocation &graphicsAllocation);
    MOCKABLE_VIRTUAL bool allocInUse(GraphicsAllocation &graphicsAllocation);
    MOCKABLE_VIRTUAL void captureEngineCompletionSnapshot(GraphicsAllocation &graphicsAllocation, EngineCompletionSnapshot &snapshot);
    void cleanTemporaryAllocationListOnAllEngines(bool waitForCompletion);

    bool isAsyncDeleterEnabled() const;
    bool isLocalMemorySupported(uint32_t rootDeviceIndex) const;
    bool isSystemMemoryPreferred(const AllocationProperties &properties);
    virtual bool isMemoryBudgetExhausted() const;

    virtual bool hasPageFaultsEnabled(const Device &neoDevice) { return false; }
    virtual bool isKmdMigrationAvailable(uint32_t rootDeviceIndex) { return false; }
    virtual size_t getLargeHostAllocationAlignment(uint32_t rootDeviceIndex) const { return MemoryConstants::pageSize2M; }

    virtual AlignedMallocRestrictions *getAlignedMallocRestrictions() {
        return nullptr;
    }

    virtual void registerIpcExportedAllocation(GraphicsAllocation *graphicsAllocation) {}

    MOCKABLE_VIRTUAL void *alignedMallocWrapper(size_t bytes, size_t alignment);

    MOCKABLE_VIRTUAL void alignedFreeWrapper(void *ptr);

    MOCKABLE_VIRTUAL bool isHostPointerTrackingEnabled(uint32_t rootDeviceIndex);

    void setForceNonSvmForExternalHostPtr(bool mode) {
        forceNonSvmForExternalHostPtr = mode;
    }

    const ExecutionEnvironment &peekExecutionEnvironment() const { return executionEnvironment; }

    MOCKABLE_VIRTUAL OsContext *createAndRegisterOsContext(CommandStreamReceiver *commandStreamReceiver,
                                                           const EngineDescriptor &engineDescriptor);
    MOCKABLE_VIRTUAL OsContext *createAndRegisterSecondaryOsContext(const OsContext *primaryContext, CommandStreamReceiver *commandStreamReceiver,
                                                                    const EngineDescriptor &engineDescriptor);
    MOCKABLE_VIRTUAL void releaseSecondaryOsContexts(uint32_t rootDeviceIndex);

    const EngineControlContainer &getRegisteredEngines(uint32_t rootDeviceIndex) const { return allRegisteredEngines[rootDeviceIndex]; }
    const MultiDeviceEngineControlContainer &getRegisteredEngines() const { return allRegisteredEngines; }
    void setNewResourceBoundOnRegisteredEngines(uint32_t rootDeviceIndex) const;
    const EngineControl *getRegisteredEngineForCsr(CommandStreamReceiver *commandStreamReceiver);
    void unregisterEngineForCsr(CommandStreamReceiver *commandStreamReceiver);
    void registerInstructionCacheFlushForAllocation(uint32_t rootDeviceIndex, const GraphicsAllocation &allocation);

    virtual void drainGemCloseWorker() const {};

    HostPtrManager *getHostPtrManager() const { return hostPtrManager.get(); }
    void setDefaultEngineIndex(uint32_t rootDeviceIndex, uint32_t engineIndex) { defaultEngineIndex[rootDeviceIndex] = engineIndex; }
    OsContext *getDefaultEngineContext(uint32_t rootDeviceIndex, DeviceBitfield subdevicesBitfield);

    virtual bool copyMemoryToAllocation(GraphicsAllocation *graphicsAllocation, size_t destinationOffset, const void *memoryToCopy, size_t sizeToCopy);
    virtual bool copyMemoryToAllocationBanks(GraphicsAllocation *graphicsAllocation, size_t destinationOffset, const void *memoryToCopy, size_t sizeToCopy, DeviceBitfield handleMask);
    virtual bool memsetAllocation(GraphicsAllocation *graphicsAllocation, size_t destinationOffset, int value, size_t sizeToSet);
    virtual bool memsetAllocationBanks(GraphicsAllocation *graphicsAllocation, size_t destinationOffset, int value, size_t sizeToSet, DeviceBitfield handleMask);
    HeapIndex selectHeap(const GraphicsAllocation *allocation, bool hasPointer, bool useFrontWindow);
    static std::unique_ptr<MemoryManager> createMemoryManager(ExecutionEnvironment &executionEnvironment, DriverModelType driverModel);
    virtual void *reserveCpuAddressRange(size_t size, uint32_t rootDeviceIndex) { return nullptr; };
    virtual void releaseReservedCpuAddressRange(void *reserved, size_t size, uint32_t rootDeviceIndex) {};
    GfxPartition *getGfxPartition(uint32_t rootDeviceIndex) { return gfxPartitions.at(rootDeviceIndex).get(); }
    GmmHelper *getGmmHelper(uint32_t rootDeviceIndex);
    virtual AddressRange reserveGpuAddress(const uint64_t requiredStartAddress, size_t size, const RootDeviceIndicesContainer &rootDeviceIndices, uint32_t *reservedOnRootDeviceIndex) = 0;
    virtual AddressRange reserveGpuAddressOnHeap(const uint64_t requiredStartAddress, size_t size, const RootDeviceIndicesContainer &rootDeviceIndices, uint32_t *reservedOnRootDeviceIndex, HeapIndex heap, size_t alignment) = 0;
    virtual size_t selectAlignmentAndHeap(size_t size, HeapIndex *heap) = 0;
    virtual size_t selectAlignmentAndHeap(const uint64_t requiredStartAddress, size_t size, HeapIndex *heap) = 0;
    virtual size_t getVirtualMemoryGranularity(size_t size) {
        HeapIndex heap{};
        return this->selectAlignmentAndHeap(size, &heap);
    }
    virtual void freeGpuAddress(AddressRange addressRange, uint32_t rootDeviceIndex) = 0;
    virtual AddressRange reserveGpuAddressOnRootDevices(const uint64_t requiredStartAddress, size_t size, const RootDeviceIndicesContainer &rootDeviceIndices, RootDeviceIndicesContainer &reservedOnRootDeviceIndices, HeapIndex heap, size_t alignment);
    virtual void freeGpuAddressOnRootDevices(AddressRange addressRange, const RootDeviceIndicesContainer &rootDeviceIndices);
    virtual int getImportHandleFromReservedHandleData(void *reservedHandleData, uint32_t rootDeviceIndex) {
        return -1;
    };
    virtual bool isReservedHandleDataExportUnsupported(uint32_t rootDeviceIndex) const { return false; }
    virtual bool isRemoteReadAllowedForReservedHandleData(const void *reservedHandleData, uint32_t rootDeviceIndex) { return true; }
    virtual bool isReservedHandleDataExporterRemote(const void *reservedHandleData, uint32_t rootDeviceIndex) { return false; }
    virtual AddressRange reserveCpuAddress(const uint64_t requiredStartAddress, size_t size) = 0;
    AddressRange reserveCpuAddressWithZeroBaseRetry(const uint64_t requiredStartAddress, size_t size);
    virtual void freeCpuAddress(AddressRange addressRange) = 0;
    virtual bool isPhysicalHostMemoryOffsetFoldRequired(uint32_t rootDeviceIndex) { return false; }
    virtual bool appliesVirtualMemoryAccessFlags(const GraphicsAllocation &physicalAllocation) { return false; }
    virtual bool allowsPeerImportOfVirtualMemory(const GraphicsAllocation &mappedAllocation, const MemoryFlags &access) { return true; }
    // Re-applies access flags to a live mapping in place, so the mapping allocation that kernels and
    // command lists may already reference stays valid.
    virtual bool updatePhysicalDeviceMemoryMappingAccess(GraphicsAllocation &mappedAllocation, uint64_t gpuRange, const MemoryFlags *memoryFlags, size_t offset) { return true; }
    virtual bool reserveExactCpuAddress(uint64_t requiredStartAddress, size_t size) { return false; }
    static HeapIndex selectInternalHeap(bool useLocalMemory);
    static HeapIndex selectExternalHeap(bool useLocalMemory);

    static uint32_t maxOsContextCount;
    virtual void commonCleanup() {};
    virtual bool isCpuCopyRequired(const void *ptr) { return false; }
    virtual bool isWCMemory(const void *ptr) { return false; }
    virtual bool isHostMemoryMappable(const void *ptr, size_t size, bool writable) { return true; }
    virtual bool isCachelineMisalignedHostMemoryMappable(uint32_t rootDeviceIndex) const { return true; }

    virtual AllocationStatus registerSysMemAlloc(GraphicsAllocation *allocation);
    virtual AllocationStatus registerLocalMemAlloc(GraphicsAllocation *allocation, uint32_t rootDeviceIndex);

    virtual bool setMemAdvise(GraphicsAllocation *gfxAllocation, MemAdviseFlags flags, uint32_t rootDeviceIndex) {
        gfxAllocation->setMemAdviseFlags(flags);
        return true;
    }
    virtual bool setSharedSystemMemAdvise(const void *ptr, const size_t size, MemAdvise memAdviseOp, Device &callingDevice, Device &targetDevice) { return true; }
    virtual bool setMemPrefetch(GraphicsAllocation *gfxAllocation, SubDeviceIdsVec &subDeviceIds, uint32_t rootDeviceIndex) { return true; }
    virtual bool prefetchSharedSystemAlloc(const void *ptr, const size_t size, SubDeviceIdsVec &subDeviceIds, uint32_t rootDeviceIndex) { return true; }
    virtual bool setAtomicAccess(GraphicsAllocation *gfxAllocation, size_t size, AtomicAccessMode mode, uint32_t rootDeviceIndex) { return true; }
    virtual bool setSharedSystemAtomicAccess(const void *ptr, const size_t size, AtomicAccessMode mode, SubDeviceIdsVec &subDeviceIds, uint32_t rootDeviceIndex) { return true; }
    virtual AtomicAccessMode getSharedSystemAtomicAccess(const void *ptr, const size_t size, SubDeviceIdsVec &subDeviceIds, uint32_t rootDeviceIndex) { return AtomicAccessMode::none; }
    bool isExternalAllocation(AllocationType allocationType);
    LocalMemoryUsageBankSelector *getLocalMemoryUsageBankSelector(AllocationType allocationType, uint32_t rootDeviceIndex);

    bool isLocalMemoryUsedForIsa(uint32_t rootDeviceIndex);

    virtual void releaseDeviceSpecificMemResources(uint32_t rootDeviceIndex) {};
    virtual void createDeviceSpecificMemResources(uint32_t rootDeviceIndex) {};
    virtual void releaseDeviceSpecificGfxPartition(uint32_t rootDeviceIndex) {};
    virtual bool reInitDeviceSpecificGfxPartition(uint32_t rootDeviceIndex) { return true; };

    void reInitLatestContextId() {
        latestContextId = std::numeric_limits<uint32_t>::max();
    }

    virtual bool allowIndirectAllocationsAsPack(uint32_t rootDeviceIndex) {
        return true;
    }

    virtual void bindAllocationsInDefaultContext(uint32_t rootDeviceIndex, std::span<GraphicsAllocation *> allocations);

    bool isKernelBinaryReuseEnabled();

    struct KernelAllocationInfo {
        KernelAllocationInfo(GraphicsAllocation *allocation, uint32_t reuseCounter) : kernelAllocation(allocation), reuseCounter(reuseCounter) {}

        GraphicsAllocation *kernelAllocation;
        uint32_t reuseCounter;
    };

    std::unordered_map<std::string, KernelAllocationInfo> &getKernelAllocationMap() { return this->kernelAllocationMap; };
    [[nodiscard]] std::unique_lock<std::mutex> lockKernelAllocationMap() { return std::unique_lock<std::mutex>(this->kernelAllocationMutex); };
    std::map<void *, VirtualMemoryReservation *> &getVirtualMemoryReservationMap() { return this->virtualMemoryReservationMap; };
    [[nodiscard]] MOCKABLE_VIRTUAL std::unique_lock<std::mutex> lockVirtualMemoryReservationMap() { return std::unique_lock<std::mutex>(this->virtualMemoryReservationMapMutex); };
    std::map<void *, PhysicalMemoryAllocation *> &getPhysicalMemoryAllocationMap() { return this->physicalMemoryAllocationMap; };
    [[nodiscard]] std::unique_lock<std::mutex> lockPhysicalMemoryAllocationMap() { return std::unique_lock<std::mutex>(this->physicalMemoryAllocationMapMutex); };
    virtual bool mapPhysicalDeviceMemoryToVirtualMemory(MultiGraphicsAllocation &multiGraphicsAllocation, GraphicsAllocation *physicalAllocation, uint64_t gpuRange, size_t bufferSize, const MemoryFlags *memoryflags, size_t offset) = 0;
    virtual bool mapPhysicalHostMemoryToVirtualMemory(RootDeviceIndicesContainer &rootDeviceIndices, MultiGraphicsAllocation &multiGraphicsAllocation, GraphicsAllocation *physicalAllocation, uint64_t gpuRange, size_t bufferSize, size_t offset, bool isSvmReservation) = 0;
    virtual bool unMapPhysicalDeviceMemoryFromVirtualMemory(MultiGraphicsAllocation &multiGraphicsAllocation, GraphicsAllocation *physicalAllocation, uint64_t gpuRange, size_t bufferSize, OsContext *osContext) = 0;
    virtual bool unMapPhysicalHostMemoryFromVirtualMemory(MultiGraphicsAllocation &multiGraphicsAllocation, GraphicsAllocation *physicalAllocation, uint64_t gpuRange, size_t bufferSize, bool isSvmReservation) = 0;
    virtual bool mapPhysicalDeviceMemoryToPeerVirtualMemory(const RootDeviceIndicesContainer &peerRootDeviceIndices, MultiGraphicsAllocation &multiGraphicsAllocation, GraphicsAllocation *physicalAllocation, uint64_t gpuRange, size_t bufferSize, const MemoryFlags *memoryFlags, size_t offset) { return true; }
    // False when one GEM handle cannot be placed at several VAs at once, i.e. vm_bind is unavailable.
    virtual bool supportsPhysicalDeviceMemoryMultiMapping(uint32_t rootDeviceIndex) const { return true; }
    void releaseParkedPhysicalMemoryMappings(uint64_t rangeStart, uint64_t rangeEnd);
    bool allocateBindlessSlot(GraphicsAllocation *allocation);
    static uint64_t adjustToggleBitFlagForGpuVa(AllocationType inputAllocationType, uint64_t gpuAddress);
    virtual bool isCompressionSupportedForShareable(bool isShareable) { return true; }

    size_t getUsedLocalMemorySize(uint32_t rootDeviceIndex) const { return localMemAllocsSize[rootDeviceIndex]; }
    size_t getUsedSystemMemorySize() const { return sysMemAllocsSize; }
    uint32_t getFirstContextIdForRootDevice(uint32_t rootDeviceIndex);

    virtual void getExtraDeviceProperties(uint32_t rootDeviceIndex, uint32_t *moduleId, uint16_t *serverType) { return; }

    void initUsmReuseLimits();
    UsmReuseInfo usmReuseInfo;
    LocalMemAllocationMode usmDeviceAllocationMode = LocalMemAllocationMode::hwDefault;
    bool isLocalOnlyAllocationMode() const { return usmDeviceAllocationMode == LocalMemAllocationMode::localOnly; }
    static bool isUsmDeviceAllocationType(AllocationType allocationType) { return allocationType == AllocationType::buffer || allocationType == AllocationType::svmGpu; }

    bool shouldLimitAllocationsReuse() const {
        return shouldLimitAllocationsReuse(0u);
    }
    bool shouldLimitAllocationsReuse(size_t additionalSize) const {
        return getUsedSystemMemorySize() + additionalSize >= usmReuseInfo.getLimitAllocationsReuseThreshold();
    }

    void addCustomHeapAllocatorConfig(AllocationType allocationType, bool isFrontWindowPool, uint32_t rootDeviceIndex, const CustomHeapAllocatorConfig &config);
    std::optional<std::reference_wrapper<CustomHeapAllocatorConfig>> getCustomHeapAllocatorConfig(AllocationType allocationType, bool isFrontWindowPool, uint32_t rootDeviceIndex);
    void removeCustomHeapAllocatorConfig(AllocationType allocationType, bool isFrontWindowPool, uint32_t rootDeviceIndex);

    void storeTemporaryAllocation(std::unique_ptr<GraphicsAllocation> &&gfxAllocation, uint32_t osContextId, TaskCountType taskCount);
    void cleanTemporaryAllocations(const CommandStreamReceiver &csr, TaskCountType waitTaskCount);
    std::unique_ptr<GraphicsAllocation> obtainTemporaryAllocationWithPtr(CommandStreamReceiver *csr, size_t requiredSize, const void *requiredPtr, AllocationType allocationType);
    std::unique_ptr<GraphicsAllocation> obtainTemporaryAllocationWithPtr(CommandStreamReceiver *csr, size_t requiredSize, const void *requiredPtr, AllocationType allocationType, bool *nonUsmHostPtrPartialOverlapFound, bool writableRequired);
    AllocationsList &getTemporaryAllocationsList() const { return *temporaryAllocations; }
    void destroyPageFaultManager();

  protected:
    struct PhysicalMappingRelease {
        GraphicsAllocation *physicalAllocationToRelease = nullptr;
    };
    // A physical allocation outlives its mappings, which borrow its storage, GMMs and handles: a
    // release requested while mappings remain is carried out by the unmap of the last one.
    void registerPhysicalMemoryMapping(GraphicsAllocation &physicalAllocation);
    // Parking and the count drop happen under one lock: once the count is zero the physical allocation, and
    // with it every parked mapping, may be released by another thread.
    PhysicalMappingRelease parkPhysicalMemoryMapping(GraphicsAllocation &mappedAllocation, uint64_t gpuRange, size_t size);
    void unregisterPhysicalMemoryMapping(GraphicsAllocation &mappedAllocation);
    PhysicalMappingRelease dropLivePhysicalMemoryMappingLocked(GraphicsAllocation &physicalAllocation);
    GraphicsAllocation *takeParkedPhysicalMemoryMapping(GraphicsAllocation &physicalAllocation, uint32_t rootDeviceIndex, uint64_t gpuRange, size_t size);
    bool isLastLivePhysicalMemoryMapping(GraphicsAllocation &physicalAllocation);
    void destroyParkedPhysicalMemoryMappings(GraphicsAllocation &physicalAllocation);
    virtual void destroyParkedPhysicalMemoryMapping(GraphicsAllocation &mappedAllocation);
    void releaseBindlessSlotAndMemoryOperations(GraphicsAllocation &allocation);
    bool deferReleaseOfMappedPhysicalMemory(GraphicsAllocation &physicalAllocation);

    bool getAllocationData(AllocationData &allocationData, const AllocationProperties &properties, const void *hostPtr, const StorageInfo &storageInfo);
    static void overrideAllocationData(AllocationData &allocationData, const AllocationProperties &properties);

    static bool isCopyRequired(ImageInfo &imgInfo, const void *hostPtr);

    bool useNonSvmHostPtrAlloc(const AllocationData &allocationData);
    virtual StorageInfo createStorageInfoFromProperties(const AllocationProperties &properties);

    virtual GraphicsAllocation *createGraphicsAllocation(OsHandleStorage &handleStorage, const AllocationData &allocationData) = 0;
    virtual GraphicsAllocation *allocateGraphicsMemoryForNonSvmHostPtr(const AllocationData &allocationData) = 0;
    GraphicsAllocation *allocateGraphicsMemory(const AllocationData &allocationData);
    virtual GraphicsAllocation *allocateGraphicsMemoryWithHostPtr(const AllocationData &allocationData);
    virtual GraphicsAllocation *allocateGraphicsMemoryWithAlignment(const AllocationData &allocationData) = 0;
    virtual GraphicsAllocation *allocateUSMHostGraphicsMemory(const AllocationData &allocationData) = 0;
    virtual GraphicsAllocation *allocateGraphicsMemory64kb(const AllocationData &allocationData) = 0;
    virtual GraphicsAllocation *allocate32BitGraphicsMemoryImpl(const AllocationData &allocationData) = 0;
    virtual GraphicsAllocation *allocateGraphicsMemoryInDevicePool(const AllocationData &allocationData, AllocationStatus &status) = 0;
    virtual GraphicsAllocation *allocateGraphicsMemoryWithGpuVa(const AllocationData &allocationData) = 0;

    GraphicsAllocation *allocateGraphicsMemoryForImageFromHostPtr(const AllocationData &allocationData);
    MOCKABLE_VIRTUAL GraphicsAllocation *allocateGraphicsMemoryForImage(const AllocationData &allocationData);
    virtual GraphicsAllocation *allocateGraphicsMemoryForImageImpl(const AllocationData &allocationData, std::unique_ptr<Gmm> gmm) = 0;
    virtual GraphicsAllocation *allocateMemoryByKMD(const AllocationData &allocationData) = 0;
    virtual GraphicsAllocation *allocatePhysicalLocalDeviceMemory(const AllocationData &allocationData, AllocationStatus &status) = 0;
    virtual GraphicsAllocation *allocatePhysicalDeviceMemory(const AllocationData &allocationData, AllocationStatus &status) = 0;
    virtual GraphicsAllocation *allocatePhysicalHostMemory(const AllocationData &allocationData, AllocationStatus &status) = 0;
    virtual void *lockResourceImpl(GraphicsAllocation &graphicsAllocation) = 0;
    virtual void unlockResourceImpl(GraphicsAllocation &graphicsAllocation) = 0;
    virtual void freeAssociatedResourceImpl(GraphicsAllocation &graphicsAllocation) { return unlockResourceImpl(graphicsAllocation); };
    virtual void registerAllocationInOs(GraphicsAllocation *allocation) {}
    virtual GfxMemoryAllocationMethod getPreferredAllocationMethod(const AllocationProperties &allocationProperties) const;
    bool isAllocationTypeToCapture(AllocationType type) const;
    void zeroCpuMemoryIfRequested(const AllocationData &allocationData, void *cpuPtr, size_t size);
    void updateLatestContextIdForRootDevice(uint32_t rootDeviceIndex);
    virtual DeviceBitfield computeStorageInfoMemoryBanks(const AllocationProperties &properties, DeviceBitfield preferredBank, DeviceBitfield allBanks);
    virtual bool getLocalOnlyRequired(AllocationType allocationType, const ProductHelper &productHelper, const HardwareInfo &hwInfo, bool preferCompressed) const;

    bool initialized = false;
    bool forceNonSvmForExternalHostPtr = false;
    std::unique_ptr<DeferredDeleter> deferredDeleter;
    bool asyncDeleterEnabled = false;
    std::vector<bool> enable64kbpages;
    std::vector<bool> localMemorySupported;
    std::vector<uint32_t> defaultEngineIndex;
    bool supportsMultiStorageResources = true;
    ExecutionEnvironment &executionEnvironment;
    MultiDeviceEngineControlContainer allRegisteredEngines;
    MultiDeviceEngineControlContainer secondaryEngines;
    std::unique_ptr<HostPtrManager> hostPtrManager;
    std::unique_ptr<AllocationsList> temporaryAllocations;
    uint32_t latestContextId = std::numeric_limits<uint32_t>::max();
    std::map<uint32_t, uint32_t> rootDeviceIndexToContextId; // This map will contain initial value of latestContextId for each rootDeviceIndex
    std::unique_ptr<DeferredDeleter> multiContextResourceDestructor;
    std::vector<std::unique_ptr<GfxPartition>> gfxPartitions;
    std::vector<std::unique_ptr<LocalMemoryUsageBankSelector>> internalLocalMemoryUsageBankSelector;
    std::vector<std::unique_ptr<LocalMemoryUsageBankSelector>> externalLocalMemoryUsageBankSelector;
    std::unique_ptr<CpuPageFaultManager> pageFaultManager;
    std::unique_ptr<PrefetchManager> prefetchManager;
    OSMemory::ReservedCpuAddressRange reservedCpuAddressRange;
    std::vector<std::unique_ptr<HeapAssigner>> heapAssigners;
    AlignmentSelector alignmentSelector = {};
    std::unique_ptr<std::once_flag[]> checkIsaPlacementOnceFlags;
    std::vector<bool> isaInLocalMemory;
    std::unordered_map<std::string, KernelAllocationInfo> kernelAllocationMap;
    std::mutex kernelAllocationMutex;
    std::map<void *, VirtualMemoryReservation *> virtualMemoryReservationMap;
    std::mutex virtualMemoryReservationMapMutex;
    std::map<void *, PhysicalMemoryAllocation *> physicalMemoryAllocationMap;
    std::mutex physicalMemoryAllocationMapMutex;
    std::mutex physicalMemoryMappingsMutex;
    std::vector<GraphicsAllocation *> physicalAllocationsWithParkedMappings;
    std::unique_ptr<std::atomic<size_t>[]> localMemAllocsSize;
    std::atomic<size_t> sysMemAllocsSize;
    std::map<std::tuple<AllocationType, bool, uint32_t>, CustomHeapAllocatorConfig> customHeapAllocators;
};

std::unique_ptr<DeferredDeleter> createDeferredDeleter();

struct GraphicsAllocationDeleter {
    MemoryManager *memoryManager;
    void operator()(GraphicsAllocation *allocation) const noexcept { memoryManager->freeGraphicsMemory(allocation); }
};

using UniqueGraphicsAllocation = std::unique_ptr<GraphicsAllocation, GraphicsAllocationDeleter>;

inline UniqueGraphicsAllocation makeUniqueGraphicsAllocation(MemoryManager *memoryManager, GraphicsAllocation *allocation) {
    return UniqueGraphicsAllocation(allocation, GraphicsAllocationDeleter{memoryManager});
}

} // namespace NEO
