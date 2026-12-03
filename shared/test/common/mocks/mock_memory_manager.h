/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/source/execution_environment/execution_environment.h"
#include "shared/source/memory_manager/allocation_properties.h"
#include "shared/source/memory_manager/multi_graphics_allocation.h"
#include "shared/source/memory_manager/os_agnostic_memory_manager.h"
#include "shared/test/common/mocks/mock_execution_environment.h"
#include "shared/test/common/test_macros/mock_method_macros.h"

#include <algorithm>
#include <atomic>
#include <bitset>
#include <functional>
#include <mutex>

namespace NEO {
class MockGraphicsAllocation;

template <class T>
class MemoryManagerCreate : public T {
  public:
    using T::T;

    template <class... U>
    MemoryManagerCreate(bool enable64kbPages, bool enableLocalMemory, U &&...args) : T(std::forward<U>(args)...) {
        std::fill(this->enable64kbpages.begin(), this->enable64kbpages.end(), enable64kbPages);
        std::fill(this->localMemorySupported.begin(), this->localMemorySupported.end(), enableLocalMemory);
    }
};

class MockMemoryManager : public MemoryManagerCreate<OsAgnosticMemoryManager> {
  public:
    using MemoryManager::allocateGraphicsMemoryInPreferredPool;
    using MemoryManager::allocateGraphicsMemoryWithAlignment;
    using MemoryManager::allocateGraphicsMemoryWithProperties;
    using MemoryManager::allRegisteredEngines;
    using MemoryManager::createGraphicsAllocation;
    using MemoryManager::createStorageInfoFromProperties;
    using MemoryManager::defaultEngineIndex;
    using MemoryManager::externalLocalMemoryUsageBankSelector;
    using MemoryManager::getAllocationData;
    using MemoryManager::getLocalOnlyRequired;
    using MemoryManager::gfxPartitions;
    using MemoryManager::internalLocalMemoryUsageBankSelector;
    using MemoryManager::multiContextResourceDestructor;
    using MemoryManager::overrideAllocationData;
    using MemoryManager::pageFaultManager;
    using MemoryManager::prefetchManager;
    using MemoryManager::supportsMultiStorageResources;
    using MemoryManager::temporaryAllocations;
    using MemoryManager::useNonSvmHostPtrAlloc;
    using MemoryManager::usmReuseInfo;
    using OsAgnosticMemoryManager::allocateGraphicsMemoryForImageFromHostPtr;
    using OsAgnosticMemoryManager::allocateGraphicsMemoryWithGpuVa;
    using MemoryManagerCreate<OsAgnosticMemoryManager>::MemoryManagerCreate;
    using MemoryManager::customHeapAllocators;
    using MemoryManager::enable64kbpages;
    using MemoryManager::executionEnvironment;
    using MemoryManager::getPreferredAllocationMethod;
    using MemoryManager::isaInLocalMemory;
    using MemoryManager::isAllocationTypeToCapture;
    using MemoryManager::isCopyRequired;
    using MemoryManager::latestContextId;
    using MemoryManager::localMemAllocsSize;
    using MemoryManager::localMemorySupported;
    using MemoryManager::secondaryEngines;

    static constexpr osHandle invalidSharedHandle = -1;
    static const unsigned int moduleId;
    static const unsigned int serverType;

    MockMemoryManager(ExecutionEnvironment &executionEnvironment) : MockMemoryManager(false, executionEnvironment) {}

    MockMemoryManager(bool enableLocalMemory, ExecutionEnvironment &executionEnvironment);
    MockMemoryManager();
    MockMemoryManager(bool enable64pages, bool enableLocalMemory);

