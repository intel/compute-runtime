/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/memory_manager/memory_manager.h"
#include "shared/source/memory_manager/unified_memory_manager.h"
#include "shared/test/common/mocks/mock_device.h"
#include "shared/test/common/mocks/mock_execution_environment.h"
#include "shared/test/common/mocks/mock_graphics_allocation.h"
#include "shared/test/common/mocks/mock_memory_manager.h"
#include "shared/test/common/test_macros/test.h"

#include "gtest/gtest.h"

#include <algorithm>

using namespace NEO;

namespace {

class MockMultiHandleGraphicsAllocation : public MockGraphicsAllocation {
  public:
    using MockGraphicsAllocation::MockGraphicsAllocation;
    using MockGraphicsAllocation::peekInternalHandle;

    uint32_t getNumHandles() override { return numHandles; }

    bool hasInternalHandle(uint32_t handleId) const override {
        return handleId < exportedHandles.size() && exportedHandles[handleId];
    }

    int peekInternalHandle(MemoryManager *memoryManager, uint32_t handleId, uint64_t &handle, void *reservedHandleData) override {
        peekInternalHandleIndexedCalls++;
        lastRequestedHandleId = handleId;
        if (peekInternalHandleIndexedCalls > peekFailAfterCalls) {
            return -1;
        }
        handle = 0x1000ull + handleId;
        return peekInternalHandleIndexedResult;
    }

    uint32_t numHandles = 0u;
    uint32_t peekInternalHandleIndexedCalls = 0u;
    uint32_t lastRequestedHandleId = 0u;
    int peekInternalHandleIndexedResult = 0;
    uint32_t peekFailAfterCalls = std::numeric_limits<uint32_t>::max();
    std::vector<bool> exportedHandles;
};

class FdTrackingMemoryManager : public MockMemoryManager {
  public:
    using MockMemoryManager::MockMemoryManager;

    void closeInternalHandle(uint64_t &handle, uint32_t handleId, GraphicsAllocation *graphicsAllocation) override {
        closeCalls.push_back({handle, handleId, graphicsAllocation});
    }

    struct CloseCall {
        uint64_t handle;
        uint32_t handleId;
        GraphicsAllocation *alloc;
    };
    std::vector<CloseCall> closeCalls;
};

class ReservedHandleTrackingMemoryManager : public FdTrackingMemoryManager {
  public:
    using FdTrackingMemoryManager::FdTrackingMemoryManager;

    int getImportHandleFromReservedHandleData(void *reservedHandleData, uint32_t rootDeviceIndex) override {
        getImportHandleFromReservedCalls++;
        lastReservedRootDeviceIndex = rootDeviceIndex;
        if (!reservedHandleReturnValues.empty()) {
            int value = reservedHandleReturnValues.front();
            reservedHandleReturnValues.erase(reservedHandleReturnValues.begin());
            return value;
        }
        return reservedHandleReturnValue;
    }

    uint32_t getImportHandleFromReservedCalls = 0u;
    uint32_t lastReservedRootDeviceIndex = 0u;
    int reservedHandleReturnValue = 0x5000;
    std::vector<int> reservedHandleReturnValues;
};

std::vector<FdTrackingMemoryManager::CloseCall> closeCallsSortedByHandle(const std::vector<FdTrackingMemoryManager::CloseCall> &closeCalls) {
    std::vector<FdTrackingMemoryManager::CloseCall> sortedCloseCalls = closeCalls;
    std::sort(sortedCloseCalls.begin(), sortedCloseCalls.end(),
              [](const FdTrackingMemoryManager::CloseCall &lhs, const FdTrackingMemoryManager::CloseCall &rhs) {
                  return lhs.handle < rhs.handle;
              });
    return sortedCloseCalls;
}

struct PeerAllocationTest : public ::testing::Test {
    void SetUp() override {
        executionEnvironment = new MockExecutionEnvironment(defaultHwInfo.get(), false, numRootDevices);
        executionEnvironment->memoryManager.reset(new MockMemoryManager(*executionEnvironment));
        memoryManager = static_cast<MockMemoryManager *>(executionEnvironment->memoryManager.get());
        svmAllocsManager = std::make_unique<SVMAllocsManager>(memoryManager);
        device0.reset(MockDevice::createWithExecutionEnvironment<MockDevice>(defaultHwInfo.get(), executionEnvironment, 0));
        device1.reset(MockDevice::createWithExecutionEnvironment<MockDevice>(defaultHwInfo.get(), executionEnvironment, 1));
    }

    PeerAllocationDeps makeCountingDeps(uint32_t &importFdCalls, uint32_t &importFdsCalls, uint32_t &decompressCalls,
                                        void *returnAddress = reinterpret_cast<void *>(0xBADC0FFEULL)) {
        PeerAllocationDeps deps{};
        deps.importFd = [&, returnAddress](Device *, uint64_t, AllocationType, void *,
                                           GraphicsAllocation **, SvmAllocationData &, bool) -> void * {
            ++importFdCalls;
            return returnAddress;
        };
        deps.importFds = [&, returnAddress](Device *, const std::vector<osHandle> &,
                                            void *, GraphicsAllocation **, SvmAllocationData &, bool) -> void * {
            ++importFdsCalls;
            return returnAddress;
        };
        deps.decompressP2P = [&](GraphicsAllocation *) {
            ++decompressCalls;
            return true;
        };
        return deps;
    }

    static constexpr uint32_t numRootDevices = 2u;
    MockExecutionEnvironment *executionEnvironment = nullptr;
    MockMemoryManager *memoryManager = nullptr;
    std::unique_ptr<SVMAllocsManager> svmAllocsManager;
    std::unique_ptr<MockDevice> device0;
    std::unique_ptr<MockDevice> device1;
};

} // namespace

TEST_F(PeerAllocationTest, givenSameRootDeviceWhenIsRemoteResourceNeededThenReturnsFalse) {
    MockGraphicsAllocation alloc(0u, nullptr, 0u);
    SvmAllocationData allocData(0u);
    allocData.gpuAllocations.addAllocation(&alloc);

    EXPECT_FALSE(memoryManager->isRemoteResourceNeeded(allocData, device0.get()));
}

TEST_F(PeerAllocationTest, givenDifferentRootDeviceAndMissingPeerAllocationWhenIsRemoteResourceNeededThenReturnsTrue) {
    MockGraphicsAllocation alloc(0u, nullptr, 0u);
    SvmAllocationData allocData(0u);
    allocData.gpuAllocations.addAllocation(&alloc);

    EXPECT_TRUE(memoryManager->isRemoteResourceNeeded(allocData, device1.get()));
}

TEST_F(PeerAllocationTest, givenNoAllocationAddedWhenIsRemoteResourceNeededThenReturnsTrue) {
    SvmAllocationData allocData(0u);
    EXPECT_TRUE(memoryManager->isRemoteResourceNeeded(allocData, device0.get()));
}

TEST_F(PeerAllocationTest, givenMultiRootAllocationDataWhenIsRemoteResourceNeededThenSlotDecides) {
    MockGraphicsAllocation alloc(1u, nullptr, 0u);
    SvmAllocationData allocData(1u);
    allocData.gpuAllocations.addAllocation(&alloc);

    EXPECT_TRUE(memoryManager->isRemoteResourceNeeded(allocData, device0.get()));
    EXPECT_FALSE(memoryManager->isRemoteResourceNeeded(allocData, device1.get()));
}

TEST_F(PeerAllocationTest, givenCachedPeerAllocationWhenGettingPeerAllocationThenImportIsSkipped) {
    SVMAllocsManager::MapBasedAllocationTracker storage;
    MockGraphicsAllocation cachedAlloc(1u, nullptr, 0u);
    cachedAlloc.gpuAddress = 0xCAFECAFEull;

    SvmAllocationData cachedData(numRootDevices);
    cachedData.gpuAllocations.addAllocation(&cachedAlloc);
    void *basePtr = reinterpret_cast<void *>(0x1000);
    storage.allocations.insert(std::make_pair(basePtr, cachedData));

    uint32_t importFdCalls = 0, importFdsCalls = 0, decompressCalls = 0;
    auto deps = makeCountingDeps(importFdCalls, importFdsCalls, decompressCalls);

    SvmAllocationData sourceData(numRootDevices);
    uintptr_t peerGpuAddress = 0;
    SvmAllocationData *peerData = nullptr;

    auto result = memoryManager->getOrImportPeerAllocation(device1.get(), svmAllocsManager.get(),
                                                           storage, &sourceData, basePtr,
                                                           &peerGpuAddress, &peerData, false, deps);

    EXPECT_EQ(&cachedAlloc, result);
    EXPECT_EQ(static_cast<uintptr_t>(0xCAFECAFEull), peerGpuAddress);
    EXPECT_EQ(0u, importFdCalls);
    EXPECT_EQ(0u, importFdsCalls);
}

