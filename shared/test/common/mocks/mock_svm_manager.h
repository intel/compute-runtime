/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/source/memory_manager/unified_memory_manager.h"
#include "shared/source/memory_manager/unified_memory_properties.h"
#include "shared/test/common/helpers/default_hw_info.h"
#include "shared/test/common/mocks/mock_cpu_page_fault_manager.h"
#include "shared/test/common/mocks/mock_graphics_allocation.h"
#include "shared/test/common/mocks/mock_memory_manager.h"

#include <atomic>
#include <functional>

namespace NEO {
struct MockSVMAllocsManager : public SVMAllocsManager {
  public:
    using SVMAllocsManager::deferFreeInFlight;
    using SVMAllocsManager::freeSVMData;
    using SVMAllocsManager::initUsmAllocationsCache;
    using SVMAllocsManager::insertSVMAlloc;
    using SVMAllocsManager::internalAllocationsMap;
    using SVMAllocsManager::memoryManager;
    using SVMAllocsManager::mtxForIndirectAccess;
    using SVMAllocsManager::svmAllocs;
    using SVMAllocsManager::SVMAllocsManager;
    using SVMAllocsManager::svmDeferFreeAllocs;
    using SVMAllocsManager::svmMapOperations;
    using SVMAllocsManager::usmDeviceAllocationsCaches;
    using SVMAllocsManager::usmHostAllocationsCache;
    using SVMAllocsManager::usmSharedAllocationsCache;

    void prefetchMemory(Device &device, CommandStreamReceiver &commandStreamReceiver, const void *ptr, const size_t size) override {
        SVMAllocsManager::prefetchMemory(device, commandStreamReceiver, ptr, size);
        prefetchMemoryCalled = true;
    }
    bool prefetchMemoryCalled = false;

    void *createUnifiedMemoryAllocation(size_t size, const UnifiedMemoryProperties &memoryProperties) override {
        requestedZeroedOutAllocation = memoryProperties.isInternalAllocation;
        if (createUnifiedMemoryAllocationCallBase) {
            return SVMAllocsManager::createUnifiedMemoryAllocation(size, memoryProperties);
        }
        return createUnifiedMemoryAllocationReturnValue;
    }
    bool requestedZeroedOutAllocation = false;
    bool createUnifiedMemoryAllocationCallBase = true;
    void *createUnifiedMemoryAllocationReturnValue = nullptr;

    void freeSVMAllocImpl(void *ptr, FreePolicyType policy, SvmAllocationData *svmData) override {
        freeSVMAllocImplLastFreePolicy = policy;
        freeSVMAllocImplLastPtr = ptr;
        if (freeSVMAllocImplCallback) {
            freeSVMAllocImplCallback();
        }
        if (freeSVMAllocImplCallBase) {
            SVMAllocsManager::freeSVMAllocImpl(ptr, policy, svmData);
        }
    }
    bool freeSVMAllocImplCallBase = true;
    std::function<void()> freeSVMAllocImplCallback{};
    std::atomic<void *> freeSVMAllocImplLastPtr{nullptr};
    std::atomic<FreePolicyType> freeSVMAllocImplLastFreePolicy{FreePolicyType::none};

    void insertSVMAllocAfterImport(SvmAllocationData &svmData) override {
        if (beforeInsertCallback) {
            beforeInsertCallback();
        }
        SVMAllocsManager::insertSVMAllocAfterImport(svmData);
    }

    std::function<void()> beforeInsertCallback{};

    void trimUSMAllocCaches() override {
        trimUSMAllocCachesCalled++;
        SVMAllocsManager::trimUSMAllocCaches();
    }
    uint32_t trimUSMAllocCachesCalled = 0u;

    void applyIndirectAccessTaskCountFloor(SvmAllocationData *allocationData) override {
        applyIndirectAccessTaskCountFloorCalled++;
        SVMAllocsManager::applyIndirectAccessTaskCountFloor(allocationData);
    }
    uint32_t applyIndirectAccessTaskCountFloorCalled = 0u;
};

template <bool enableLocalMemory, uint32_t rootDevicesCount>
struct SVMMemoryAllocatorFixture {
    SVMMemoryAllocatorFixture() : executionEnvironment(defaultHwInfo.get(), true, rootDevicesCount) {}

    void setUp() {
        executionEnvironment.initGmm();
        memoryManager = std::make_unique<MockMemoryManager>(false, enableLocalMemory, executionEnvironment);
        svmManager = std::make_unique<MockSVMAllocsManager>(memoryManager.get());
        if (enableLocalMemory) {
            memoryManager->pageFaultManager.reset(new MockPageFaultManager);
        }
        for (uint32_t i = 0; i < rootDevicesCount; i++) {
            rootDeviceIndices.pushUnique(i);
            deviceBitfields.insert({i, mockDeviceBitfield});
        }
    }
    void tearDown() {
    }

    MockExecutionEnvironment executionEnvironment;
    std::unique_ptr<MockMemoryManager> memoryManager;
    std::unique_ptr<MockSVMAllocsManager> svmManager;
    RootDeviceIndicesContainer rootDeviceIndices;
    std::map<uint32_t, DeviceBitfield> deviceBitfields;
};

} // namespace NEO