    AllocationStatus registerSysMemAllocResult = AllocationStatus::Success;
    std::atomic<uint32_t> registerSysMemAllocCalled{0u};
    AllocationStatus registerSysMemAlloc(GraphicsAllocation *allocation) override {
        registerSysMemAllocCalled++;
        return registerSysMemAllocResult;
    }
    ADDMETHOD_NOBASE(registerLocalMemAlloc, AllocationStatus, AllocationStatus::Success, (GraphicsAllocation * allocation, uint32_t rootDeviceIndex));
    ADDMETHOD_NOBASE(obtainDmaBufFd, int, -1, (GraphicsAllocation & graphicsAllocation));
    ADDMETHOD_CONST_NOBASE(isReservedHandleDataExportUnsupported, bool, false, (uint32_t rootDeviceIndex));

    GraphicsAllocation *allocateGraphicsMemory64kb(const AllocationData &allocationData) override;
    void setDeferredDeleter(DeferredDeleter *deleter);
    void overrideAsyncDeleterFlag(bool newValue);
    GraphicsAllocation *allocateGraphicsMemoryForImage(const AllocationData &allocationData) override;
    GraphicsAllocation *allocateMemoryByKMD(const AllocationData &allocationData) override;
    GraphicsAllocation *allocatePhysicalLocalDeviceMemory(const AllocationData &allocationData, AllocationStatus &status) override;
    GraphicsAllocation *allocatePhysicalDeviceMemory(const AllocationData &allocationData, AllocationStatus &status) override;
    GraphicsAllocation *allocatePhysicalHostMemory(const AllocationData &allocationData, AllocationStatus &status) override;
    int redundancyRatio = 1;

    GraphicsAllocation *allocateGraphicsMemoryInDevicePool(const AllocationData &allocationData, AllocationStatus &status) override;
    GraphicsAllocation *allocateGraphicsMemoryWithAlignment(const AllocationData &allocationData) override;
    GraphicsAllocation *allocateSystemMemoryWithAlignment(const AllocationData &allocationData) override;
    GraphicsAllocation *allocateGraphicsMemoryWithProperties(const AllocationProperties &properties) override;
    GraphicsAllocation *allocateGraphicsMemoryWithProperties(const AllocationProperties &properties, const void *ptr) override;
    GraphicsAllocation *createGraphicsAllocationFromExistingStorage(AllocationProperties &properties, void *ptr, MultiGraphicsAllocation &multiGraphicsAllocation) override;
    GraphicsAllocation *createGraphicsAllocationFromSharedHandle(const OsHandleData &osHandleData, const AllocationProperties &properties, bool requireSpecificBitness, bool isHostIpcAllocation, bool reuseSharedAllocation, void *mapPointer) override;
    void closeSharedHandle(GraphicsAllocation *graphicsAllocation) override {
        closeSharedHandleCalled++;
    }

    void *allocateSystemMemory(size_t size, size_t alignment) override;

    void freeGraphicsMemoryImpl(GraphicsAllocation *gfxAllocation) override;

    AddressRange reserveGpuAddressOnHeap(const uint64_t requiredStartAddress, size_t size, const RootDeviceIndicesContainer &rootDeviceIndices, uint32_t *reservedOnRootDeviceIndex, HeapIndex heap, size_t alignment) override;

    struct ReserveGpuAddressOnHeapParams {
        uint64_t requiredStartAddress{};
        size_t size{};
        RootDeviceIndicesContainer rootDeviceIndices{};
        uint32_t *reservedOnRootDeviceIndex{};
        HeapIndex heap{};
        size_t alignment{};
    };

    StackVec<ReserveGpuAddressOnHeapParams, 2> reserveGpuAddressOnHeapParamsPassed{};
    StackVec<size_t, 5> reserveGpuAddressOnHeapFailOnCalls;
    StackVec<uint32_t, 2> freeGpuAddressRootDeviceIndicesPassed;

    void freeGpuAddress(AddressRange addressRange, uint32_t rootDeviceIndex) override;

    void *lockResourceImpl(GraphicsAllocation &gfxAllocation) override;

    void unlockResourceImpl(GraphicsAllocation &gfxAllocation) override;

    bool isCpuMappingCoherent(const GraphicsAllocation &graphicsAllocation) const override { return cpuMappingCoherent; }