TEST_F(PeerAllocationTest, givenSingleHandleAllocationWhenGettingPeerAllocationThenImportFdInvokedOnce) {
    SVMAllocsManager::MapBasedAllocationTracker storage;
    MockMultiHandleGraphicsAllocation source;
    source.numHandles = 0u;
    source.internalHandle = 77u;

    SvmAllocationData sourceData(numRootDevices);
    sourceData.gpuAllocations.addAllocation(&source);

    uint32_t importFdCalls = 0, importFdsCalls = 0, decompressCalls = 0;
    auto deps = makeCountingDeps(importFdCalls, importFdsCalls, decompressCalls);

    void *basePtr = reinterpret_cast<void *>(0x2000);
    uintptr_t peerGpuAddress = 0;
    SvmAllocationData *peerData = nullptr;

    auto result = memoryManager->getOrImportPeerAllocation(device1.get(), svmAllocsManager.get(),
                                                           storage, &sourceData, basePtr,
                                                           &peerGpuAddress, &peerData, false, deps);

    EXPECT_NE(nullptr, result);
    EXPECT_EQ(1u, importFdCalls);
    EXPECT_EQ(0u, importFdsCalls);
    EXPECT_EQ(1u, decompressCalls);
    EXPECT_EQ(1u, storage.allocations.count(basePtr));
}

TEST_F(PeerAllocationTest, givenReservedDeviceMemoryOutsideSvmReservationWhenGettingPeerAllocationThenPeerIsImportedWithoutMapAddressAndRegisteredInSvmManager) {
    SVMAllocsManager::MapBasedAllocationTracker storage;
    MockMultiHandleGraphicsAllocation source;
    source.numHandles = 0u;
    source.internalHandle = 77u;
    MockGraphicsAllocation physicalAllocation(nullptr, MemoryConstants::pageSize64k);
    source.setMappedPhysicalAllocation(&physicalAllocation);

    VirtualMemoryReservation reservation{};
    reservation.isSvmReservation = false;

    SvmAllocationData sourceData(numRootDevices);
    sourceData.gpuAllocations.addAllocation(&source);
    sourceData.memoryType = InternalMemoryType::reservedDeviceMemory;
    sourceData.virtualReservationData = &reservation;
    sourceData.size = MemoryConstants::pageSize64k;

    MockGraphicsAllocation peerAllocation(1u, reinterpret_cast<void *>(0x30000), MemoryConstants::pageSize);
    void *importBasePointer = reinterpret_cast<void *>(0x1);
    PeerAllocationDeps deps{};
    deps.importFd = [&](Device *, uint64_t, AllocationType, void *basePointer, GraphicsAllocation **pAlloc,
                        SvmAllocationData &importedAllocData, bool) -> void * {
        importBasePointer = basePointer;
        importedAllocData.gpuAllocations.addAllocation(&peerAllocation);
        importedAllocData.size = peerAllocation.getUnderlyingBufferSize();
        importedAllocData.memoryType = InternalMemoryType::deviceUnifiedMemory;
        *pAlloc = &peerAllocation;
        return reinterpret_cast<void *>(peerAllocation.getGpuAddress());
    };
    deps.importFds = [](Device *, const std::vector<osHandle> &, void *, GraphicsAllocation **,
                        SvmAllocationData &, bool) -> void * { return nullptr; };

    void *basePtr = reinterpret_cast<void *>(0x2000);
    uintptr_t peerGpuAddress = 0;
    SvmAllocationData *peerData = nullptr;

    auto result = memoryManager->getOrImportPeerAllocation(device1.get(), svmAllocsManager.get(),
                                                           storage, &sourceData, basePtr,
                                                           &peerGpuAddress, &peerData, false, deps);

    EXPECT_EQ(&peerAllocation, result);
    EXPECT_EQ(nullptr, importBasePointer);
    EXPECT_EQ(peerAllocation.getGpuAddress(), peerGpuAddress);
    auto peerSvmData = svmAllocsManager->getSVMAlloc(reinterpret_cast<void *>(peerGpuAddress));
    ASSERT_NE(nullptr, peerSvmData);
    EXPECT_EQ(peerSvmData, peerData);
    EXPECT_TRUE(storage.allocations.contains(basePtr));

    svmAllocsManager->removeSVMAlloc(*peerSvmData);
}

TEST_F(PeerAllocationTest, givenReservedDeviceMemoryInSvmReservationMappedOverWholePhysicalAllocationWhenGettingPeerAllocationThenPeerIsImportedAtBasePointer) {
    SVMAllocsManager::MapBasedAllocationTracker storage;
    MockMultiHandleGraphicsAllocation source;
    source.numHandles = 0u;
    source.internalHandle = 77u;
    MockGraphicsAllocation physicalAllocation(nullptr, MemoryConstants::pageSize64k);
    source.setMappedPhysicalAllocation(&physicalAllocation);

    VirtualMemoryReservation reservation{};
    reservation.isSvmReservation = true;

    SvmAllocationData sourceData(numRootDevices);
    sourceData.gpuAllocations.addAllocation(&source);
    sourceData.memoryType = InternalMemoryType::reservedDeviceMemory;
    sourceData.virtualReservationData = &reservation;
    sourceData.size = MemoryConstants::pageSize64k;

    void *basePtr = reinterpret_cast<void *>(0x200000);
    MockGraphicsAllocation peerAllocation(1u, basePtr, MemoryConstants::pageSize64k);
    void *importBasePointer = nullptr;
    PeerAllocationDeps deps{};
    deps.importFd = [&](Device *, uint64_t, AllocationType, void *basePointer, GraphicsAllocation **pAlloc,
                        SvmAllocationData &importedAllocData, bool) -> void * {
        importBasePointer = basePointer;
        importedAllocData.gpuAllocations.addAllocation(&peerAllocation);
        importedAllocData.size = peerAllocation.getUnderlyingBufferSize();
        importedAllocData.memoryType = InternalMemoryType::deviceUnifiedMemory;
        *pAlloc = &peerAllocation;
        return basePointer;
    };
    deps.importFds = [](Device *, const std::vector<osHandle> &, void *, GraphicsAllocation **,
                        SvmAllocationData &, bool) -> void * { return nullptr; };

    uintptr_t peerGpuAddress = 0;
    SvmAllocationData *peerData = nullptr;

    auto result = memoryManager->getOrImportPeerAllocation(device1.get(), svmAllocsManager.get(),
                                                           storage, &sourceData, basePtr,
                                                           &peerGpuAddress, &peerData, false, deps);

    EXPECT_EQ(&peerAllocation, result);
    EXPECT_EQ(basePtr, importBasePointer);
    EXPECT_EQ(nullptr, svmAllocsManager->getSVMAlloc(basePtr));
    auto peerAllocationIt = storage.allocations.find(basePtr);
    ASSERT_NE(storage.allocations.end(), peerAllocationIt);
    EXPECT_EQ(&peerAllocationIt->second, peerData);
}

TEST_F(PeerAllocationTest, givenReservedDeviceMemoryInSvmReservationMappedOverPartOfPhysicalAllocationWhenGettingPeerAllocationThenPeerIsImportedWithoutMapAddress) {
    SVMAllocsManager::MapBasedAllocationTracker storage;
    MockMultiHandleGraphicsAllocation source;
    source.numHandles = 0u;
    source.internalHandle = 77u;
    MockGraphicsAllocation physicalAllocation(nullptr, 2 * MemoryConstants::pageSize64k);
    source.setMappedPhysicalAllocation(&physicalAllocation);

    VirtualMemoryReservation reservation{};
    reservation.isSvmReservation = true;

    SvmAllocationData sourceData(numRootDevices);
    sourceData.gpuAllocations.addAllocation(&source);
    sourceData.memoryType = InternalMemoryType::reservedDeviceMemory;
    sourceData.virtualReservationData = &reservation;
    sourceData.size = MemoryConstants::pageSize64k;

    MockGraphicsAllocation peerAllocation(1u, reinterpret_cast<void *>(0x30000), MemoryConstants::pageSize);
    void *importBasePointer = reinterpret_cast<void *>(0x1);
    PeerAllocationDeps deps{};
    deps.importFd = [&](Device *, uint64_t, AllocationType, void *basePointer, GraphicsAllocation **pAlloc,
                        SvmAllocationData &importedAllocData, bool) -> void * {
        importBasePointer = basePointer;
        importedAllocData.gpuAllocations.addAllocation(&peerAllocation);
        importedAllocData.size = peerAllocation.getUnderlyingBufferSize();
        importedAllocData.memoryType = InternalMemoryType::deviceUnifiedMemory;
        *pAlloc = &peerAllocation;
        return reinterpret_cast<void *>(peerAllocation.getGpuAddress());
    };
    deps.importFds = [](Device *, const std::vector<osHandle> &, void *, GraphicsAllocation **,
                        SvmAllocationData &, bool) -> void * { return nullptr; };

    void *basePtr = reinterpret_cast<void *>(0x200000);
    uintptr_t peerGpuAddress = 0;
    SvmAllocationData *peerData = nullptr;

    auto result = memoryManager->getOrImportPeerAllocation(device1.get(), svmAllocsManager.get(),
                                                           storage, &sourceData, basePtr,
                                                           &peerGpuAddress, &peerData, false, deps);

    EXPECT_EQ(&peerAllocation, result);
    EXPECT_EQ(nullptr, importBasePointer);
    auto peerSvmData = svmAllocsManager->getSVMAlloc(reinterpret_cast<void *>(peerGpuAddress));
    ASSERT_NE(nullptr, peerSvmData);
    EXPECT_EQ(peerSvmData, peerData);

    svmAllocsManager->removeSVMAlloc(*peerSvmData);
}