    bool allocInUse(GraphicsAllocation &graphicsAllocation) override;
    uint64_t getCurrentUsedLocalMemorySize(uint32_t rootDeviceIndex, uint32_t deviceBitfield) override {
        return currentUsedMemorySize;
    }
    uint64_t getCurrentUsedSystemSharedMemorySize(uint32_t rootDeviceIndex) override {
        return currentUsedMemorySize;
    }
    bool isMemoryBackingGuaranteed(const GraphicsAllocation &graphicsAllocation) const override {
        return memoryBackingGuaranteed;
    }

    void waitForEnginesCompletion(GraphicsAllocation &graphicsAllocation) override;

    void handleFenceCompletion(GraphicsAllocation *graphicsAllocation) override;

    void *reserveCpuAddressRange(size_t size, uint32_t rootDeviceIndex) override;

    AddressRange reserveCpuAddress(const uint64_t requiredStartAddress, size_t size) override;

    void freeCpuAddress(AddressRange addressRange) override {
        return OsAgnosticMemoryManager::freeCpuAddress(addressRange);
    }

    void *createMultiGraphicsAllocationInSystemMemoryPool(RootDeviceIndicesContainer &rootDeviceIndices,
                                                          const AllocationProperties &properties,
                                                          MultiGraphicsAllocation &multiGraphicsAllocation) override;

    bool isCpuCopyRequired(const void *ptr) override { return cpuCopyRequired; }

    bool isHostMemoryMappable(const void *ptr, size_t size, bool writable) override {
        isHostMemoryMappableWritable = writable;
        return isHostMemoryMappableResult;
    }
    bool isHostMemoryMappableResult = true;
    bool isHostMemoryMappableWritable = false;
    bool isCachelineMisalignedHostMemoryMappable(uint32_t rootDeviceIndex) const override { return !cachelineMisalignedHostMemoryNotMappableRootDevices.test(rootDeviceIndex); }
    std::bitset<maxRootDeviceIndices> cachelineMisalignedHostMemoryNotMappableRootDevices;

    GraphicsAllocation *allocate32BitGraphicsMemory(uint32_t rootDeviceIndex, size_t size, const void *ptr, AllocationType allocationType);
    GraphicsAllocation *allocate32BitGraphicsMemoryImpl(const AllocationData &allocationData) override;

    bool setMemAdvise(GraphicsAllocation *gfxAllocation, MemAdviseFlags flags, uint32_t rootDeviceIndex) override;

    bool setSharedSystemMemAdvise(const void *ptr, const size_t size, MemAdvise memAdviseOp, Device &callingDevice, Device &targetDevice) override;

    bool setMemPrefetch(GraphicsAllocation *gfxAllocation, SubDeviceIdsVec &subDeviceIds, uint32_t rootDeviceIndex) override;

    bool setAtomicAccess(GraphicsAllocation *gfxAllocation, size_t size, AtomicAccessMode mode, uint32_t rootDeviceIndex) override;

    bool setSharedSystemAtomicAccess(const void *ptr, const size_t size, AtomicAccessMode mode, SubDeviceIdsVec &subDeviceIds, uint32_t rootDeviceIndex) override;

    AtomicAccessMode getSharedSystemAtomicAccess(const void *ptr, const size_t size, SubDeviceIdsVec &subDeviceIds, uint32_t rootDeviceIndex) override;

    bool prefetchSharedSystemAlloc(const void *ptr, const size_t size, SubDeviceIdsVec &subDeviceIds, uint32_t rootDeviceIndex) override;

    bool hasPageFaultsEnabled(const Device &neoDevice) override;
    bool isKmdMigrationAvailable(uint32_t rootDeviceIndex) override;
    size_t getLargeHostAllocationAlignment(uint32_t rootDeviceIndex) const override { return largeHostAllocationAlignment; }

    struct CopyMemoryToAllocationBanksParams {
        GraphicsAllocation *graphicsAllocation = nullptr;
        size_t destinationOffset = 0u;
        const void *memoryToCopy = nullptr;
        size_t sizeToCopy = 0u;
        DeviceBitfield handleMask = {};
    };