TEST_F(PeerAllocationTest, givenMultiHandleAllocationWhenGettingPeerAllocationThenImportFdsInvokedWithAllHandles) {
    SVMAllocsManager::MapBasedAllocationTracker storage;
    MockMultiHandleGraphicsAllocation source;
    source.numHandles = 3u;

    SvmAllocationData sourceData(numRootDevices);
    sourceData.gpuAllocations.addAllocation(&source);

    uint32_t importFdCalls = 0, importFdsCalls = 0, decompressCalls = 0;
    std::vector<osHandle> capturedHandles;
    PeerAllocationDeps deps{};
    deps.importFd = [&](Device *, uint64_t, AllocationType, void *, GraphicsAllocation **,
                        SvmAllocationData &, bool) -> void * {
        ++importFdCalls;
        return reinterpret_cast<void *>(0xBADC0FFEULL);
    };
    deps.importFds = [&](Device *, const std::vector<osHandle> &handles, void *,
                         GraphicsAllocation **, SvmAllocationData &, bool) -> void * {
        ++importFdsCalls;
        capturedHandles = handles;
        return reinterpret_cast<void *>(0xBADC0FFEULL);
    };
    deps.decompressP2P = [&](GraphicsAllocation *) { ++decompressCalls; return true; };

    void *basePtr = reinterpret_cast<void *>(0x3000);
    uintptr_t peerGpuAddress = 0;
    SvmAllocationData *peerData = nullptr;

    auto result = memoryManager->getOrImportPeerAllocation(device1.get(), svmAllocsManager.get(),
                                                           storage, &sourceData, basePtr,
                                                           &peerGpuAddress, &peerData, false, deps);

    EXPECT_NE(nullptr, result);
    EXPECT_EQ(0u, importFdCalls);
    EXPECT_EQ(1u, importFdsCalls);
    EXPECT_EQ(3u, capturedHandles.size());
    EXPECT_EQ(3u, source.peekInternalHandleIndexedCalls);
}

TEST_F(PeerAllocationTest, givenDecompressRequestedAndCrossRootWhenGettingPeerAllocationThenDecompressCalled) {
    SVMAllocsManager::MapBasedAllocationTracker storage;
    MockMultiHandleGraphicsAllocation source(0u, nullptr, 0u);
    source.numHandles = 0u;

    SvmAllocationData sourceData(numRootDevices);
    sourceData.gpuAllocations.addAllocation(&source);

    uint32_t importFdCalls = 0, importFdsCalls = 0, decompressCalls = 0;
    auto deps = makeCountingDeps(importFdCalls, importFdsCalls, decompressCalls);

    void *basePtr = reinterpret_cast<void *>(0x4000);
    uintptr_t peerGpuAddress = 0;
    SvmAllocationData *peerData = nullptr;

    auto result = memoryManager->getOrImportPeerAllocation(device1.get(), svmAllocsManager.get(),
                                                           storage, &sourceData, basePtr,
                                                           &peerGpuAddress, &peerData, true, deps);

    EXPECT_NE(nullptr, result);
    EXPECT_EQ(1u, decompressCalls);
}

TEST_F(PeerAllocationTest, givenDecompressRequestedButSameRootWhenGettingPeerAllocationThenDecompressSkipped) {
    SVMAllocsManager::MapBasedAllocationTracker storage;
    MockMultiHandleGraphicsAllocation source(1u, nullptr, 0u);
    source.numHandles = 0u;

    SvmAllocationData sourceData(numRootDevices);
    sourceData.gpuAllocations.addAllocation(&source);

    uint32_t importFdCalls = 0, importFdsCalls = 0, decompressCalls = 0;
    auto deps = makeCountingDeps(importFdCalls, importFdsCalls, decompressCalls);

    void *basePtr = reinterpret_cast<void *>(0x5000);
    uintptr_t peerGpuAddress = 0;
    SvmAllocationData *peerData = nullptr;

    auto result = memoryManager->getOrImportPeerAllocation(device1.get(), svmAllocsManager.get(),
                                                           storage, &sourceData, basePtr,
                                                           &peerGpuAddress, &peerData, true, deps);

    EXPECT_NE(nullptr, result);
    EXPECT_EQ(0u, decompressCalls);
}

TEST_F(PeerAllocationTest, givenPeekInternalHandleFailsWhenGettingPeerAllocationThenReturnsNullptr) {
    SVMAllocsManager::MapBasedAllocationTracker storage;
    MockMultiHandleGraphicsAllocation source;
    source.numHandles = 2u;
    source.peekInternalHandleIndexedResult = -1;

    SvmAllocationData sourceData(numRootDevices);
    sourceData.gpuAllocations.addAllocation(&source);

    uint32_t importFdCalls = 0, importFdsCalls = 0, decompressCalls = 0;
    auto deps = makeCountingDeps(importFdCalls, importFdsCalls, decompressCalls);

    void *basePtr = reinterpret_cast<void *>(0x6000);
    uintptr_t peerGpuAddress = 0;
    SvmAllocationData *peerData = nullptr;

    auto result = memoryManager->getOrImportPeerAllocation(device1.get(), svmAllocsManager.get(),
                                                           storage, &sourceData, basePtr,
                                                           &peerGpuAddress, &peerData, false, deps);

    EXPECT_EQ(nullptr, result);
    EXPECT_EQ(0u, importFdsCalls);
}

TEST_F(PeerAllocationTest, givenImportReturnsNullptrWhenGettingPeerAllocationThenReturnsNullptr) {
    SVMAllocsManager::MapBasedAllocationTracker storage;
    MockMultiHandleGraphicsAllocation source;
    source.numHandles = 0u;

    SvmAllocationData sourceData(numRootDevices);
    sourceData.gpuAllocations.addAllocation(&source);

    uint32_t importFdCalls = 0, importFdsCalls = 0, decompressCalls = 0;
    auto deps = makeCountingDeps(importFdCalls, importFdsCalls, decompressCalls, nullptr);

    void *basePtr = reinterpret_cast<void *>(0x7000);
    uintptr_t peerGpuAddress = 0;
    SvmAllocationData *peerData = nullptr;

    auto result = memoryManager->getOrImportPeerAllocation(device1.get(), svmAllocsManager.get(),
                                                           storage, &sourceData, basePtr,
                                                           &peerGpuAddress, &peerData, false, deps);

    EXPECT_EQ(nullptr, result);
    EXPECT_EQ(1u, importFdCalls);
    EXPECT_EQ(0u, storage.allocations.count(basePtr));
}

TEST_F(PeerAllocationTest, givenMappingWithRestrictedAccessWhenGettingPeerAllocationThenNothingIsImported) {
    class RestrictedAccessMapping : public MockMultiHandleGraphicsAllocation {
      public:
        using MockMultiHandleGraphicsAllocation::MockMultiHandleGraphicsAllocation;
        bool isVirtualMemoryAccessRestricted() const override { return true; }
    };
    SVMAllocsManager::MapBasedAllocationTracker storage;
    RestrictedAccessMapping source;

    SvmAllocationData sourceData(numRootDevices);
    sourceData.gpuAllocations.addAllocation(&source);

    uint32_t importFdCalls = 0, importFdsCalls = 0, decompressCalls = 0;
    auto deps = makeCountingDeps(importFdCalls, importFdsCalls, decompressCalls);

    void *basePtr = reinterpret_cast<void *>(0x7000);
    auto result = memoryManager->getOrImportPeerAllocation(device1.get(), svmAllocsManager.get(),
                                                           storage, &sourceData, basePtr,
                                                           nullptr, nullptr, false, deps);

    EXPECT_EQ(nullptr, result);
    EXPECT_EQ(0u, source.peekInternalHandleIndexedCalls);
    EXPECT_EQ(0u, importFdCalls);
    EXPECT_FALSE(storage.allocations.contains(basePtr));
}

struct PeerAllocationFdTrackingTest : public ::testing::Test {
    void SetUp() override {
        executionEnvironment = new MockExecutionEnvironment(defaultHwInfo.get(), false, numRootDevices);
        executionEnvironment->memoryManager.reset(new FdTrackingMemoryManager(*executionEnvironment));
        memoryManager = static_cast<FdTrackingMemoryManager *>(executionEnvironment->memoryManager.get());
        svmAllocsManager = std::make_unique<SVMAllocsManager>(memoryManager);
        device0.reset(MockDevice::createWithExecutionEnvironment<MockDevice>(defaultHwInfo.get(), executionEnvironment, 0));
        device1.reset(MockDevice::createWithExecutionEnvironment<MockDevice>(defaultHwInfo.get(), executionEnvironment, 1));
    }

    static constexpr uint32_t numRootDevices = 2u;
    MockExecutionEnvironment *executionEnvironment = nullptr;
    FdTrackingMemoryManager *memoryManager = nullptr;
    std::unique_ptr<SVMAllocsManager> svmAllocsManager;
    std::unique_ptr<MockDevice> device0;
    std::unique_ptr<MockDevice> device1;
};

TEST_F(PeerAllocationFdTrackingTest, givenMultiHandleAllocationWhenImportSucceedsThenAllImportedHandlesAreClosed) {
    SVMAllocsManager::MapBasedAllocationTracker storage;
    MockMultiHandleGraphicsAllocation source;
    source.numHandles = 3u;

    SvmAllocationData sourceData(numRootDevices);
    sourceData.gpuAllocations.addAllocation(&source);

    PeerAllocationDeps deps{};
    deps.importFd = [](Device *, uint64_t, AllocationType, void *, GraphicsAllocation **,
                       SvmAllocationData &, bool) -> void * { return nullptr; };
    deps.importFds = [](Device *, const std::vector<osHandle> &, void *,
                        GraphicsAllocation **, SvmAllocationData &, bool) -> void * {
        return reinterpret_cast<void *>(0xBADC0FFEULL);
    };
    deps.decompressP2P = [](GraphicsAllocation *) { return true; };

    void *basePtr = reinterpret_cast<void *>(0x10000);
    uintptr_t peerGpuAddress = 0;
    SvmAllocationData *peerData = nullptr;

    auto result = memoryManager->getOrImportPeerAllocation(device1.get(), svmAllocsManager.get(),
                                                           storage, &sourceData, basePtr,
                                                           &peerGpuAddress, &peerData, false, deps);

    EXPECT_NE(nullptr, result);
    ASSERT_EQ(3u, memoryManager->closeCalls.size());
    EXPECT_EQ(0u, memoryManager->closeCalls[0].handleId);
    EXPECT_EQ(1u, memoryManager->closeCalls[1].handleId);
    EXPECT_EQ(2u, memoryManager->closeCalls[2].handleId);
    EXPECT_EQ(0x1000ull, memoryManager->closeCalls[0].handle);
    EXPECT_EQ(0x1001ull, memoryManager->closeCalls[1].handle);
    EXPECT_EQ(0x1002ull, memoryManager->closeCalls[2].handle);
    EXPECT_EQ(&source, memoryManager->closeCalls[0].alloc);
    EXPECT_EQ(&source, memoryManager->closeCalls[1].alloc);
    EXPECT_EQ(&source, memoryManager->closeCalls[2].alloc);
}

TEST_F(PeerAllocationFdTrackingTest, givenMultiHandlePeekFailsMidWayWhenGettingPeerAllocationThenOnlySuccessfullyPeekedHandlesAreClosedAndImportNotCalled) {
    SVMAllocsManager::MapBasedAllocationTracker storage;
    MockMultiHandleGraphicsAllocation source;
    source.numHandles = 4u;
    source.peekFailAfterCalls = 2u;

    SvmAllocationData sourceData(numRootDevices);
    sourceData.gpuAllocations.addAllocation(&source);

    bool importFdsCalled = false;
    PeerAllocationDeps deps{};
    deps.importFd = [](Device *, uint64_t, AllocationType, void *, GraphicsAllocation **,
                       SvmAllocationData &, bool) -> void * { return nullptr; };
    deps.importFds = [&](Device *, const std::vector<osHandle> &, void *,
                         GraphicsAllocation **, SvmAllocationData &, bool) -> void * {
        importFdsCalled = true;
        return reinterpret_cast<void *>(0xBADC0FFEULL);
    };
    deps.decompressP2P = [](GraphicsAllocation *) { return true; };

    void *basePtr = reinterpret_cast<void *>(0x11000);
    uintptr_t peerGpuAddress = 0;
    SvmAllocationData *peerData = nullptr;

    auto result = memoryManager->getOrImportPeerAllocation(device1.get(), svmAllocsManager.get(),
                                                           storage, &sourceData, basePtr,
                                                           &peerGpuAddress, &peerData, false, deps);

    EXPECT_EQ(nullptr, result);
    EXPECT_FALSE(importFdsCalled);
    ASSERT_EQ(2u, memoryManager->closeCalls.size());
    EXPECT_EQ(0u, memoryManager->closeCalls[0].handleId);
    EXPECT_EQ(1u, memoryManager->closeCalls[1].handleId);
    EXPECT_EQ(0x1000ull, memoryManager->closeCalls[0].handle);
    EXPECT_EQ(0x1001ull, memoryManager->closeCalls[1].handle);
}

TEST_F(PeerAllocationFdTrackingTest, givenSingleHandleImportSucceedsWhenGettingPeerAllocationThenPeerSharedHandleIsClearedAndSourceFdIsClosed) {
    SVMAllocsManager::MapBasedAllocationTracker storage;
    MockMultiHandleGraphicsAllocation source;
    source.numHandles = 0u;
    source.internalHandle = 0xDEADBEEFull;

    SvmAllocationData sourceData(numRootDevices);
    sourceData.gpuAllocations.addAllocation(&source);

    MockGraphicsAllocation peerAlloc;
    peerAlloc.gpuAddress = 0xC0FFEE000ull;
    peerAlloc.setSharedHandle(0x42u);

    PeerAllocationDeps deps{};
    deps.importFd = [&peerAlloc](Device *, uint64_t, AllocationType, void *, GraphicsAllocation **pAlloc,
                                 SvmAllocationData &, bool) -> void * {
        if (pAlloc) {
            *pAlloc = &peerAlloc;
        }
        return reinterpret_cast<void *>(peerAlloc.gpuAddress);
    };
    deps.importFds = [](Device *, const std::vector<osHandle> &, void *, GraphicsAllocation **,
                        SvmAllocationData &, bool) -> void * { return nullptr; };
    deps.decompressP2P = [](GraphicsAllocation *) { return true; };

    void *basePtr = reinterpret_cast<void *>(0x12000);
    uintptr_t peerGpuAddress = 0;
    SvmAllocationData *peerData = nullptr;

    auto result = memoryManager->getOrImportPeerAllocation(device1.get(), svmAllocsManager.get(),
                                                           storage, &sourceData, basePtr,
                                                           &peerGpuAddress, &peerData, false, deps);

    EXPECT_EQ(&peerAlloc, result);
    EXPECT_EQ(std::numeric_limits<osHandle>::max(), peerAlloc.peekSharedHandle());
    ASSERT_EQ(1u, memoryManager->closeCalls.size());
    EXPECT_EQ(0xDEADBEEFull, memoryManager->closeCalls[0].handle);
    EXPECT_EQ(0u, memoryManager->closeCalls[0].handleId);
    EXPECT_EQ(&source, memoryManager->closeCalls[0].alloc);
}

TEST_F(PeerAllocationFdTrackingTest, givenMultiHandleAllocationWithHandleExportedBeforeImportWhenImportSucceedsThenOnlyHandlesNotExportedBeforeAreClosed) {
    SVMAllocsManager::MapBasedAllocationTracker storage;
    MockMultiHandleGraphicsAllocation source;
    source.numHandles = 3u;
    source.exportedHandles = {false, true, false};

    SvmAllocationData sourceData(numRootDevices);
    sourceData.gpuAllocations.addAllocation(&source);

    PeerAllocationDeps deps{};
    deps.importFd = [](Device *, uint64_t, AllocationType, void *, GraphicsAllocation **,
                       SvmAllocationData &, bool) -> void * { return nullptr; };
    deps.importFds = [](Device *, const std::vector<osHandle> &, void *,
                        GraphicsAllocation **, SvmAllocationData &, bool) -> void * {
        return reinterpret_cast<void *>(0xBADC0FFEULL);
    };
    deps.decompressP2P = [](GraphicsAllocation *) { return true; };

    void *basePtr = reinterpret_cast<void *>(0x13000);
    uintptr_t peerGpuAddress = 0;
    SvmAllocationData *peerData = nullptr;

    auto result = memoryManager->getOrImportPeerAllocation(device1.get(), svmAllocsManager.get(),
                                                           storage, &sourceData, basePtr,
                                                           &peerGpuAddress, &peerData, false, deps);

    EXPECT_NE(nullptr, result);
    ASSERT_EQ(2u, memoryManager->closeCalls.size());
    EXPECT_EQ(0u, memoryManager->closeCalls[0].handleId);
    EXPECT_EQ(2u, memoryManager->closeCalls[1].handleId);
    EXPECT_EQ(0x1000ull, memoryManager->closeCalls[0].handle);
    EXPECT_EQ(0x1002ull, memoryManager->closeCalls[1].handle);
}