    StackVec<CopyMemoryToAllocationBanksParams, 2> copyMemoryToAllocationBanksParamsPassed{};
    bool copyMemoryToAllocationBanks(GraphicsAllocation *graphicsAllocation, size_t destinationOffset, const void *memoryToCopy, size_t sizeToCopy, DeviceBitfield handleMask) override;
    bool copyMemoryToAllocation(GraphicsAllocation *graphicsAllocation, size_t destinationOffset, const void *memoryToCopy, size_t sizeToCopy) override;

    bool memsetAllocation(GraphicsAllocation *graphicsAllocation, size_t destinationOffset, int value, size_t sizeToSet) override;

    MemoryManager::AllocationStatus populateOsHandles(OsHandleStorage &handleStorage, uint32_t rootDeviceIndex) override;

    struct PopulateOsHandlesParams {
        OsHandleStorage handleStorage{};
        uint32_t rootDeviceIndex{};
    };

    StackVec<PopulateOsHandlesParams, 1> populateOsHandlesParamsPassed{};

    GraphicsAllocation *allocateGraphicsMemoryForNonSvmHostPtr(const AllocationData &allocationData) override;

    bool allowIndirectAllocationsAsPack(uint32_t rootDeviceIndex) override;

    void bindAllocationsInDefaultContext(uint32_t rootDeviceIndex, std::span<GraphicsAllocation *> allocations) override {
        bindAllocationsInDefaultContextCalled++;
        allocationsBoundInDefaultContext.insert(allocationsBoundInDefaultContext.end(), allocations.begin(), allocations.end());
    }

    bool appliesVirtualMemoryAccessFlags(const GraphicsAllocation &physicalAllocation) override { return appliesVirtualMemoryAccessFlagsResult; }
    bool allowsPeerImportOfVirtualMemory(const GraphicsAllocation &mappedAllocation, const MemoryFlags &access) override { return allowsPeerImportOfVirtualMemoryResult; }

    bool mapPhysicalDeviceMemoryToVirtualMemory(MultiGraphicsAllocation &multiGraphicsAllocation, GraphicsAllocation *physicalAllocation, uint64_t gpuRange, size_t bufferSize, const MemoryFlags *memoryflags, size_t offset) override;

    bool supportsPhysicalDeviceMemoryMultiMapping(uint32_t rootDeviceIndex) const override { return mockSupportsPhysicalDeviceMemoryMultiMapping; }

    bool mapPhysicalHostMemoryToVirtualMemory(RootDeviceIndicesContainer &rootDeviceIndices, MultiGraphicsAllocation &multiGraphicsAllocation, GraphicsAllocation *physicalAllocation, uint64_t gpuRange, size_t bufferSize, size_t offset, bool isSvmReservation) override;

    bool unMapPhysicalDeviceMemoryFromVirtualMemory(MultiGraphicsAllocation &multiGraphicsAllocation, GraphicsAllocation *physicalAllocation, uint64_t gpuRange, size_t bufferSize, OsContext *osContext) override;

    bool unMapPhysicalHostMemoryFromVirtualMemory(MultiGraphicsAllocation &multiGraphicsAllocation, GraphicsAllocation *physicalAllocation, uint64_t gpuRange, size_t bufferSize, bool isSvmReservation) override;

    [[nodiscard]] std::unique_lock<std::mutex> lockVirtualMemoryReservationMap() override;

    void registerIpcExportedAllocation(GraphicsAllocation *graphicsAllocation) override;

    void getExtraDeviceProperties(uint32_t rootDeviceIndex, uint32_t *moduleId, uint16_t *serverType) override;

    bool reInitDeviceSpecificGfxPartition(uint32_t rootDeviceIndex) override;
    void releaseDeviceSpecificGfxPartition(uint32_t rootDeviceIndex) override;