TEST_F(PeerAllocationFdTrackingTest, givenMultiHandlePeekFailsMidWayWhenFirstHandleWasExportedBeforeImportThenNoHandleIsClosed) {
    SVMAllocsManager::MapBasedAllocationTracker storage;
    MockMultiHandleGraphicsAllocation source;
    source.numHandles = 3u;
    source.peekFailAfterCalls = 1u;
    source.exportedHandles = {true, false, false};

    SvmAllocationData sourceData(numRootDevices);
    sourceData.gpuAllocations.addAllocation(&source);

    PeerAllocationDeps deps{};
    deps.importFd = [](Device *, uint64_t, AllocationType, void *, GraphicsAllocation **,
                       SvmAllocationData &, bool) -> void * { return nullptr; };
    deps.importFds = [](Device *, const std::vector<osHandle> &, void *,
                        GraphicsAllocation **, SvmAllocationData &, bool) -> void * {
        return reinterpret_cast<void *>(0xBADC0FFEULL);
    };
    deps.decompressP2P = [](GraphicsAllocation *) { return true; };

    void *basePtr = reinterpret_cast<void *>(0x14000);
    uintptr_t peerGpuAddress = 0;
    SvmAllocationData *peerData = nullptr;

    auto result = memoryManager->getOrImportPeerAllocation(device1.get(), svmAllocsManager.get(),
                                                           storage, &sourceData, basePtr,
                                                           &peerGpuAddress, &peerData, false, deps);

    EXPECT_EQ(nullptr, result);
    EXPECT_TRUE(memoryManager->closeCalls.empty());
}

TEST_F(PeerAllocationFdTrackingTest, givenSingleHandleExportedBeforeImportWhenImportSucceedsThenSourceHandleIsNotClosed) {
    SVMAllocsManager::MapBasedAllocationTracker storage;
    MockMultiHandleGraphicsAllocation source;
    source.numHandles = 0u;
    source.internalHandle = 0xDEADBEEFull;
    source.exportedHandles = {true};

    SvmAllocationData sourceData(numRootDevices);
    sourceData.gpuAllocations.addAllocation(&source);

    MockGraphicsAllocation peerAlloc;
    peerAlloc.gpuAddress = 0xC0FFEE000ull;

    PeerAllocationDeps deps{};
    deps.importFd = [&peerAlloc](Device *, uint64_t, AllocationType, void *, GraphicsAllocation **pAlloc,
                                 SvmAllocationData &, bool) -> void * {
        if (pAlloc) {
            *pAlloc = &peerAlloc;
        }
        return reinterpret_cast<void *>(peerAlloc.gpuAddress);
    };
    deps.importFds = [](Device *, const std::vector<osHandle> &, void *, GraphicsAllocation **,
                        SvmAllocationData &, bool) -> void * { return nullptr; };
    deps.decompressP2P = [](GraphicsAllocation *) { return true; };

    void *basePtr = reinterpret_cast<void *>(0x15000);
    uintptr_t peerGpuAddress = 0;
    SvmAllocationData *peerData = nullptr;

    auto result = memoryManager->getOrImportPeerAllocation(device1.get(), svmAllocsManager.get(),
                                                           storage, &sourceData, basePtr,
                                                           &peerGpuAddress, &peerData, false, deps);

    EXPECT_EQ(&peerAlloc, result);
    EXPECT_TRUE(memoryManager->closeCalls.empty());
}

TEST_F(PeerAllocationFdTrackingTest, givenSingleHandleImportFailsWhenGettingPeerAllocationThenOriginalAllocSharedHandleIsNotMutated) {
    SVMAllocsManager::MapBasedAllocationTracker storage;
    MockMultiHandleGraphicsAllocation source;
    source.numHandles = 0u;
    source.internalHandle = 0xCAFEBABEull;
    source.setSharedHandle(0x99u);

    SvmAllocationData sourceData(numRootDevices);
    sourceData.gpuAllocations.addAllocation(&source);

    PeerAllocationDeps deps{};
    deps.importFd = [](Device *, uint64_t, AllocationType, void *, GraphicsAllocation **,
                       SvmAllocationData &, bool) -> void * {
        return nullptr;
    };
    deps.importFds = [](Device *, const std::vector<osHandle> &, void *, GraphicsAllocation **,
                        SvmAllocationData &, bool) -> void * { return nullptr; };
    deps.decompressP2P = [](GraphicsAllocation *) { return true; };

    void *basePtr = reinterpret_cast<void *>(0x13000);
    uintptr_t peerGpuAddress = 0;
    SvmAllocationData *peerData = nullptr;

    auto result = memoryManager->getOrImportPeerAllocation(device1.get(), svmAllocsManager.get(),
                                                           storage, &sourceData, basePtr,
                                                           &peerGpuAddress, &peerData, false, deps);

    EXPECT_EQ(nullptr, result);
    EXPECT_EQ(0x99u, source.peekSharedHandle());
    ASSERT_EQ(1u, memoryManager->closeCalls.size());
    EXPECT_EQ(0xCAFEBABEull, memoryManager->closeCalls[0].handle);
}

TEST_F(PeerAllocationTest, givenCachedPeerAllocationWhenDecompressRequestedThenDecompressCalledOnSource) {
    SVMAllocsManager::MapBasedAllocationTracker storage;

    MockGraphicsAllocation source(0u, nullptr, 0u);
    SvmAllocationData sourceData(numRootDevices);
    sourceData.gpuAllocations.addAllocation(&source);

    MockGraphicsAllocation cachedAlloc(1u, nullptr, 0u);
    cachedAlloc.gpuAddress = 0xCAFECAFEull;
    SvmAllocationData cachedData(numRootDevices);
    cachedData.gpuAllocations.addAllocation(&cachedAlloc);

    void *basePtr = reinterpret_cast<void *>(0x8000);
    storage.allocations.insert(std::make_pair(basePtr, cachedData));

    uint32_t importFdCalls = 0, importFdsCalls = 0, decompressCalls = 0;
    GraphicsAllocation *decompressedAlloc = nullptr;
    auto deps = makeCountingDeps(importFdCalls, importFdsCalls, decompressCalls);
    deps.decompressP2P = [&](GraphicsAllocation *alloc) {
        ++decompressCalls;
        decompressedAlloc = alloc;
        return true;
    };

    uintptr_t peerGpuAddress = 0;
    SvmAllocationData *peerData = nullptr;

    auto result = memoryManager->getOrImportPeerAllocation(device1.get(), svmAllocsManager.get(),
                                                           storage, &sourceData, basePtr,
                                                           &peerGpuAddress, &peerData, true, deps);

    EXPECT_EQ(&cachedAlloc, result);
    EXPECT_EQ(1u, decompressCalls);
    EXPECT_EQ(&source, decompressedAlloc);
    EXPECT_EQ(0u, importFdCalls);
    EXPECT_EQ(0u, importFdsCalls);
}

struct PeerAllocationReservedHandleTest : public ::testing::Test {
    void SetUp() override {
        executionEnvironment = new MockExecutionEnvironment(defaultHwInfo.get(), false, numRootDevices);
        executionEnvironment->memoryManager.reset(new ReservedHandleTrackingMemoryManager(*executionEnvironment));
        memoryManager = static_cast<ReservedHandleTrackingMemoryManager *>(executionEnvironment->memoryManager.get());
        svmAllocsManager = std::make_unique<SVMAllocsManager>(memoryManager);
        device0.reset(MockDevice::createWithExecutionEnvironment<MockDevice>(defaultHwInfo.get(), executionEnvironment, 0));
        device1.reset(MockDevice::createWithExecutionEnvironment<MockDevice>(defaultHwInfo.get(), executionEnvironment, 1));
    }

    static constexpr uint32_t numRootDevices = 2u;
    MockExecutionEnvironment *executionEnvironment = nullptr;
    ReservedHandleTrackingMemoryManager *memoryManager = nullptr;
    std::unique_ptr<SVMAllocsManager> svmAllocsManager;
    std::unique_ptr<MockDevice> device0;
    std::unique_ptr<MockDevice> device1;
};

TEST_F(PeerAllocationReservedHandleTest, givenSingleHandleAndReservedDataAvailableWhenFdImportSucceedsThenReservedHandleIsNotUsed) {
    SVMAllocsManager::MapBasedAllocationTracker storage;
    MockMultiHandleGraphicsAllocation source;
    source.numHandles = 0u;
    source.internalHandle = 0x1234ull;

    SvmAllocationData sourceData(numRootDevices);
    sourceData.gpuAllocations.addAllocation(&source);

    uint32_t importFdCalls = 0;
    std::vector<uint64_t> importedHandles;
    PeerAllocationDeps deps{};
    deps.reservedHandleDataAvailable = true;
    deps.importFd = [&](Device *, uint64_t handle, AllocationType, void *, GraphicsAllocation **,
                        SvmAllocationData &, bool) -> void * {
        ++importFdCalls;
        importedHandles.push_back(handle);
        return reinterpret_cast<void *>(0xBADC0FFEULL);
    };
    deps.importFds = [](Device *, const std::vector<osHandle> &, void *, GraphicsAllocation **,
                        SvmAllocationData &, bool) -> void * { return nullptr; };
    deps.decompressP2P = [](GraphicsAllocation *) { return true; };

    void *basePtr = reinterpret_cast<void *>(0x20000);
    uintptr_t peerGpuAddress = 0;
    SvmAllocationData *peerData = nullptr;

    auto result = memoryManager->getOrImportPeerAllocation(device1.get(), svmAllocsManager.get(),
                                                           storage, &sourceData, basePtr,
                                                           &peerGpuAddress, &peerData, false, deps);

    EXPECT_NE(nullptr, result);
    EXPECT_EQ(1u, importFdCalls);
    ASSERT_EQ(1u, importedHandles.size());
    EXPECT_EQ(0x1234ull, importedHandles[0]);
    EXPECT_EQ(0u, memoryManager->getImportHandleFromReservedCalls);
}

TEST_F(PeerAllocationReservedHandleTest, givenSingleHandleAndReservedDataAvailableWhenFdImportFailsThenReservedHandleIsUsedAsFallbackAndBothFdsAreClosedAfterImport) {
    SVMAllocsManager::MapBasedAllocationTracker storage;
    MockMultiHandleGraphicsAllocation source;
    source.numHandles = 0u;
    source.internalHandle = 0x1234ull;

    SvmAllocationData sourceData(numRootDevices);
    sourceData.gpuAllocations.addAllocation(&source);

    memoryManager->reservedHandleReturnValue = 0x7000;

    uint32_t importFdCalls = 0;
    bool reservedHandleClosedBeforeRetryImport = false;
    std::vector<uint64_t> importedHandles;
    PeerAllocationDeps deps{};
    deps.reservedHandleDataAvailable = true;
    deps.importFd = [&](Device *, uint64_t handle, AllocationType, void *, GraphicsAllocation **,
                        SvmAllocationData &, bool) -> void * {
        ++importFdCalls;
        importedHandles.push_back(handle);
        if (importFdCalls == 2) {
            for (const auto &closeCall : memoryManager->closeCalls) {
                if (closeCall.handle == 0x7000ull) {
                    reservedHandleClosedBeforeRetryImport = true;
                }
            }
        }
        return (importFdCalls == 1) ? nullptr : reinterpret_cast<void *>(0xBADC0FFEULL);
    };
    deps.importFds = [](Device *, const std::vector<osHandle> &, void *, GraphicsAllocation **,
                        SvmAllocationData &, bool) -> void * { return nullptr; };
    deps.decompressP2P = [](GraphicsAllocation *) { return true; };

    void *basePtr = reinterpret_cast<void *>(0x21000);
    uintptr_t peerGpuAddress = 0;
    SvmAllocationData *peerData = nullptr;

    auto result = memoryManager->getOrImportPeerAllocation(device1.get(), svmAllocsManager.get(),
                                                           storage, &sourceData, basePtr,
                                                           &peerGpuAddress, &peerData, false, deps);

    EXPECT_NE(nullptr, result);
    EXPECT_EQ(2u, importFdCalls);
    ASSERT_EQ(2u, importedHandles.size());
    EXPECT_EQ(0x1234ull, importedHandles[0]);
    EXPECT_EQ(0x7000ull, importedHandles[1]);
    EXPECT_EQ(1u, memoryManager->getImportHandleFromReservedCalls);
    EXPECT_EQ(device1->getRootDeviceIndex(), memoryManager->lastReservedRootDeviceIndex);
    EXPECT_FALSE(reservedHandleClosedBeforeRetryImport);

    auto sortedCloseCalls = closeCallsSortedByHandle(memoryManager->closeCalls);
    ASSERT_EQ(2u, sortedCloseCalls.size());
    EXPECT_EQ(0x1234ull, sortedCloseCalls[0].handle);
    EXPECT_EQ(0u, sortedCloseCalls[0].handleId);
    EXPECT_EQ(&source, sortedCloseCalls[0].alloc);
    EXPECT_EQ(0x7000ull, sortedCloseCalls[1].handle);
}

TEST_F(PeerAllocationReservedHandleTest, givenSingleHandleAndReservedDataUnavailableWhenFdImportFailsThenNoFallbackAndReturnsNullptr) {
    SVMAllocsManager::MapBasedAllocationTracker storage;
    MockMultiHandleGraphicsAllocation source;
    source.numHandles = 0u;
    source.internalHandle = 0x1234ull;

    SvmAllocationData sourceData(numRootDevices);
    sourceData.gpuAllocations.addAllocation(&source);

    uint32_t importFdCalls = 0;
    PeerAllocationDeps deps{};
    deps.reservedHandleDataAvailable = false;
    deps.importFd = [&](Device *, uint64_t, AllocationType, void *, GraphicsAllocation **,
                        SvmAllocationData &, bool) -> void * {
        ++importFdCalls;
        return nullptr;
    };
    deps.importFds = [](Device *, const std::vector<osHandle> &, void *, GraphicsAllocation **,
                        SvmAllocationData &, bool) -> void * { return nullptr; };
    deps.decompressP2P = [](GraphicsAllocation *) { return true; };

    void *basePtr = reinterpret_cast<void *>(0x22000);
    uintptr_t peerGpuAddress = 0;
    SvmAllocationData *peerData = nullptr;

    auto result = memoryManager->getOrImportPeerAllocation(device1.get(), svmAllocsManager.get(),
                                                           storage, &sourceData, basePtr,
                                                           &peerGpuAddress, &peerData, false, deps);

    EXPECT_EQ(nullptr, result);
    EXPECT_EQ(1u, importFdCalls);
    EXPECT_EQ(0u, memoryManager->getImportHandleFromReservedCalls);
}

TEST_F(PeerAllocationReservedHandleTest, givenSingleHandleFallbackWhenReservedHandleCannotBeResolvedThenReturnsNullptrAndImportNotRetried) {
    SVMAllocsManager::MapBasedAllocationTracker storage;
    MockMultiHandleGraphicsAllocation source;
    source.numHandles = 0u;
    source.internalHandle = 0x1234ull;

    SvmAllocationData sourceData(numRootDevices);
    sourceData.gpuAllocations.addAllocation(&source);

    memoryManager->reservedHandleReturnValue = -1;

    uint32_t importFdCalls = 0;
    PeerAllocationDeps deps{};
    deps.reservedHandleDataAvailable = true;
    deps.importFd = [&](Device *, uint64_t, AllocationType, void *, GraphicsAllocation **,
                        SvmAllocationData &, bool) -> void * {
        ++importFdCalls;
        return nullptr;
    };
    deps.importFds = [](Device *, const std::vector<osHandle> &, void *, GraphicsAllocation **,
                        SvmAllocationData &, bool) -> void * { return nullptr; };
    deps.decompressP2P = [](GraphicsAllocation *) { return true; };

    void *basePtr = reinterpret_cast<void *>(0x23000);
    uintptr_t peerGpuAddress = 0;
    SvmAllocationData *peerData = nullptr;

    auto result = memoryManager->getOrImportPeerAllocation(device1.get(), svmAllocsManager.get(),
                                                           storage, &sourceData, basePtr,
                                                           &peerGpuAddress, &peerData, false, deps);

    EXPECT_EQ(nullptr, result);
    EXPECT_EQ(1u, importFdCalls);
    EXPECT_EQ(1u, memoryManager->getImportHandleFromReservedCalls);
}