    MockGraphicsAllocation *mockGa;
    size_t ipcAllocationSize = 4096u;
    bool isBoundInDefaultContext(GraphicsAllocation *allocation) const {
        return std::find(allocationsBoundInDefaultContext.begin(), allocationsBoundInDefaultContext.end(), allocation) != allocationsBoundInDefaultContext.end();
    }
    std::vector<GraphicsAllocation *> allocationsBoundInDefaultContext;
    uint32_t bindAllocationsInDefaultContextCalled = 0u;
    uint32_t copyMemoryToAllocationCalled = 0u;
    uint32_t copyMemoryToAllocationBanksCalled = 0u;
    uint32_t memsetAllocationCalled = 0u;
    uint32_t populateOsHandlesCalled = 0u;
    uint32_t allocateGraphicsMemoryForNonSvmHostPtrCalled = 0u;
    std::atomic<uint32_t> freeGraphicsMemoryCalled{0u};
    uint32_t reserveGpuAddressOnHeapCalled = 0u;
    uint32_t freeGpuAddressCalled = 0u;
    uint32_t unlockResourceCalled = 0u;
    uint32_t lockResourceCalled = 0u;
    uint32_t createGraphicsAllocationFromExistingStorageCalled = 0u;
    std::atomic<uint32_t> allocInUseCalled{0u};
    uint32_t registerIpcExportedAllocationCalled = 0;
    std::atomic<uint32_t> lockVirtualMemoryReservationMapCalled{0u};
    int32_t overrideAllocateAsPackReturn = -1;
    std::vector<GraphicsAllocation *> allocationsFromExistingStorage{};
    AllocationData alignAllocationData;
    std::atomic<uint32_t> successAllocatedGraphicsMemoryIndex{0u};
    std::atomic<uint32_t> maxSuccessAllocatedGraphicsMemoryIndex{std::numeric_limits<uint32_t>::max()};
    std::vector<void *> lockResourcePointers;
    std::map<uint64_t, GraphicsAllocation *> storedIpcAllocations;
    std::atomic<uint32_t> handleFenceCompletionCalled{0u};
    uint64_t currentUsedMemorySize = 0u;
    uint32_t waitForEnginesCompletionCalled = 0u;
    std::function<void()> waitForEnginesCompletionCallback{};
    std::atomic<uint32_t> allocateGraphicsMemoryWithPropertiesCount{0};
    uint32_t setMemPrefetchCalledCount = 0;
    uint32_t setSharedSystemMemAdviseCalledCount = 0;
    uint32_t setSharedSystemAtomicAccessCalledCount = 0;
    uint32_t getSharedSystemAtomicAccessCalledCount = 0;
    std::atomic<uint32_t> allocateGraphicsMemoryWithPropertiesCalledCount{0};
    osHandle capturedSharedHandle = 0u;
    uint32_t createGraphicsAllocationFromSharedHandleCalled = 0u;
    uint32_t closeSharedHandleCalled = 0u;
    uint32_t createGraphicsAllocationFromSharedHandleFailingRootDeviceIndex = std::numeric_limits<uint32_t>::max();
    uint64_t capturedPhysicalOffset = std::numeric_limits<uint64_t>::max();
    std::vector<bool> capturedIsHostIpcAllocation;
    Gmm *sharedHandleAllocationGmm = nullptr;
    bool setGmmInSharedHandleAllocation = false;
    std::atomic<bool> allocationCreated{false};
    bool allocation64kbPageCreated = false;
    std::atomic<bool> allocationInDevicePoolCreated{false};
    bool failInDevicePool = false;
    bool failInDevicePoolWithError = false;
    bool unifiedSharedMemoryUseGpuVaAsCpuPtr = false;
    bool failInAllocateWithSizeAndAlignment = false;
    bool preferCompressedFlagPassed = false;
    bool allocateForImageCalled = false;
    std::atomic<bool> allocate32BitGraphicsMemoryImplCalled{false};
    bool allocateForShareableCalled = false;
    bool failReserveAddress = false;
    bool failReserveGpuAddressOnHeap = false;
    bool failAllocateSystemMemory = false;
    bool failAllocateGraphicsMemoryWithProperties = false;
    bool stopFailingAllocateGraphicsMemoryWithPropertiesOnFree = false;
    bool memoryBackingGuaranteed = true;
    bool failAllocate32Bit = false;
    bool failLockResource = false;
    bool cpuMappingCoherent = true;
    bool failSetMemAdvise = false;
    bool failSetAtomicAccess = false;
    bool failSetSharedSystemMemAdvise = false;
    bool failSetSharedSystemAtomicAccess = false;
    bool failGetSharedSystemAtomicAccess = false;
    bool setSharedSystemMemAdviseCalled = false;
    bool setMemPrefetchCalled = false;
    bool setSharedSystemAtomicAccessCalled = false;
    bool getSharedSystemAtomicAccessCalled = false;
    bool prefetchSharedSystemAllocCalled = false;
    size_t largeHostAllocationAlignment = MemoryConstants::pageSize2M;
    bool cpuCopyRequired = false;
    bool forceCompressed = false;
    bool forceFailureInPrimaryAllocation = false;
    bool singleFailureInPrimaryAllocation = false;
    bool forceFailureInAllocationWithHostPointer = false;
    bool singleFailureInAllocationWithHostPointer = false;
    bool isMockHostMemoryManager = false;
    bool deferAllocInUse = false;
    bool callBaseAllocInUse = false;
    std::function<void()> allocInUseCallback;
    bool isMockEventPoolCreateMemoryManager = false;
    bool returnFakeAllocation = false;
    bool callBasePopulateOsHandles = true;
    bool callBaseAllocateGraphicsMemoryForNonSvmHostPtr = true;
    bool appliesVirtualMemoryAccessFlagsResult = false;
    bool allowsPeerImportOfVirtualMemoryResult = true;
    bool failMapPhysicalToVirtualMemory = false;
    bool failUnMapPhysicalToVirtualMemory = false;
    bool mockSupportsPhysicalDeviceMemoryMultiMapping = true;
    size_t passedMapPhysicalDeviceMemoryOffset = 0u;
    size_t passedMapPhysicalHostMemoryOffset = 0u;
    bool returnMockGAFromDevicePool = false;
    bool returnMockGAFromHostPool = false;
    bool storeIpcAllocations = false;
    std::unique_ptr<MockExecutionEnvironment> mockExecutionEnvironment;
    std::mutex mockStateMutex;
    DeviceBitfield recentlyPassedDeviceBitfield{};
    std::unique_ptr<MultiGraphicsAllocation> waitAllocations = nullptr;
    SubDeviceIdsVec memPrefetchSubDeviceIds;
    MemAdviseFlags memAdviseFlags{};
    MemoryManager::AllocationStatus populateOsHandlesResult = MemoryManager::AllocationStatus::Success;
    GraphicsAllocation *allocateGraphicsMemoryForNonSvmHostPtrResult = nullptr;
    std::unique_ptr<AllocationProperties> lastAllocationProperties = nullptr;
    std::function<void(const AllocationProperties &)> validateAllocateProperties = [](const AllocationProperties &) -> void {};
    AddressRange reserveGpuAddressOnHeapResult = AddressRange{0u, 0u};
};

class MockAllocSysMemAgnosticMemoryManager : public OsAgnosticMemoryManager {
  public:
    MockAllocSysMemAgnosticMemoryManager(ExecutionEnvironment &executionEnvironment) : OsAgnosticMemoryManager(executionEnvironment) {
        ptrRestrictions = nullptr;
        testRestrictions.minAddress = 0;
    }

    AlignedMallocRestrictions *getAlignedMallocRestrictions() override {
        return ptrRestrictions;
    }

    void *allocateSystemMemory(size_t size, size_t alignment) override;

    AlignedMallocRestrictions testRestrictions;
    AlignedMallocRestrictions *ptrRestrictions;
};

class FailMemoryManager : public MockMemoryManager {
  public:
    using MemoryManager::allocateGraphicsMemoryWithProperties;
    using MockMemoryManager::MockMemoryManager;
    FailMemoryManager(int32_t failedAllocationsCount, ExecutionEnvironment &executionEnvironment);
    FailMemoryManager(int32_t failedAllocationsCount, ExecutionEnvironment &executionEnvironment, bool localMemory);

    GraphicsAllocation *allocateGraphicsMemoryWithAlignment(const AllocationData &allocationData) override {
        if (failedAllocationsCount <= 0) {
            return nullptr;
        }
        failedAllocationsCount--;
        return OsAgnosticMemoryManager::allocateGraphicsMemoryWithAlignment(allocationData);
    }
    GraphicsAllocation *allocateGraphicsMemoryForNonSvmHostPtr(const AllocationData &allocationData) override {
        return nullptr;
    }
    GraphicsAllocation *allocateGraphicsMemory64kb(const AllocationData &allocationData) override {
        return nullptr;
    }
    GraphicsAllocation *allocateGraphicsMemoryWithProperties(const AllocationProperties &properties, const void *ptr) override {
        return nullptr;
    }
    GraphicsAllocation *allocate32BitGraphicsMemoryImpl(const AllocationData &allocationData) override {
        return nullptr;
    }