TEST_F(PeerAllocationReservedHandleTest, givenMultiHandleAndReservedDataAvailableWhenFdsImportSucceedsThenReservedHandlesAreNotUsed) {
    SVMAllocsManager::MapBasedAllocationTracker storage;
    MockMultiHandleGraphicsAllocation source;
    source.numHandles = 3u;

    SvmAllocationData sourceData(numRootDevices);
    sourceData.gpuAllocations.addAllocation(&source);

    uint32_t importFdsCalls = 0;
    std::vector<osHandle> firstImportHandles;
    PeerAllocationDeps deps{};
    deps.reservedHandleDataAvailable = true;
    deps.importFd = [](Device *, uint64_t, AllocationType, void *, GraphicsAllocation **,
                       SvmAllocationData &, bool) -> void * { return nullptr; };
    deps.importFds = [&](Device *, const std::vector<osHandle> &handles, void *, GraphicsAllocation **,
                         SvmAllocationData &, bool) -> void * {
        ++importFdsCalls;
        firstImportHandles = handles;
        return reinterpret_cast<void *>(0xBADC0FFEULL);
    };
    deps.decompressP2P = [](GraphicsAllocation *) { return true; };

    void *basePtr = reinterpret_cast<void *>(0x24000);
    uintptr_t peerGpuAddress = 0;
    SvmAllocationData *peerData = nullptr;

    auto result = memoryManager->getOrImportPeerAllocation(device1.get(), svmAllocsManager.get(),
                                                           storage, &sourceData, basePtr,
                                                           &peerGpuAddress, &peerData, false, deps);

    EXPECT_NE(nullptr, result);
    EXPECT_EQ(1u, importFdsCalls);
    EXPECT_EQ(3u, firstImportHandles.size());
    EXPECT_EQ(0u, memoryManager->getImportHandleFromReservedCalls);
}

TEST_F(PeerAllocationReservedHandleTest, givenMultiHandleAndReservedDataAvailableWhenFdsImportFailsThenReservedHandlesAreUsedAsFallbackAndAllFdsAreClosedAfterImport) {
    SVMAllocsManager::MapBasedAllocationTracker storage;
    MockMultiHandleGraphicsAllocation source;
    source.numHandles = 3u;

    SvmAllocationData sourceData(numRootDevices);
    sourceData.gpuAllocations.addAllocation(&source);

    memoryManager->reservedHandleReturnValues = {0x7000, 0x7001, 0x7002};

    uint32_t importFdsCalls = 0;
    bool reservedHandleClosedBeforeRetryImport = false;
    std::vector<std::vector<osHandle>> importFdsHandleSets;
    PeerAllocationDeps deps{};
    deps.reservedHandleDataAvailable = true;
    deps.importFd = [](Device *, uint64_t, AllocationType, void *, GraphicsAllocation **,
                       SvmAllocationData &, bool) -> void * { return nullptr; };
    deps.importFds = [&](Device *, const std::vector<osHandle> &handles, void *, GraphicsAllocation **,
                         SvmAllocationData &, bool) -> void * {
        ++importFdsCalls;
        importFdsHandleSets.push_back(handles);
        if (importFdsCalls == 2) {
            for (const auto &closeCall : memoryManager->closeCalls) {
                if (closeCall.handle >= 0x7000ull && closeCall.handle <= 0x7002ull) {
                    reservedHandleClosedBeforeRetryImport = true;
                }
            }
        }
        return (importFdsCalls == 1) ? nullptr : reinterpret_cast<void *>(0xBADC0FFEULL);
    };
    deps.decompressP2P = [](GraphicsAllocation *) { return true; };

    void *basePtr = reinterpret_cast<void *>(0x25000);
    uintptr_t peerGpuAddress = 0;
    SvmAllocationData *peerData = nullptr;

    auto result = memoryManager->getOrImportPeerAllocation(device1.get(), svmAllocsManager.get(),
                                                           storage, &sourceData, basePtr,
                                                           &peerGpuAddress, &peerData, false, deps);

    EXPECT_NE(nullptr, result);
    EXPECT_EQ(2u, importFdsCalls);
    EXPECT_EQ(3u, memoryManager->getImportHandleFromReservedCalls);
    ASSERT_EQ(2u, importFdsHandleSets.size());
    ASSERT_EQ(3u, importFdsHandleSets[1].size());
    EXPECT_EQ(0x7000u, importFdsHandleSets[1][0]);
    EXPECT_EQ(0x7001u, importFdsHandleSets[1][1]);
    EXPECT_EQ(0x7002u, importFdsHandleSets[1][2]);
    EXPECT_FALSE(reservedHandleClosedBeforeRetryImport);

    auto sortedCloseCalls = closeCallsSortedByHandle(memoryManager->closeCalls);
    ASSERT_EQ(6u, sortedCloseCalls.size());
    for (uint32_t handleId = 0; handleId < 3u; handleId++) {
        EXPECT_EQ(0x1000ull + handleId, sortedCloseCalls[handleId].handle);
        EXPECT_EQ(handleId, sortedCloseCalls[handleId].handleId);
        EXPECT_EQ(&source, sortedCloseCalls[handleId].alloc);
    }
    EXPECT_EQ(0x7000ull, sortedCloseCalls[3].handle);
    EXPECT_EQ(0x7001ull, sortedCloseCalls[4].handle);
    EXPECT_EQ(0x7002ull, sortedCloseCalls[5].handle);
}

TEST_F(PeerAllocationReservedHandleTest, givenMultiHandleFallbackWhenAReservedHandleCannotBeResolvedThenImportNotRetriedAndReturnsNullptrAndAllOpenedFdsAreClosed) {
    SVMAllocsManager::MapBasedAllocationTracker storage;
    MockMultiHandleGraphicsAllocation source;
    source.numHandles = 3u;

    SvmAllocationData sourceData(numRootDevices);
    sourceData.gpuAllocations.addAllocation(&source);

    memoryManager->reservedHandleReturnValues = {0x7000, -1, 0x7002};

    uint32_t importFdsCalls = 0;
    PeerAllocationDeps deps{};
    deps.reservedHandleDataAvailable = true;
    deps.importFd = [](Device *, uint64_t, AllocationType, void *, GraphicsAllocation **,
                       SvmAllocationData &, bool) -> void * { return nullptr; };
    deps.importFds = [&](Device *, const std::vector<osHandle> &, void *, GraphicsAllocation **,
                         SvmAllocationData &, bool) -> void * {
        ++importFdsCalls;
        return nullptr;
    };
    deps.decompressP2P = [](GraphicsAllocation *) { return true; };

    void *basePtr = reinterpret_cast<void *>(0x26000);
    uintptr_t peerGpuAddress = 0;
    SvmAllocationData *peerData = nullptr;

    auto result = memoryManager->getOrImportPeerAllocation(device1.get(), svmAllocsManager.get(),
                                                           storage, &sourceData, basePtr,
                                                           &peerGpuAddress, &peerData, false, deps);

    EXPECT_EQ(nullptr, result);
    EXPECT_EQ(1u, importFdsCalls);
    EXPECT_EQ(2u, memoryManager->getImportHandleFromReservedCalls);

    auto sortedCloseCalls = closeCallsSortedByHandle(memoryManager->closeCalls);
    ASSERT_EQ(4u, sortedCloseCalls.size());
    for (uint32_t handleId = 0; handleId < 3u; handleId++) {
        EXPECT_EQ(0x1000ull + handleId, sortedCloseCalls[handleId].handle);
        EXPECT_EQ(handleId, sortedCloseCalls[handleId].handleId);
        EXPECT_EQ(&source, sortedCloseCalls[handleId].alloc);
    }
    EXPECT_EQ(0x7000ull, sortedCloseCalls[3].handle);
}

TEST_F(PeerAllocationReservedHandleTest, givenSingleHandleFdImportFailsWhenReservedFallbackImportReturnsPeerAllocationThenPeerSharedHandleIsCleared) {
    SVMAllocsManager::MapBasedAllocationTracker storage;
    MockMultiHandleGraphicsAllocation source;
    source.numHandles = 0u;
    source.internalHandle = 0x1234ull;

    SvmAllocationData sourceData(numRootDevices);
    sourceData.gpuAllocations.addAllocation(&source);

    memoryManager->reservedHandleReturnValue = 0x7000;

    MockGraphicsAllocation peerAlloc;
    peerAlloc.gpuAddress = 0xC0FFEE000ull;
    peerAlloc.setSharedHandle(0x4321u);

    uint32_t importFdCalls = 0;
    PeerAllocationDeps deps{};
    deps.reservedHandleDataAvailable = true;
    deps.importFd = [&](Device *, uint64_t, AllocationType, void *, GraphicsAllocation **pAlloc,
                        SvmAllocationData &, bool) -> void * {
        ++importFdCalls;
        if (importFdCalls == 1) {
            return nullptr;
        }
        *pAlloc = &peerAlloc;
        return reinterpret_cast<void *>(peerAlloc.gpuAddress);
    };
    deps.importFds = [](Device *, const std::vector<osHandle> &, void *, GraphicsAllocation **,
                        SvmAllocationData &, bool) -> void * { return nullptr; };
    deps.decompressP2P = [](GraphicsAllocation *) { return true; };

    void *basePtr = reinterpret_cast<void *>(0x27000);
    uintptr_t peerGpuAddress = 0;
    SvmAllocationData *peerData = nullptr;

    auto result = memoryManager->getOrImportPeerAllocation(device1.get(), svmAllocsManager.get(),
                                                           storage, &sourceData, basePtr,
                                                           &peerGpuAddress, &peerData, false, deps);

    EXPECT_EQ(&peerAlloc, result);
    EXPECT_EQ(2u, importFdCalls);
    EXPECT_EQ(std::numeric_limits<osHandle>::max(), peerAlloc.peekSharedHandle());
}