    GraphicsAllocation *createGraphicsAllocationFromMultipleSharedHandles(const std::vector<osHandle> &handles, AllocationProperties &properties, bool requireSpecificBitness, bool isHostIpcAllocation, bool reuseSharedAllocation, void *mapPointer) override {
        return nullptr;
    }

    GraphicsAllocation *createGraphicsAllocationFromSharedHandle(const OsHandleData &osHandleData, const AllocationProperties &properties, bool requireSpecificBitness, bool isHostIpcAllocation, bool reuseSharedAllocation, void *mapPointer) override {
        return nullptr;
    }

    void *lockResourceImpl(GraphicsAllocation &gfxAllocation) override { return nullptr; };
    void unlockResourceImpl(GraphicsAllocation &gfxAllocation) override {};

    MemoryManager::AllocationStatus populateOsHandles(OsHandleStorage &handleStorage, uint32_t rootDeviceIndex) override {
        return AllocationStatus::Error;
    };
    void cleanOsHandles(OsHandleStorage &handleStorage, uint32_t rootDeviceIndex) override {};

    uint64_t getSystemSharedMemory(uint32_t rootDeviceIndex) override {
        return 0;
    };

    GraphicsAllocation *createGraphicsAllocation(OsHandleStorage &handleStorage, const AllocationData &allocationData) override {
        return nullptr;
    };
    GraphicsAllocation *allocateGraphicsMemoryForImage(const AllocationData &allocationData) override {
        return nullptr;
    }
    GraphicsAllocation *allocateMemoryByKMD(const AllocationData &allocationData) override {
        return nullptr;
    }
    int32_t failedAllocationsCount = 0;
};

class MockMemoryManagerFailFirstAllocation : public MockMemoryManager {
  public:
    MockMemoryManagerFailFirstAllocation(bool enableLocalMemory, const ExecutionEnvironment &executionEnvironment) : MockMemoryManager(enableLocalMemory, const_cast<ExecutionEnvironment &>(executionEnvironment)) {};
    MockMemoryManagerFailFirstAllocation(const ExecutionEnvironment &executionEnvironment) : MockMemoryManagerFailFirstAllocation(false, executionEnvironment) {};

    GraphicsAllocation *allocateGraphicsMemoryInDevicePool(const AllocationData &allocationData, AllocationStatus &status) override {
        allocateGraphicsMemoryInDevicePoolCalled++;
        if (returnNullptr) {
            returnNullptr = false;
            return nullptr;
        }
        if (returnAllocateNonSystemGraphicsMemoryInDevicePool) {
            returnAllocateNonSystemGraphicsMemoryInDevicePool = false;
            return allocateNonSystemGraphicsMemoryInDevicePool(allocationData, status);
        }
        if (returnBaseAllocateGraphicsMemoryInDevicePool) {
            return baseAllocateGraphicsMemoryInDevicePool(allocationData, status);
        }
        return allocateGraphicsMemoryInDevicePoolResult;
    }