TEST_F(PeerAllocationReservedHandleTest, givenMultiHandleAndReservedDataUnavailableWhenFdsImportFailsThenNoFallbackAndReturnsNullptr) {
    SVMAllocsManager::MapBasedAllocationTracker storage;
    MockMultiHandleGraphicsAllocation source;
    source.numHandles = 3u;

    SvmAllocationData sourceData(numRootDevices);
    sourceData.gpuAllocations.addAllocation(&source);

    uint32_t importFdsCalls = 0;
    PeerAllocationDeps deps{};
    deps.reservedHandleDataAvailable = false;
    deps.importFd = [](Device *, uint64_t, AllocationType, void *, GraphicsAllocation **,
                       SvmAllocationData &, bool) -> void * { return nullptr; };
    deps.importFds = [&](Device *, const std::vector<osHandle> &, void *, GraphicsAllocation **,
                         SvmAllocationData &, bool) -> void * {
        ++importFdsCalls;
        return nullptr;
    };
    deps.decompressP2P = [](GraphicsAllocation *) { return true; };

    void *basePtr = reinterpret_cast<void *>(0x28000);
    uintptr_t peerGpuAddress = 0;
    SvmAllocationData *peerData = nullptr;

    auto result = memoryManager->getOrImportPeerAllocation(device1.get(), svmAllocsManager.get(),
                                                           storage, &sourceData, basePtr,
                                                           &peerGpuAddress, &peerData, false, deps);

    EXPECT_EQ(nullptr, result);
    EXPECT_EQ(1u, importFdsCalls);
    EXPECT_EQ(0u, memoryManager->getImportHandleFromReservedCalls);
}

TEST_F(PeerAllocationTest, givenCachedPeerAllocationWhenDecompressNotRequestedThenDecompressNotCalled) {
    SVMAllocsManager::MapBasedAllocationTracker storage;

    MockGraphicsAllocation source(0u, nullptr, 0u);
    SvmAllocationData sourceData(numRootDevices);
    sourceData.gpuAllocations.addAllocation(&source);

    MockGraphicsAllocation cachedAlloc(1u, nullptr, 0u);
    cachedAlloc.gpuAddress = 0xCAFECAFEull;
    SvmAllocationData cachedData(numRootDevices);
    cachedData.gpuAllocations.addAllocation(&cachedAlloc);

    void *basePtr = reinterpret_cast<void *>(0x9000);
    storage.allocations.insert(std::make_pair(basePtr, cachedData));

    uint32_t importFdCalls = 0, importFdsCalls = 0, decompressCalls = 0;
    auto deps = makeCountingDeps(importFdCalls, importFdsCalls, decompressCalls);

    uintptr_t peerGpuAddress = 0;
    SvmAllocationData *peerData = nullptr;

    auto result = memoryManager->getOrImportPeerAllocation(device1.get(), svmAllocsManager.get(),
                                                           storage, &sourceData, basePtr,
                                                           &peerGpuAddress, &peerData, false, deps);

    EXPECT_EQ(&cachedAlloc, result);
    EXPECT_EQ(0u, decompressCalls);
}

TEST_F(PeerAllocationTest, givenCrossRootImportWithoutDecompressRequestWhenGettingPeerAllocationThenSourceIsDecompressedOnceBeforeImport) {
    SVMAllocsManager::MapBasedAllocationTracker storage;
    MockMultiHandleGraphicsAllocation source(0u, nullptr, 0u);
    source.numHandles = 0u;

    SvmAllocationData sourceData(numRootDevices);
    sourceData.gpuAllocations.addAllocation(&source);

    uint32_t importFdCalls = 0, importFdsCalls = 0, decompressCalls = 0;
    auto deps = makeCountingDeps(importFdCalls, importFdsCalls, decompressCalls);
    std::vector<const char *> events;
    GraphicsAllocation *decompressedAlloc = nullptr;
    deps.decompressP2P = [&](GraphicsAllocation *alloc) {
        events.push_back("decompress");
        decompressedAlloc = alloc;
        return true;
    };
    deps.importFd = [&](Device *, uint64_t, AllocationType, void *, GraphicsAllocation **,
                        SvmAllocationData &, bool) -> void * {
        events.push_back("import");
        return reinterpret_cast<void *>(0xBADC0FFEULL);
    };

    void *basePtr = reinterpret_cast<void *>(0x29000);
    uintptr_t peerGpuAddress = 0;
    SvmAllocationData *peerData = nullptr;

    auto result = memoryManager->getOrImportPeerAllocation(device1.get(), svmAllocsManager.get(),
                                                           storage, &sourceData, basePtr,
                                                           &peerGpuAddress, &peerData, false, deps);

    EXPECT_NE(nullptr, result);
    ASSERT_EQ(2u, events.size());
    EXPECT_STREQ("decompress", events[0]);
    EXPECT_STREQ("import", events[1]);
    EXPECT_EQ(&source, decompressedAlloc);
}

TEST_F(PeerAllocationTest, givenDecompressFailsWhenImportingPeerAllocationThenNullptrIsReturnedAndNothingIsExportedOrImported) {
    SVMAllocsManager::MapBasedAllocationTracker storage;
    MockMultiHandleGraphicsAllocation source(0u, nullptr, 0u);
    source.numHandles = 2u;

    SvmAllocationData sourceData(numRootDevices);
    sourceData.gpuAllocations.addAllocation(&source);

    for (bool decompressRequested : {false, true}) {
        uint32_t importFdCalls = 0, importFdsCalls = 0, decompressCalls = 0;
        auto deps = makeCountingDeps(importFdCalls, importFdsCalls, decompressCalls);
        deps.decompressP2P = [&](GraphicsAllocation *) {
            ++decompressCalls;
            return false;
        };

        void *basePtr = reinterpret_cast<void *>(0x2A000);
        uintptr_t peerGpuAddress = 0;
        SvmAllocationData *peerData = nullptr;

        auto result = memoryManager->getOrImportPeerAllocation(device1.get(), svmAllocsManager.get(),
                                                               storage, &sourceData, basePtr,
                                                               &peerGpuAddress, &peerData, decompressRequested, deps);

        EXPECT_EQ(nullptr, result);
        EXPECT_EQ(1u, decompressCalls);
        EXPECT_EQ(0u, source.peekInternalHandleIndexedCalls);
        EXPECT_EQ(0u, importFdCalls);
        EXPECT_EQ(0u, importFdsCalls);
        EXPECT_EQ(0u, storage.allocations.count(basePtr));
    }
}

TEST_F(PeerAllocationTest, givenCachedPeerAllocationAndDecompressFailsWhenDecompressRequestedThenNullptrIsReturned) {
    SVMAllocsManager::MapBasedAllocationTracker storage;

    MockGraphicsAllocation source(0u, nullptr, 0u);
    SvmAllocationData sourceData(numRootDevices);
    sourceData.gpuAllocations.addAllocation(&source);

    MockGraphicsAllocation cachedAlloc(1u, nullptr, 0u);
    cachedAlloc.gpuAddress = 0xCAFECAFEull;
    SvmAllocationData cachedData(numRootDevices);
    cachedData.gpuAllocations.addAllocation(&cachedAlloc);

    void *basePtr = reinterpret_cast<void *>(0x2B000);
    storage.allocations.insert(std::make_pair(basePtr, cachedData));

    uint32_t importFdCalls = 0, importFdsCalls = 0, decompressCalls = 0;
    auto deps = makeCountingDeps(importFdCalls, importFdsCalls, decompressCalls);
    deps.decompressP2P = [&](GraphicsAllocation *) {
        ++decompressCalls;
        return false;
    };

    uintptr_t peerGpuAddress = 0;
    SvmAllocationData *peerData = nullptr;

    auto result = memoryManager->getOrImportPeerAllocation(device1.get(), svmAllocsManager.get(),
                                                           storage, &sourceData, basePtr,
                                                           &peerGpuAddress, &peerData, true, deps);

    EXPECT_EQ(nullptr, result);
    EXPECT_EQ(1u, decompressCalls);
    EXPECT_EQ(0u, importFdCalls);
    EXPECT_EQ(0u, importFdsCalls);
}