    uint32_t allocateGraphicsMemoryInDevicePoolCalled = 0u;
    GraphicsAllocation *allocateGraphicsMemoryInDevicePoolResult = nullptr;
    bool returnNullptr = false;
    bool returnBaseAllocateGraphicsMemoryInDevicePool = false;
    bool returnAllocateNonSystemGraphicsMemoryInDevicePool = false;

    GraphicsAllocation *baseAllocateGraphicsMemoryInDevicePool(const AllocationData &allocationData, AllocationStatus &status) {
        return OsAgnosticMemoryManager::allocateGraphicsMemoryInDevicePool(allocationData, status);
    }

    GraphicsAllocation *allocateNonSystemGraphicsMemoryInDevicePool(const AllocationData &allocationData, AllocationStatus &status);
};

class MockMemoryManagerOsAgnosticContext : public MockMemoryManager {
  public:
    MockMemoryManagerOsAgnosticContext(NEO::ExecutionEnvironment &executionEnvironment) : MockMemoryManager(executionEnvironment) {}
    OsContext *createAndRegisterOsContext(CommandStreamReceiver *commandStreamReceiver,
                                          const EngineDescriptor &engineDescriptor) override;
    OsContext *createAndRegisterSecondaryOsContext(const OsContext *primaryContext, CommandStreamReceiver *commandStreamReceiver,
                                                   const EngineDescriptor &engineDescriptor) override;
};

class MockMemoryManagerWithDebuggableOsContext : public MockMemoryManager {
  public:
    MockMemoryManagerWithDebuggableOsContext(NEO::ExecutionEnvironment &executionEnvironment) : MockMemoryManager(executionEnvironment) {}
    OsContext *createAndRegisterOsContext(CommandStreamReceiver *commandStreamReceiver,
                                          const EngineDescriptor &engineDescriptor) override;
};

class MockMemoryManagerWithCapacity : public MockMemoryManager {
  public:
    MockMemoryManagerWithCapacity(NEO::ExecutionEnvironment &executionEnvironment) : MockMemoryManager(executionEnvironment) {}
    GraphicsAllocation *allocateGraphicsMemoryWithProperties(const AllocationProperties &properties, const void *ptr) override {
        if (this->capacity >= properties.size) {
            this->capacity -= properties.size;
            return MockMemoryManager::allocateGraphicsMemoryWithProperties(properties, ptr);
        }
        return nullptr;
    }

    GraphicsAllocation *allocateGraphicsMemoryWithProperties(const AllocationProperties &properties) override {
        return this->allocateGraphicsMemoryWithProperties(properties, nullptr);
    }

    void freeGraphicsMemoryImpl(GraphicsAllocation *gfxAllocation) override {
        this->capacity += gfxAllocation->getUnderlyingBufferSize();
        MockMemoryManager::freeGraphicsMemoryImpl(gfxAllocation);
    };

    size_t capacity = 0u;
};

class NumaPreferringMockMemoryManager : public MockMemoryManager {
  public:
    using MockMemoryManager::MockMemoryManager;
    std::optional<uint32_t> getRootDeviceIndexClosestToPreferredNumaNode(const RootDeviceIndicesContainer &rootDeviceIndices) override {
        getRootDeviceIndexClosestToPreferredNumaNodeCalled++;
        return numaRootDeviceIndex;
    }
    std::optional<uint32_t> numaRootDeviceIndex;
    uint32_t getRootDeviceIndexClosestToPreferredNumaNodeCalled = 0u;
};

class MemoryManagerMemHandleMock : public MockMemoryManager {
  public:
    bool isNTHandle(osHandle handle, uint32_t rootDeviceIndex) override {
        return ntHandle;
    };

    bool ntHandle = false;
};

} // namespace NEO
